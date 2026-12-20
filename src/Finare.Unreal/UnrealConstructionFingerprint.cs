using System.Buffers.Binary;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;
using System.Text;

namespace Finare.Unreal;

/// <summary>
/// Computes a canonical, metadata-token-independent SHA-256 fingerprint for a script type's
/// native <c>OnConstruct(UnrealConstructionContext)</c> closure so unrelated edits elsewhere
/// in the same assembly do not force a CDO rebuild or block hot reload.
/// </summary>
internal static class UnrealConstructionFingerprint
{
    internal const string Prefix = "ctor-v1:";
    private const string FallbackPrefix = "file-v1:";
    private const string SchemaTag = "finare.ctor-fingerprint/v1";

    private static readonly OpCode[] OneByteOpCodes = BuildOpCodeTable(twoByte: false);
    private static readonly OpCode[] TwoByteOpCodes = BuildOpCodeTable(twoByte: true);

    internal static string Compute(Type scriptType, string? programPath = null)
    {
        ArgumentNullException.ThrowIfNull(scriptType);
        Assembly ownerAssembly = scriptType.Assembly;

        try
        {
            using IncrementalHash hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            AppendString(hash, SchemaTag);

            // Walk base -> derived (excluding UnrealObjectScript / object).
            var chain = new List<Type>();
            for (Type? current = scriptType;
                 current is not null && current != typeof(UnrealObjectScript) && current != typeof(object);
                 current = current.BaseType)
            {
                chain.Add(current);
            }
            chain.Reverse();

            AppendInt32(hash, chain.Count);
            var visited = new HashSet<MethodBase>();
            var queue = new Queue<MethodBase>();

            foreach (Type type in chain)
            {
                AppendString(hash, type.FullName ?? type.Name);

                PropertyInfo[] properties = type
                    .GetProperties(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly)
                    .OrderBy(p => p.Name, StringComparer.Ordinal)
                    .ThenBy(p => FormatType(p.PropertyType, ownerAssembly), StringComparer.Ordinal)
                    .ToArray();
                AppendInt32(hash, properties.Length);
                foreach (PropertyInfo property in properties)
                {
                    AppendString(hash, property.Name);
                    AppendString(hash, FormatType(property.PropertyType, ownerAssembly));
                    AppendByte(hash, (byte)((property.CanRead ? 1 : 0) | (property.CanWrite ? 2 : 0)));
                }

                foreach (MethodInfo method in type.GetMethods(
                    BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly))
                {
                    if (!IsOnConstructHook(method))
                    {
                        continue;
                    }
                    if (visited.Add(method))
                    {
                        queue.Enqueue(method);
                    }
                }
            }

            while (queue.Count > 0)
            {
                MethodBase method = queue.Dequeue();
                if (!HashMethod(hash, method, ownerAssembly, visited, queue))
                {
                    return ComputeFallback(scriptType, programPath);
                }
            }

            return Prefix + Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant();
        }
        catch (Exception) when (!string.IsNullOrEmpty(programPath) && File.Exists(programPath))
        {
            return ComputeFallback(scriptType, programPath);
        }
    }

    private static bool IsOnConstructHook(MethodInfo method)
    {
        if (!string.Equals(method.Name, "OnConstruct", StringComparison.Ordinal))
        {
            return false;
        }
        ParameterInfo[] parameters = method.GetParameters();
        return parameters.Length == 1 && parameters[0].ParameterType == typeof(UnrealConstructionContext);
    }

    private static bool HashMethod(
        IncrementalHash hash,
        MethodBase method,
        Assembly ownerAssembly,
        HashSet<MethodBase> visited,
        Queue<MethodBase> queue)
    {
        AppendString(hash, "M");
        AppendString(hash, FormatMethodIdentity(method, ownerAssembly));
        AppendInt32(hash, (int)method.MethodImplementationFlags);

        MethodBody? body = method.GetMethodBody();
        if (body is null)
        {
            return false;
        }

        // Local variables ordered by LocalIndex.
        IList<LocalVariableInfo> locals = body.LocalVariables;
        AppendInt32(hash, locals.Count);
        foreach (LocalVariableInfo local in locals.OrderBy(l => l.LocalIndex))
        {
            AppendInt32(hash, local.LocalIndex);
            AppendString(hash, FormatType(local.LocalType, ownerAssembly));
            AppendByte(hash, (byte)(local.IsPinned ? 1 : 0));
        }

        // Exception handling clauses.
        IList<ExceptionHandlingClause> clauses = body.ExceptionHandlingClauses;
        AppendInt32(hash, clauses.Count);
        foreach (ExceptionHandlingClause clause in clauses)
        {
            AppendInt32(hash, (int)clause.Flags);
            AppendInt32(hash, clause.TryOffset);
            AppendInt32(hash, clause.TryLength);
            AppendInt32(hash, clause.HandlerOffset);
            AppendInt32(hash, clause.HandlerLength);
            AppendString(hash, clause.Flags == ExceptionHandlingClauseOptions.Clause ? FormatType(clause.CatchType, ownerAssembly) : string.Empty);
            AppendInt32(hash, clause.Flags == ExceptionHandlingClauseOptions.Filter ? clause.FilterOffset : -1);
        }

        byte[]? il = body.GetILAsByteArray();
        if (il is null)
        {
            return false;
        }

        Module module = method.Module;
        Type[]? typeGenArgs = method.DeclaringType is { IsGenericType: true } dt ? dt.GetGenericArguments() : null;
        Type[]? methodGenArgs = method is MethodInfo { IsGenericMethod: true } mi ? mi.GetGenericArguments() : null;

        int offset = 0;
        while (offset < il.Length)
        {
            byte first = il[offset++];
            OpCode opCode;
            if (first == 0xFE)
            {
                if (offset >= il.Length)
                {
                    return false;
                }
                opCode = TwoByteOpCodes[il[offset++]];
            }
            else
            {
                opCode = OneByteOpCodes[first];
            }

            AppendInt16(hash, opCode.Value);

            switch (opCode.OperandType)
            {
                case OperandType.InlineNone:
                    break;

                case OperandType.ShortInlineBrTarget:
                case OperandType.ShortInlineI:
                case OperandType.ShortInlineVar:
                    hash.AppendData(il.AsSpan(offset, 1));
                    offset += 1;
                    break;

                case OperandType.InlineVar:
                    hash.AppendData(il.AsSpan(offset, 2));
                    offset += 2;
                    break;

                case OperandType.InlineBrTarget:
                case OperandType.InlineI:
                case OperandType.ShortInlineR:
                    hash.AppendData(il.AsSpan(offset, 4));
                    offset += 4;
                    break;

                case OperandType.InlineI8:
                case OperandType.InlineR:
                    hash.AppendData(il.AsSpan(offset, 8));
                    offset += 8;
                    break;

                case OperandType.InlineSwitch:
                {
                    int count = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    AppendInt32(hash, count);
                    int byteCount = checked(count * 4);
                    hash.AppendData(il.AsSpan(offset, byteCount));
                    offset += byteCount;
                    break;
                }

                case OperandType.InlineString:
                {
                    int token = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    AppendString(hash, "S");
                    AppendString(hash, module.ResolveString(token));
                    break;
                }

                case OperandType.InlineMethod:
                {
                    int token = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    MethodBase target = module.ResolveMethod(token, typeGenArgs, methodGenArgs)
                        ?? throw new InvalidOperationException($"Could not resolve method token 0x{token:X8}.");
                    AppendString(hash, "CM");
                    AppendString(hash, FormatMethodIdentity(target, ownerAssembly));
                    EnqueueIfOwned(target, ownerAssembly, visited, queue);
                    break;
                }

                case OperandType.InlineField:
                {
                    int token = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    FieldInfo field = module.ResolveField(token, typeGenArgs, methodGenArgs)
                        ?? throw new InvalidOperationException($"Could not resolve field token 0x{token:X8}.");
                    HashField(hash, field, ownerAssembly, visited, queue);
                    break;
                }

                case OperandType.InlineType:
                {
                    int token = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    Type targetType = module.ResolveType(token, typeGenArgs, methodGenArgs);
                    AppendString(hash, "T");
                    AppendString(hash, FormatType(targetType, ownerAssembly));
                    break;
                }

                case OperandType.InlineTok:
                {
                    int token = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    MemberInfo member = module.ResolveMember(token, typeGenArgs, methodGenArgs)
                        ?? throw new InvalidOperationException($"Could not resolve member token 0x{token:X8}.");
                    AppendString(hash, "K");
                    switch (member)
                    {
                        case MethodBase mb:
                            AppendString(hash, FormatMethodIdentity(mb, ownerAssembly));
                            EnqueueIfOwned(mb, ownerAssembly, visited, queue);
                            break;
                        case FieldInfo fi:
                            HashField(hash, fi, ownerAssembly, visited, queue);
                            break;
                        case Type ty:
                            AppendString(hash, FormatType(ty, ownerAssembly));
                            break;
                        default:
                            AppendString(hash, $"{FormatType(member.DeclaringType, ownerAssembly)}::{member.Name}");
                            break;
                    }
                    break;
                }

                case OperandType.InlineSig:
                {
                    int token = BinaryPrimitives.ReadInt32LittleEndian(il.AsSpan(offset, 4));
                    offset += 4;
                    byte[] signature = module.ResolveSignature(token);
                    AppendString(hash, "SG");
                    AppendInt32(hash, signature.Length);
                    hash.AppendData(signature);
                    break;
                }

                default:
                    return false;
            }
        }

        return true;
    }

    private static void HashField(
        IncrementalHash hash,
        FieldInfo field,
        Assembly ownerAssembly,
        HashSet<MethodBase> visited,
        Queue<MethodBase> queue)
    {
        AppendString(hash, "F");
        AppendString(hash, $"{FormatType(field.DeclaringType, ownerAssembly)}::{field.Name}:{FormatType(field.FieldType, ownerAssembly)}");
        if (field.DeclaringType?.Assembly == ownerAssembly)
        {
            if (field.IsLiteral)
            {
                object? value = field.GetRawConstantValue();
                AppendString(hash, "CONST");
                AppendString(hash, value is null ? "<null>" : $"{value.GetType().FullName}:{Convert.ToString(value, System.Globalization.CultureInfo.InvariantCulture)}");
            }
            else if (field.IsStatic && field.DeclaringType.TypeInitializer is { } cctor)
            {
                EnqueueIfOwned(cctor, ownerAssembly, visited, queue);
            }
        }
    }

    private static void EnqueueIfOwned(
        MethodBase method,
        Assembly ownerAssembly,
        HashSet<MethodBase> visited,
        Queue<MethodBase> queue)
    {
        // Canonicalize constructed generic methods back to their definition inside ownerAssembly.
        if (method is MethodInfo { IsGenericMethod: true, IsGenericMethodDefinition: false } genericMethod)
        {
            method = genericMethod.GetGenericMethodDefinition();
        }
        else if (method.DeclaringType is { IsGenericType: true, IsGenericTypeDefinition: false } genericType)
        {
            Type definition = genericType.GetGenericTypeDefinition();
            if (definition.Assembly == ownerAssembly)
            {
                try
                {
                    MethodBase? defMethod = MethodBase.GetMethodFromHandle(method.MethodHandle, definition.TypeHandle);
                    if (defMethod is not null)
                    {
                        method = defMethod;
                    }
                }
                catch
                {
                    // Keep the resolved method instance if canonical lookup fails.
                }
            }
        }

        if (method.DeclaringType?.Assembly == ownerAssembly && visited.Add(method))
        {
            queue.Enqueue(method);
        }
    }

    private static string FormatMethodIdentity(MethodBase method, Assembly ownerAssembly)
    {
        var sb = new StringBuilder();
        sb.Append(FormatType(method.DeclaringType, ownerAssembly));
        sb.Append("::");
        sb.Append(method.Name);
        if (method is MethodInfo { IsGenericMethod: true } mi)
        {
            sb.Append('<');
            Type[] args = mi.GetGenericArguments();
            for (int i = 0; i < args.Length; i++)
            {
                if (i > 0) sb.Append(',');
                sb.Append(FormatType(args[i], ownerAssembly));
            }
            sb.Append('>');
        }
        sb.Append('(');
        ParameterInfo[] parameters = method.GetParameters();
        for (int i = 0; i < parameters.Length; i++)
        {
            if (i > 0) sb.Append(',');
            sb.Append(FormatType(parameters[i].ParameterType, ownerAssembly));
        }
        sb.Append(')');
        if (method is MethodInfo info)
        {
            sb.Append(':');
            sb.Append(FormatType(info.ReturnType, ownerAssembly));
        }
        return sb.ToString();
    }

    private static string FormatType(Type? type, Assembly ownerAssembly)
    {
        if (type is null) return "<null>";
        if (type.IsGenericParameter) return $"!{type.GenericParameterPosition}";
        if (type.IsArray) return $"{FormatType(type.GetElementType(), ownerAssembly)}[{new string(',', Math.Max(0, type.GetArrayRank() - 1))}]";
        if (type.IsByRef) return $"{FormatType(type.GetElementType(), ownerAssembly)}&";
        if (type.IsPointer) return $"{FormatType(type.GetElementType(), ownerAssembly)}*";
        if (type.IsGenericType)
        {
            Type def = type.GetGenericTypeDefinition();
            string asmName = def.Assembly == ownerAssembly ? "<self>" : (def.Assembly.GetName().Name ?? string.Empty);
            var sb = new StringBuilder();
            sb.Append(asmName).Append('|').Append(def.FullName ?? def.Name).Append('<');
            Type[] args = type.GetGenericArguments();
            for (int i = 0; i < args.Length; i++)
            {
                if (i > 0) sb.Append(',');
                sb.Append(FormatType(args[i], ownerAssembly));
            }
            sb.Append('>');
            return sb.ToString();
        }
        string ownerName = type.Assembly == ownerAssembly ? "<self>" : (type.Assembly.GetName().Name ?? string.Empty);
        return $"{ownerName}|{type.FullName ?? type.Name}";
    }

    private static string ComputeFallback(Type scriptType, string? programPath)
    {
        if (!string.IsNullOrEmpty(programPath) && File.Exists(programPath))
        {
            byte[] fileHash = SHA256.HashData(File.ReadAllBytes(programPath));
            return FallbackPrefix + Convert.ToHexString(fileHash).ToLowerInvariant();
        }
        return FallbackPrefix + Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(scriptType.AssemblyQualifiedName ?? scriptType.FullName ?? scriptType.Name))).ToLowerInvariant();
    }

    private static void AppendByte(IncrementalHash hash, byte value)
    {
        Span<byte> buf = [value];
        hash.AppendData(buf);
    }

    private static void AppendInt16(IncrementalHash hash, short value)
    {
        Span<byte> buf = stackalloc byte[2];
        BinaryPrimitives.WriteInt16LittleEndian(buf, value);
        hash.AppendData(buf);
    }

    private static void AppendInt32(IncrementalHash hash, int value)
    {
        Span<byte> buf = stackalloc byte[4];
        BinaryPrimitives.WriteInt32LittleEndian(buf, value);
        hash.AppendData(buf);
    }

    private static void AppendString(IncrementalHash hash, string value)
    {
        byte[] bytes = Encoding.UTF8.GetBytes(value);
        AppendInt32(hash, bytes.Length);
        hash.AppendData(bytes);
    }

    private static OpCode[] BuildOpCodeTable(bool twoByte)
    {
        var table = new OpCode[256];
        foreach (FieldInfo field in typeof(OpCodes).GetFields(BindingFlags.Public | BindingFlags.Static))
        {
            if (field.GetValue(null) is OpCode opCode)
            {
                ushort value = unchecked((ushort)opCode.Value);
                if (twoByte && (value >> 8) == 0xFE)
                {
                    table[value & 0xFF] = opCode;
                }
                else if (!twoByte && value < 0x100)
                {
                    table[value] = opCode;
                }
            }
        }
        return table;
    }
}
