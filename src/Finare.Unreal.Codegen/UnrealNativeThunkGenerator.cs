using System.Text;

namespace Finare.Unreal;

public sealed record UnrealNativeThunkGeneratorOptions(
    string RuntimeHeader = "FinareGeneratedThunks.h",
    string CppNamespace = "UE::Finare::Generated");

public sealed record UnrealNativeThunkDiagnostic(string Code, string Message, string MemberPath);

public sealed record UnrealNativeThunkGenerationResult(
    string Source,
    IReadOnlyList<UnrealNativeThunkDiagnostic> Diagnostics);

/// <summary>
/// Emits the generated fast-binding half of ABI v3. Supported public reflected members are
/// dispatched by their stable ID and call native fields/functions directly.
/// </summary>
public sealed class UnrealNativeThunkGenerator
{
    public UnrealNativeThunkGenerationResult Generate(
        UnrealReflectionManifest manifest,
        UnrealNativeThunkGeneratorOptions? options = null)
    {
        UnrealReflectionManifest normalized = UnrealReflectionJson.NormalizeAndValidate(manifest);
        options ??= new UnrealNativeThunkGeneratorOptions();
        if (!IsHeaderPath(options.RuntimeHeader))
        {
            throw new ArgumentException(
                $"'{options.RuntimeHeader}' is not a valid generated thunk runtime header.",
                nameof(options));
        }
        if (!IsCppNamespace(options.CppNamespace))
        {
            throw new ArgumentException(
                $"'{options.CppNamespace}' is not a valid C++ namespace.",
                nameof(options));
        }

        var diagnostics = new List<UnrealNativeThunkDiagnostic>();
        var properties = new List<(UnrealReflectedType Type, UnrealReflectedProperty Property)>();
        var functions = new List<(UnrealReflectedType Type, UnrealReflectedFunction Function)>();
        var privateTypes = normalized.Types.Where(type => IsPrivateHeader(type.HeaderPath))
            .Select(type => type.Path).ToHashSet(StringComparer.Ordinal);
        bool HasPrivateType(UnrealTypeReference reference) => EnumerateTypeReferences(reference)
            .Any(item => IsPrivateHeader(item.HeaderPath) || item.TypePath is not null && privateTypes.Contains(item.TypePath));
        UnrealReflectedType[] structTypes = normalized.Types
            .Where(type => type.Kind == UnrealReflectedTypeKind.Struct && !privateTypes.Contains(type.Path) &&
                !type.Properties.Any(field => HasPrivateType(field.Type)))
            .ToArray();
        HashSet<string> interfaceBearingStructPaths = GetInterfaceBearingStructPaths(structTypes);
        HashSet<string> supportedStructPaths = GetSupportedStructPaths(structTypes, new HashSet<string>());

        foreach (UnrealReflectedType type in normalized.Types)
        {
            if (type.Kind == UnrealReflectedTypeKind.NativeObject) continue;
            if (privateTypes.Contains(type.Path))
            {
                foreach (string path in type.Properties.Select(field => field.Path).Concat(type.Functions.Select(function => function.Path)))
                    diagnostics.Add(new("USUE3011", "Module-private C++ declarations require a supported reflected route.", path));
                continue;
            }
            if (!type.Path.StartsWith("/Script/", StringComparison.Ordinal))
            {
                foreach (UnrealReflectedProperty property in type.Properties)
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3010",
                        "Blueprint asset members use the generation-safe reflected route because asset-generated classes have no native C++ header.",
                        property.Path));
                }
                foreach (UnrealReflectedFunction function in type.Functions)
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3010",
                        "Blueprint asset members use the generation-safe reflected route because asset-generated classes have no native C++ header.",
                        function.Path));
                }
                continue;
            }
            if (type.Kind == UnrealReflectedTypeKind.Struct)
            {
                foreach (UnrealReflectedProperty field in type.Properties)
                {
                    if (field.Access.NativeAccess != UnrealNativeAccess.Public ||
                        !IsNativeValueType(field.Type, allowVoid: false, supportedStructPaths))
                    {
                        diagnostics.Add(new UnrealNativeThunkDiagnostic(
                            "USUE3007",
                            "Only public fields with ABI v3 value types can participate in a generated struct codec.",
                            field.Path));
                    }
                }
                continue;
            }
            if (type.Kind != UnrealReflectedTypeKind.Class)
            {
                if (type.Kind != UnrealReflectedTypeKind.Enum)
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3001",
                        $"Reflected {type.Kind.ToString().ToLowerInvariant()} native thunks are deferred.",
                        type.Path));
                }
                continue;
            }

            foreach (UnrealReflectedProperty property in type.Properties)
            {
                if (property.Access.NativeAccess != UnrealNativeAccess.Public)
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3002",
                        "Only public native properties can use direct generated thunks.",
                        property.Path));
                    continue;
                }
                if (HasPrivateType(property.Type) || !IsNativeValueType(property.Type, allowVoid: false, supportedStructPaths))
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3003",
                        $"Property type '{property.Type.NativeName}' is not supported by generated fast bindings.",
                        property.Path));
                    continue;
                }
                properties.Add((type, property));
            }

            foreach (UnrealReflectedFunction function in type.Functions)
            {
                if (function.Traits.NativeAccess != UnrealNativeAccess.Public)
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3004",
                        "Only public native functions can use direct generated thunks.",
                        function.Path));
                    continue;
                }
                if (HasPrivateType(function.ReturnType) || function.Parameters.Any(parameter => HasPrivateType(parameter.Type)) ||
                    !IsNativeValueType(function.ReturnType, allowVoid: true, supportedStructPaths) ||
                    function.Parameters.Any(parameter =>
                        !IsNativeValueType(parameter.Type, allowVoid: false, supportedStructPaths)))
                {
                    diagnostics.Add(new UnrealNativeThunkDiagnostic(
                        "USUE3006",
                        "The native function signature contains a value type not supported by generated fast bindings.",
                        function.Path));
                    continue;
                }
                functions.Add((type, function));
            }
        }

        EnsureUniqueMemberIds(properties, functions);

        IEnumerable<string> referencedHeaders = properties
            .SelectMany(static item => EnumerateTypeReferences(item.Property.Type))
            .Concat(functions.SelectMany(static item =>
                EnumerateTypeReferences(item.Function.ReturnType)
                    .Concat(item.Function.Parameters.SelectMany(parameter =>
                        EnumerateTypeReferences(parameter.Type)))))
            .Concat(structTypes
                .Where(type => supportedStructPaths.Contains(type.Path))
                .SelectMany(static type => type.Properties.SelectMany(field =>
                    EnumerateTypeReferences(field.Type))))
            .Select(static reference => reference.HeaderPath)
            .Where(static header => !string.IsNullOrWhiteSpace(header))
            .Select(static header => header!);
        string[] headers = properties.Select(static item => HeaderFor(item.Type))
            .Concat(functions.Select(static item => HeaderFor(item.Type)))
            .Concat(structTypes
                .Where(type => supportedStructPaths.Contains(type.Path))
                .Select(HeaderFor))
            .Concat(referencedHeaders)
            .Distinct(StringComparer.Ordinal)
            .Order(StringComparer.Ordinal)
            .ToArray();
        bool hasInterfaceValues = interfaceBearingStructPaths.Count > 0 || properties.Any(static item => ContainsInterfaceValue(item.Property.Type)) ||
            functions.Any(static item => ContainsInterfaceValue(item.Function.ReturnType) ||
                item.Function.Parameters.Any(parameter => ContainsInterfaceValue(parameter.Type)));
        bool hasTypedClassValues = properties.Any(static item => ContainsTypedClassValue(item.Property.Type)) ||
            functions.Any(static item => ContainsTypedClassValue(item.Function.ReturnType) ||
                item.Function.Parameters.Any(parameter => ContainsTypedClassValue(parameter.Type))) ||
            structTypes
                .Where(type => supportedStructPaths.Contains(type.Path))
                .Any(static type => type.Properties.Any(field => ContainsTypedClassValue(field.Type)));

        var source = new StringBuilder();
        source.AppendLine("// <auto-generated />");
        source.Append("#include \"").Append(options.RuntimeHeader).AppendLine("\"");
        source.AppendLine("#include \"Containers/StringConv.h\"");
        source.AppendLine("#include <bit>");
        if (hasInterfaceValues)
        {
            source.AppendLine("#include \"UObject/Interface.h\"");
        }
        if (properties.Any(static item => item.Property.NativeExtension is not null))
            source.AppendLine("#include <type_traits>");
        foreach (string header in headers)
        {
            source.Append("#include \"").Append(header).AppendLine("\"");
        }
        source.AppendLine();
        EmitHelpers(source, options.CppNamespace, hasInterfaceValues, hasTypedClassValues);
        EmitStructCodecs(
            source,
            structTypes.Where(type => supportedStructPaths.Contains(type.Path)).ToArray(),
            options.CppNamespace);
        EmitResultDescriptors(source, properties, functions, options.CppNamespace);
        EmitReadDispatcher(source, properties, options.CppNamespace);
        EmitWriteDispatcher(source, properties, options.CppNamespace);
        EmitInvokeDispatcher(source, functions, options.CppNamespace);
        EmitInvokeInt32x2Dispatcher(source, functions, options.CppNamespace);
        EmitInvokeFixedDispatcher(source, functions, options.CppNamespace);
        EmitDirectArenaDispatchers(source, properties, functions, options.CppNamespace);
        UnrealNativeObjectThunkGenerator.Emit(source, normalized, options.CppNamespace, diagnostics);

        return new UnrealNativeThunkGenerationResult(
            source.ToString().TrimEnd().ReplaceLineEndings("\n") + "\n",
            diagnostics
                .OrderBy(static diagnostic => diagnostic.MemberPath, StringComparer.Ordinal)
                .ThenBy(static diagnostic => diagnostic.Code, StringComparer.Ordinal)
                .ToArray());
    }

    private static void EmitHelpers(
        StringBuilder source,
        string cppNamespace,
        bool hasInterfaceValues,
        bool hasTypedClassValues)
    {
        source.Append("namespace ").Append(cppNamespace).AppendLine("::Private");
        source.AppendLine("{");
        source.AppendLine("void Succeed(FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    OutResult.Error = EFinareInvocationError::None;");
        source.AppendLine("    OutResult.HandleError = EFinareObjectHandleError::None;");
        source.AppendLine("    OutResult.Message.Reset();");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("bool Fail(");
        source.AppendLine("    FFinareInvocationResult& OutResult,");
        source.AppendLine("    EFinareInvocationError Error,");
        source.AppendLine("    FString Message)");
        source.AppendLine("{");
        source.AppendLine("    OutResult.Error = Error;");
        source.AppendLine("    OutResult.HandleError = EFinareObjectHandleError::None;");
        source.AppendLine("    OutResult.Message = MoveTemp(Message);");
        source.AppendLine("    return false;");
        source.AppendLine("}");
        source.AppendLine();
        if (hasInterfaceValues)
        {
            source.AppendLine("bool EncodeObject(");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.AppendLine("    UObject* Object,");
            source.AppendLine("    bool bClass,");
            source.AppendLine("    FFinareValue& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult);");
            source.AppendLine();
            source.AppendLine("template <typename TInterface>");
            source.AppendLine("bool EncodeInterface(");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.AppendLine("    const TScriptInterface<TInterface>& Value,");
            source.AppendLine("    FFinareValue& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult)");
            source.AppendLine("{");
            source.AppendLine("    return EncodeObject(Registry, Value.GetObject(), false, OutValue, OutResult);");
            source.AppendLine("}");
            source.AppendLine();
            source.AppendLine("template <typename TInterface>");
            source.AppendLine("bool DecodeInterface(");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.AppendLine("    const FFinareValue& Value,");
            source.AppendLine("    UClass* InterfaceClass,");
            source.AppendLine("    TScriptInterface<TInterface>& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult)");
            source.AppendLine("{");
            source.AppendLine("    FFinareObjectHandle Handle;");
            source.AppendLine("    if (!Value.TryGetObjectHandle(Handle, false))");
            source.AppendLine("    {");
            source.AppendLine("        return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
            source.AppendLine("            TEXT(\"Generated native interface argument has an incompatible value kind.\"));");
            source.AppendLine("    }");
            source.AppendLine("    if (Handle.IsNull())");
            source.AppendLine("    {");
            source.AppendLine("        OutValue = {};");
            source.AppendLine("        return true;");
            source.AppendLine("    }");
            source.AppendLine("    FFinareObjectHandleResult HandleResult;");
            source.AppendLine("    UObject* Object = Registry.ResolveObject(Handle, HandleResult);");
            source.AppendLine("    if (!HandleResult.IsSuccess())");
            source.AppendLine("    {");
            source.AppendLine("        OutResult.Error = EFinareInvocationError::ObjectHandleFailure;");
            source.AppendLine("        OutResult.HandleError = HandleResult.Error;");
            source.AppendLine("        OutResult.Message = MoveTemp(HandleResult.Message);");
            source.AppendLine("        return false;");
            source.AppendLine("    }");
            source.AppendLine("    if (Object == nullptr || InterfaceClass == nullptr ||");
            source.AppendLine("        !Object->GetClass()->ImplementsInterface(InterfaceClass))");
            source.AppendLine("    {");
            source.AppendLine("        return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
            source.AppendLine("            FString::Printf(TEXT(\"Object '%s' does not implement generated interface '%s'.\"),");
            source.AppendLine("                *GetNameSafe(Object), *GetNameSafe(InterfaceClass)));");
            source.AppendLine("    }");
            source.AppendLine("    OutValue.SetObject(Object);");
            source.AppendLine("    // Blueprint-only implementers have a null native interface address; the object identity is still valid.");
            source.AppendLine("    OutValue.SetInterface(static_cast<TInterface*>(Object->GetInterfaceAddress(InterfaceClass)));");
            source.AppendLine("    return true;");
            source.AppendLine("}");
            source.AppendLine();
        }
        source.AppendLine("template <typename TObjectType>");
        source.AppendLine("TObjectType* ResolveTarget(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    const TCHAR* ExpectedTypePath,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    TObjectType* TypedTarget = Cast<TObjectType>(Target);");
        source.AppendLine("    if (TypedTarget == nullptr)");
        source.AppendLine("    {");
        source.AppendLine("        Fail(");
        source.AppendLine("            OutResult,");
        source.AppendLine("            EFinareInvocationError::TargetTypeMismatch,");
        source.AppendLine("            FString::Printf(");
        source.AppendLine("                TEXT(\"Object '%s' is not a generated thunk target of type '%s'.\"),");
        source.AppendLine("                *GetNameSafe(Target),");
        source.AppendLine("                ExpectedTypePath));");
        source.AppendLine("    }");
        source.AppendLine("    return TypedTarget;");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("bool RequireArgumentCount(");
        source.AppendLine("    TConstArrayView<FFinareValue> Arguments,");
        source.AppendLine("    int32 Required,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    return Arguments.Num() == Required || Fail(");
        source.AppendLine("        OutResult,");
        source.AppendLine("        EFinareInvocationError::ArgumentCountMismatch,");
        source.AppendLine("        FString::Printf(");
        source.AppendLine("            TEXT(\"Generated native thunk requires %d arguments but received %d.\"),");
        source.AppendLine("            Required,");
        source.AppendLine("            Arguments.Num()));");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("bool FailUnknownMember(");
        source.AppendLine("    FFinareInvocationResult& OutResult,");
        source.AppendLine("    uint64 MemberId)");
        source.AppendLine("{");
        source.AppendLine("    return Fail(");
        source.AppendLine("        OutResult,");
        source.AppendLine("        EFinareInvocationError::InvalidMemberPath,");
        source.AppendLine("        FString::Printf(");
        source.AppendLine("            TEXT(\"Generated native member ID 0x%016llX is not registered.\"),");
        source.AppendLine("            static_cast<unsigned long long>(MemberId)));");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("template <typename TObjectType>");
        source.AppendLine("UObject* GetObjectPointer(TObjectType* Object)");
        source.AppendLine("{");
        source.AppendLine("    return reinterpret_cast<UObject*>(const_cast<std::remove_const_t<TObjectType>*>(Object));");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("template <typename TObjectType>");
        source.AppendLine("UObject* GetObjectPointer(const TObjectPtr<TObjectType>& Object)");
        source.AppendLine("{");
        source.AppendLine("    return GetObjectPointer(Object.Get());");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("template <typename TObjectType>");
        source.AppendLine("UObject* GetObjectPointer(const TSubclassOf<TObjectType>& Object)");
        source.AppendLine("{");
        source.AppendLine("    return Object.Get();");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("bool EncodeObject(");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    UObject* Object,");
        source.AppendLine("    bool bClass,");
        source.AppendLine("    FFinareValue& OutValue,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    if (Object == nullptr)");
        source.AppendLine("    {");
        source.AppendLine("        OutValue = FFinareValue::FromObjectHandle({}, bClass);");
        source.AppendLine("        return true;");
        source.AppendLine("    }");
        source.AppendLine("    FFinareObjectHandleResult HandleResult;");
        source.AppendLine("    const FFinareObjectHandle Handle = Registry.RegisterObject(Object, HandleResult);");
        source.AppendLine("    if (!HandleResult.IsSuccess())");
        source.AppendLine("    {");
        source.AppendLine("        OutResult.Error = EFinareInvocationError::ObjectHandleFailure;");
        source.AppendLine("        OutResult.HandleError = HandleResult.Error;");
        source.AppendLine("        OutResult.Message = MoveTemp(HandleResult.Message);");
        source.AppendLine("        return false;");
        source.AppendLine("    }");
        source.AppendLine("    OutValue = FFinareValue::FromObjectHandle(Handle, bClass);");
        source.AppendLine("    return true;");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("template <typename TObjectType>");
        source.AppendLine("bool DecodeObject(");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    const FFinareValue& Value,");
        source.AppendLine("    bool bClass,");
        source.AppendLine("    TObjectType*& OutObject,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    FFinareObjectHandle Handle;");
        source.AppendLine("    if (!Value.TryGetObjectHandle(Handle, bClass))");
        source.AppendLine("    {");
        source.AppendLine("        return Fail(");
        source.AppendLine("            OutResult,");
        source.AppendLine("            EFinareInvocationError::ValueTypeMismatch,");
        source.AppendLine("            TEXT(\"Generated native object argument has an incompatible value kind.\"));");
        source.AppendLine("    }");
        source.AppendLine("    if (Handle.IsNull())");
        source.AppendLine("    {");
        source.AppendLine("        OutObject = nullptr;");
        source.AppendLine("        return true;");
        source.AppendLine("    }");
        source.AppendLine("    FFinareObjectHandleResult HandleResult;");
        source.AppendLine("    UObject* Object = Registry.ResolveObject(Handle, HandleResult);");
        source.AppendLine("    if (!HandleResult.IsSuccess())");
        source.AppendLine("    {");
        source.AppendLine("        OutResult.Error = EFinareInvocationError::ObjectHandleFailure;");
        source.AppendLine("        OutResult.HandleError = HandleResult.Error;");
        source.AppendLine("        OutResult.Message = MoveTemp(HandleResult.Message);");
        source.AppendLine("        return false;");
        source.AppendLine("    }");
        source.AppendLine("    OutObject = Cast<TObjectType>(Object);");
        source.AppendLine("    return OutObject != nullptr || Fail(");
        source.AppendLine("        OutResult,");
        source.AppendLine("        EFinareInvocationError::ValueTypeMismatch,");
        source.AppendLine("        TEXT(\"Generated native object argument has an incompatible object type.\"));");
        source.AppendLine("}");
        source.AppendLine();
        if (hasTypedClassValues)
        {
            source.AppendLine("template <typename TObjectType>");
            source.AppendLine("bool DecodeObject(");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.AppendLine("    const FFinareValue& Value,");
            source.AppendLine("    bool bClass,");
            source.AppendLine("    TSubclassOf<TObjectType>& OutClass,");
            source.AppendLine("    FFinareInvocationResult& OutResult)");
            source.AppendLine("{");
            source.AppendLine("    UClass* ResolvedClass = nullptr;");
            source.AppendLine("    if (!DecodeObject(Registry, Value, bClass, ResolvedClass, OutResult))");
            source.AppendLine("    {");
            source.AppendLine("        return false;");
            source.AppendLine("    }");
            source.AppendLine("    if (ResolvedClass != nullptr &&");
            source.AppendLine("        !ResolvedClass->IsChildOf(TObjectType::StaticClass()))");
            source.AppendLine("    {");
            source.AppendLine("        return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
            source.AppendLine("            TEXT(\"Generated native class argument has an incompatible class type.\"));");
            source.AppendLine("    }");
            source.AppendLine("    OutClass = ResolvedClass;");
            source.AppendLine("    return true;");
            source.AppendLine("}");
            source.AppendLine();
        }
        source.AppendLine("template <typename TObjectType>");
        source.AppendLine("bool DecodeFixedObject(");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    const FFinareNativeValue& Value,");
        source.AppendLine("    TObjectType*& OutObject,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    if (Value.Kind != EFinareNativeValueKind::Object)");
        source.AppendLine("    {");
        source.AppendLine("        return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
        source.AppendLine("            TEXT(\"Generated fixed object argument has an incompatible value kind.\"));");
        source.AppendLine("    }");
        source.AppendLine("    const FFinareObjectHandle Handle{Value.Payload0};");
        source.AppendLine("    if (Handle.IsNull())");
        source.AppendLine("    {");
        source.AppendLine("        OutObject = nullptr;");
        source.AppendLine("        return true;");
        source.AppendLine("    }");
        source.AppendLine("    FFinareObjectHandleResult HandleResult;");
        source.AppendLine("    UObject* Object = Registry.ResolveObject(Handle, HandleResult);");
        source.AppendLine("    if (!HandleResult.IsSuccess())");
        source.AppendLine("    {");
        source.AppendLine("        OutResult.Error = EFinareInvocationError::ObjectHandleFailure;");
        source.AppendLine("        OutResult.HandleError = HandleResult.Error;");
        source.AppendLine("        OutResult.Message = MoveTemp(HandleResult.Message);");
        source.AppendLine("        return false;");
        source.AppendLine("    }");
        source.AppendLine("    OutObject = Cast<TObjectType>(Object);");
        source.AppendLine("    return OutObject != nullptr || Fail(OutResult,");
        source.AppendLine("        EFinareInvocationError::ValueTypeMismatch,");
        source.AppendLine("        TEXT(\"Generated fixed object argument has an incompatible object type.\"));");
        source.AppendLine("}");
        source.AppendLine();
        source.AppendLine("bool EncodeFixedObject(");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    UObject* Object,");
        source.AppendLine("    FFinareNativeValue& OutValue,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.AppendLine("    OutValue = {};");
        source.AppendLine("    OutValue.Kind = EFinareNativeValueKind::Object;");
        source.AppendLine("    if (Object == nullptr)");
        source.AppendLine("    {");
        source.AppendLine("        return true;");
        source.AppendLine("    }");
        source.AppendLine("    FFinareObjectHandleResult HandleResult;");
        source.AppendLine("    const FFinareObjectHandle Handle = Registry.RegisterObject(Object, HandleResult);");
        source.AppendLine("    if (!HandleResult.IsSuccess())");
        source.AppendLine("    {");
        source.AppendLine("        OutResult.Error = EFinareInvocationError::ObjectHandleFailure;");
        source.AppendLine("        OutResult.HandleError = HandleResult.Error;");
        source.AppendLine("        OutResult.Message = MoveTemp(HandleResult.Message);");
        source.AppendLine("        return false;");
        source.AppendLine("    }");
        source.AppendLine("    OutValue.Payload0 = Handle.Value;");
        source.AppendLine("    return true;");
        source.AppendLine("}");
        source.AppendLine("}");
        source.AppendLine();
    }

    private static void EmitStructCodecs(
        StringBuilder source,
        IReadOnlyList<UnrealReflectedType> structTypes,
        string cppNamespace)
    {
        if (structTypes.Count == 0)
        {
            return;
        }
        source.Append("namespace ").Append(cppNamespace).AppendLine("::Private");
        source.AppendLine("{");
        foreach (UnrealReflectedType type in structTypes)
        {
            string suffix = StructCodecSuffix(type.Path);
            source.Append("bool EncodeStruct_").Append(suffix).Append("(const ")
                .Append(type.NativeName).AppendLine("& Value,");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.AppendLine("    FFinareValue& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult);");
            source.Append("bool DecodeStruct_").Append(suffix).AppendLine("(");
            source.AppendLine("    const FFinareValue& Value,");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.Append("    ").Append(type.NativeName).AppendLine("& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult);");
        }
        source.AppendLine();
        foreach (UnrealReflectedType type in structTypes)
        {
            string suffix = StructCodecSuffix(type.Path);
            source.Append("bool EncodeStruct_").Append(suffix).Append("(const ")
                .Append(type.NativeName).AppendLine("& Value,");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.AppendLine("    FFinareValue& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult)");
            source.AppendLine("{");
            source.AppendLine("    TArray<FFinareValue> Fields;");
            source.Append("    Fields.Reserve(").Append(type.Properties.Count).AppendLine(");");
            for (int index = 0; index < type.Properties.Count; index++)
            {
                UnrealReflectedProperty field = type.Properties[index];
                source.Append("    FFinareValue Field").Append(index).AppendLine(";");
                EmitValueWrite(source, field.Type, $"Value.{field.Name}", $"Field{index}", 4);
                source.Append("    Fields.Add(MoveTemp(Field").Append(index).AppendLine("));");
            }
            source.Append("    OutValue = FFinareValue::FromStruct(MoveTemp(Fields), ")
                .Append(TypeIdLiteral(type.Path)).AppendLine(");");
            source.AppendLine("    return true;");
            source.AppendLine("}");
            source.AppendLine();

            source.Append("bool DecodeStruct_").Append(suffix).AppendLine("(");
            source.AppendLine("    const FFinareValue& Value,");
            source.AppendLine("    FFinareObjectRegistry& Registry,");
            source.Append("    ").Append(type.NativeName).AppendLine("& OutValue,");
            source.AppendLine("    FFinareInvocationResult& OutResult)");
            source.AppendLine("{");
            source.AppendLine("    TConstArrayView<FFinareValue> Fields;");
            source.Append("    if (!Value.TryGetStruct(").Append(TypeIdLiteral(type.Path))
                .Append(", Fields) || Fields.Num() != ").Append(type.Properties.Count).AppendLine(")");
            source.AppendLine("    {");
            source.AppendLine("        return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
            source.Append("            TEXT(").Append(CppStringLiteral(
                    $"Generated struct '{type.Path}' received an incompatible field layout."))
                .AppendLine("));");
            source.AppendLine("    }");
            for (int index = 0; index < type.Properties.Count; index++)
            {
                UnrealReflectedProperty field = type.Properties[index];
                EmitValueRead(
                    source,
                    field.Type,
                    $"Fields[{index}]",
                    $"DecodedField{index}",
                    4,
                    field.Path);
                source.Append("    OutValue.").Append(field.Name).Append(" = ");
                if (field.Type.Kind is UnrealValueKind.String or UnrealValueKind.Struct or
                    UnrealValueKind.Array or UnrealValueKind.Set or UnrealValueKind.Map)
                {
                    source.Append("MoveTemp(DecodedField").Append(index).Append(')');
                }
                else
                {
                    source.Append("DecodedField").Append(index);
                }
                source.AppendLine(";");
            }
            source.AppendLine("    return true;");
            source.AppendLine("}");
            source.AppendLine();
        }
        source.AppendLine("}");
        source.AppendLine();
    }

    private static void EmitResultDescriptors(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedProperty Property)> properties,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedFunction Function)> functions,
        string cppNamespace)
    {
        source.Append("bool ").Append(cppNamespace).AppendLine("::DescribeReadResult(");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    EFinareValueKind& OutKind,");
        source.AppendLine("    uint64& OutTypeId)");
        source.AppendLine("{");
        EmitMemberSwitchStart(source, properties.Count);
        foreach ((_, UnrealReflectedProperty property) in properties)
        {
            source.Append("    case ").Append(MemberIdLiteral(property.Path)).AppendLine(":");
            EmitResultDescriptorAssignment(source, property.Type, 8);
        }
        EmitMemberSwitchEnd(source, properties.Count, "false");
        source.AppendLine("}");
        source.AppendLine();

        source.Append("bool ").Append(cppNamespace).AppendLine("::DescribeInvokeResultCount(");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    uint32& OutResultCount)");
        source.AppendLine("{");
        EmitMemberSwitchStart(source, functions.Count);
        foreach ((_, UnrealReflectedFunction function) in functions)
        {
            int count = (function.ReturnType.Kind == UnrealValueKind.Void ? 0 : 1) +
                function.Parameters.Count(static parameter =>
                    parameter.Direction != UnrealParameterDirection.Input);
            source.Append("    case ").Append(MemberIdLiteral(function.Path)).AppendLine(":");
            source.Append("        OutResultCount = ").Append(count).AppendLine(";");
            source.AppendLine("        return true;");
        }
        EmitMemberSwitchEnd(source, functions.Count, "false");
        source.AppendLine("}");
        source.AppendLine();

        source.Append("bool ").Append(cppNamespace).AppendLine("::DescribeInvokeResult(");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    uint32 ResultIndex,");
        source.AppendLine("    EFinareValueKind& OutKind,");
        source.AppendLine("    uint64& OutTypeId)");
        source.AppendLine("{");
        EmitMemberSwitchStart(source, functions.Count);
        foreach ((_, UnrealReflectedFunction function) in functions)
        {
            var resultTypes = new List<UnrealTypeReference>();
            if (function.ReturnType.Kind != UnrealValueKind.Void)
            {
                resultTypes.Add(function.ReturnType);
            }
            resultTypes.AddRange(function.Parameters
                .Where(static parameter => parameter.Direction != UnrealParameterDirection.Input)
                .Select(static parameter => parameter.Type));
            source.Append("    case ").Append(MemberIdLiteral(function.Path)).AppendLine(":");
            if (resultTypes.Count == 0)
            {
                source.AppendLine("        return false;");
                continue;
            }
            source.AppendLine("        switch (ResultIndex)");
            source.AppendLine("        {");
            for (int index = 0; index < resultTypes.Count; index++)
            {
                source.Append("        case ").Append(index).AppendLine(":");
                EmitResultDescriptorAssignment(source, resultTypes[index], 12);
            }
            source.AppendLine("        default:");
            source.AppendLine("            return false;");
            source.AppendLine("        }");
        }
        EmitMemberSwitchEnd(source, functions.Count, "false");
        source.AppendLine("}");
        source.AppendLine();
    }

    // MSVC treats default-only switches as C4065 under Unreal's warnings-as-errors.
    private static void EmitMemberSwitchStart(StringBuilder source, int count)
    {
        if (count == 0) return;
        source.AppendLine("    switch (MemberId)");
        source.AppendLine("    {");
    }

    private static void EmitMemberSwitchEnd(StringBuilder source, int count, string fallback)
    {
        if (count > 0) source.AppendLine("    default:");
        source.Append(count > 0 ? "        return " : "    return ").Append(fallback).AppendLine(";");
        if (count > 0) source.AppendLine("    }");
    }

    private static void EmitResultDescriptorAssignment(
        StringBuilder source,
        UnrealTypeReference type,
        int indent)
    {
        string padding = new(' ', indent);
        source.Append(padding).Append("OutKind = EFinareValueKind::")
            .Append(NativeValueKind(type)).AppendLine(";");
        source.Append(padding).Append("OutTypeId = ").Append(type.Kind switch
        {
            UnrealValueKind.Enum => TypeIdLiteral(type.TypePath!),
            UnrealValueKind.Struct when !IsCoreStruct(type.TypePath) => TypeIdLiteral(type.TypePath!),
            UnrealValueKind.Array or UnrealValueKind.Set or UnrealValueKind.Map =>
                TypeIdLiteral(WireNativeName(type)),
            _ => "0ull",
        }).AppendLine(";");
        source.Append(padding).AppendLine("return true;");
    }

    private static void EmitReadDispatcher(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedProperty Property)> properties,
        string cppNamespace)
    {
        source.Append("bool ").Append(cppNamespace).AppendLine("::ReadProperty(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    FFinareValue& OutValue,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        EmitMemberSwitchStart(source, properties.Count);
        foreach ((UnrealReflectedType type, UnrealReflectedProperty property) in properties)
        {
            source.Append("    case ").Append(MemberIdLiteral(property.Path)).AppendLine(":");
            source.AppendLine("    {");
            if (!property.Access.Readable)
            {
                EmitFailure(source, "PropertyNotReadable", "Generated native property is not readable.", 8);
                source.AppendLine("    }");
                continue;
            }
            EmitResolveTarget(source, type, 8);
            EmitNativeFieldTypeCheck(source, property);
            EmitValueWrite(
                source,
                property.Type,
                $"TypedTarget->{property.Name}",
                "OutValue",
                8);
            source.AppendLine("        Succeed(OutResult);");
            source.AppendLine("        return true;");
            source.AppendLine("    }");
        }
        EmitMemberSwitchEnd(source, properties.Count, "FailUnknownMember(OutResult, MemberId)");
        source.AppendLine("}");
        source.AppendLine();
    }

    private static void EmitWriteDispatcher(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedProperty Property)> properties,
        string cppNamespace)
    {
        source.Append("bool ").Append(cppNamespace).AppendLine("::WriteProperty(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    const FFinareValue& Value,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        EmitMemberSwitchStart(source, properties.Count);
        foreach ((UnrealReflectedType type, UnrealReflectedProperty property) in properties)
        {
            source.Append("    case ").Append(MemberIdLiteral(property.Path)).AppendLine(":");
            source.AppendLine("    {");
            if (!property.Access.Writable)
            {
                EmitFailure(source, "PropertyNotWritable", "Generated native property is read-only.", 8);
                source.AppendLine("    }");
                continue;
            }
            EmitResolveTarget(source, type, 8);
            EmitNativeFieldTypeCheck(source, property);
            EmitValueRead(source, property.Type, "Value", "NativeValue", 8, property.Path);
            source.Append("        TypedTarget->").Append(property.Name).Append(" = ");
            if (property.Type.Kind is UnrealValueKind.String or
                UnrealValueKind.Array or UnrealValueKind.Set or UnrealValueKind.Map)
            {
                source.Append("MoveTemp(NativeValue)");
            }
            else
            {
                source.Append("NativeValue");
            }
            source.AppendLine(";");
            source.AppendLine("        Succeed(OutResult);");
            source.AppendLine("        return true;");
            source.AppendLine("    }");
        }
        EmitMemberSwitchEnd(source, properties.Count, "FailUnknownMember(OutResult, MemberId)");
        source.AppendLine("}");
        source.AppendLine();
    }

    private static void EmitNativeFieldTypeCheck(StringBuilder source, UnrealReflectedProperty property)
    {
        if (property.NativeExtension is null) return;
        source.Append("        static_assert(std::is_same_v<std::remove_cv_t<decltype(TypedTarget->")
            .Append(property.Name).Append(")>, ").Append(CppType(property.Type))
            .AppendLine(">, \"Native extension field type does not match its contract.\");");
    }

    private static void EmitInvokeDispatcher(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedFunction Function)> functions,
        string cppNamespace)
    {
        source.Append("bool ").Append(cppNamespace).AppendLine("::Invoke(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    TConstArrayView<FFinareValue> Arguments,");
        source.AppendLine("    FFinareValue& OutReturnValue,");
        source.AppendLine("    TArray<FFinareValue>& OutOutputValues,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        EmitMemberSwitchStart(source, functions.Count);
        foreach ((UnrealReflectedType type, UnrealReflectedFunction function) in functions)
        {
            int inputCount = function.Parameters.Count(static parameter =>
                parameter.Direction != UnrealParameterDirection.Output);
            int outputCount = function.Parameters.Count(static parameter =>
                parameter.Direction != UnrealParameterDirection.Input);
            source.Append("    case ").Append(MemberIdLiteral(function.Path)).AppendLine(":");
            source.AppendLine("    {");
            source.Append("        if (!RequireArgumentCount(Arguments, ")
                .Append(inputCount).AppendLine(", OutResult))");
            source.AppendLine("        {");
            source.AppendLine("            return false;");
            source.AppendLine("        }");
            if (!function.Traits.Static)
            {
                EmitResolveFunctionTarget(source, type, function, 8);
            }
            source.AppendLine("        OutOutputValues.Reset();");
            if (outputCount > 0)
            {
                source.Append("        OutOutputValues.Reserve(").Append(outputCount).AppendLine(");");
            }
            int inputIndex = 0;
            for (int index = 0; index < function.Parameters.Count; index++)
            {
                UnrealReflectedParameter parameter = function.Parameters[index];
                if (parameter.Direction == UnrealParameterDirection.Output)
                {
                    source.Append("        ").Append(CppType(parameter.Type)).Append(" Argument")
                        .Append(index).Append(" = ").Append(CppDefault(parameter.Type)).AppendLine(";");
                }
                else
                {
                    EmitValueRead(
                        source,
                        parameter.Type,
                        $"Arguments[{inputIndex}]",
                        $"Argument{index}",
                        8,
                        function.Path);
                    inputIndex++;
                }
            }

            string arguments = string.Join(", ", Enumerable.Range(0, function.Parameters.Count)
                .Select(static index => $"Argument{index}"));
            string invocation = FunctionInvocation(type, function, arguments);
            if (function.ReturnType.Kind == UnrealValueKind.Void)
            {
                source.Append("        ").Append(invocation).AppendLine(";");
                source.AppendLine("        OutReturnValue = {};");
            }
            else
            {
                source.Append("        ").Append(CppType(function.ReturnType))
                    .Append(" ReturnValue = ").Append(invocation).AppendLine(";");
                EmitValueWrite(source, function.ReturnType, "ReturnValue", "OutReturnValue", 8);
            }
            int outputIndex = 0;
            for (int index = 0; index < function.Parameters.Count; index++)
            {
                UnrealReflectedParameter parameter = function.Parameters[index];
                if (parameter.Direction == UnrealParameterDirection.Input)
                {
                    continue;
                }
                source.Append("        FFinareValue EncodedOutput")
                    .Append(outputIndex).AppendLine(";");
                EmitValueWrite(
                    source,
                    parameter.Type,
                    $"Argument{index}",
                    $"EncodedOutput{outputIndex}",
                    8);
                source.Append("        OutOutputValues.Add(MoveTemp(EncodedOutput")
                    .Append(outputIndex).AppendLine("));");
                outputIndex++;
            }
            source.AppendLine("        Succeed(OutResult);");
            source.AppendLine("        return true;");
            source.AppendLine("    }");
        }
        EmitMemberSwitchEnd(source, functions.Count, "FailUnknownMember(OutResult, MemberId)");
        source.AppendLine("}");
    }

    private static void EmitInvokeInt32x2Dispatcher(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedFunction Function)> functions,
        string cppNamespace)
    {
        source.AppendLine();
        source.Append("bool ").Append(cppNamespace).AppendLine("::InvokeInt32x2(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    int32 Argument0,");
        source.AppendLine("    int32 Argument1,");
        source.AppendLine("    int32& OutReturnValue,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        var scalarFunctions = functions
            .Where(static item => IsInt32x2Signature(item.Function))
            .ToArray();
        if (scalarFunctions.Length == 0)
        {
            source.AppendLine("    return FailUnknownMember(OutResult, MemberId);");
            source.AppendLine("}");
            return;
        }
        source.AppendLine("    switch (MemberId)");
        source.AppendLine("    {");
        foreach ((UnrealReflectedType type, UnrealReflectedFunction function) in
                 scalarFunctions)
        {
            source.Append("    case ").Append(MemberIdLiteral(function.Path)).AppendLine(":");
            source.AppendLine("    {");
            if (!function.Traits.Static)
            {
                EmitResolveFunctionTarget(source, type, function, 8);
            }
            source.Append("        OutReturnValue = ")
                .Append(FunctionInvocation(type, function, "Argument0, Argument1"))
                .AppendLine(";");
            source.AppendLine("        Succeed(OutResult);");
            source.AppendLine("        return true;");
            source.AppendLine("    }");
        }
        source.AppendLine("    default:");
        source.AppendLine("        return FailUnknownMember(OutResult, MemberId);");
        source.AppendLine("    }");
        source.AppendLine("}");
    }

    private static bool IsInt32x2Signature(UnrealReflectedFunction function) =>
        function.ReturnType.Kind == UnrealValueKind.Int32 &&
        function.Parameters.Count == 2 &&
        function.Parameters.All(static parameter =>
            parameter.Direction == UnrealParameterDirection.Input &&
            parameter.Type.Kind == UnrealValueKind.Int32);

    private static void EmitInvokeFixedDispatcher(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedFunction Function)> functions,
        string cppNamespace)
    {
        source.AppendLine();
        source.Append("bool ").Append(cppNamespace).AppendLine("::InvokeFixed(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    TConstArrayView<FFinareNativeValue> Arguments,");
        source.AppendLine("    FFinareNativeValue* OutReturnValue,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        var fixedFunctions = functions
            .Where(static item => IsFixedSignature(item.Function))
            .ToArray();
        if (fixedFunctions.Length == 0)
        {
            source.AppendLine("    return FailUnknownMember(OutResult, MemberId);");
            source.AppendLine("}");
            return;
        }
        source.AppendLine("    switch (MemberId)");
        source.AppendLine("    {");
        foreach ((UnrealReflectedType type, UnrealReflectedFunction function) in
                 fixedFunctions)
        {
            source.Append("    case ").Append(MemberIdLiteral(function.Path)).AppendLine(":");
            source.AppendLine("    {");
            source.Append("        if (Arguments.Num() != ").Append(function.Parameters.Count)
                .AppendLine(")");
            source.AppendLine("        {");
            source.AppendLine("            return Fail(OutResult, EFinareInvocationError::ArgumentCountMismatch,");
            source.Append("                TEXT(\"Generated fixed thunk requires ")
                .Append(function.Parameters.Count).AppendLine(" arguments.\"));");
            source.AppendLine("        }");
            if (!function.Traits.Static)
            {
                EmitResolveFunctionTarget(source, type, function, 8);
            }
            EmitFixedResultValidation(source, function.ReturnType);
            for (int index = 0; index < function.Parameters.Count; index++)
            {
                EmitFixedValueRead(
                    source,
                    function.Parameters[index].Type,
                    $"Arguments[{index}]",
                    $"Argument{index}",
                    8);
            }
            string arguments = string.Join(", ", Enumerable.Range(0, function.Parameters.Count)
                .Select(static index => $"Argument{index}"));
            string invocation = FunctionInvocation(type, function, arguments);
            if (function.ReturnType.Kind == UnrealValueKind.Void)
            {
                source.Append("        ").Append(invocation).AppendLine(";");
            }
            else
            {
                source.Append("        ").Append(CppType(function.ReturnType))
                    .Append(" ReturnValue = ").Append(invocation).AppendLine(";");
                EmitFixedValueWrite(
                    source,
                    function.ReturnType,
                    "ReturnValue",
                    "(*OutReturnValue)",
                    8);
            }
            source.AppendLine("        Succeed(OutResult);");
            source.AppendLine("        return true;");
            source.AppendLine("    }");
        }
        source.AppendLine("    default:");
        source.AppendLine("        return FailUnknownMember(OutResult, MemberId);");
        source.AppendLine("    }");
        source.AppendLine("}");
    }

    private static bool IsFixedSignature(UnrealReflectedFunction function) =>
        function.Parameters.Count <= 4 &&
        IsFixedValueType(function.ReturnType, allowVoid: true) &&
        function.Parameters.All(static parameter =>
            parameter.Direction == UnrealParameterDirection.Input &&
            IsFixedValueType(parameter.Type, allowVoid: false));

    private static bool IsFixedValueType(UnrealTypeReference type, bool allowVoid) =>
        (allowVoid && type.Kind == UnrealValueKind.Void) ||
        type.Kind is UnrealValueKind.Boolean or UnrealValueKind.Int8 or UnrealValueKind.UInt8 or
            UnrealValueKind.Int16 or UnrealValueKind.UInt16 or
            UnrealValueKind.Int32 or UnrealValueKind.UInt32 or
            UnrealValueKind.Int64 or UnrealValueKind.UInt64 or
            UnrealValueKind.Float32 or UnrealValueKind.Float64 or
            UnrealValueKind.Object ||
        type.Kind == UnrealValueKind.Struct &&
            (type.TypePath == "/Script/CoreUObject.Vector" ||
             type.TypePath == "/Script/CoreUObject.Rotator");

    private static void EmitFixedResultValidation(
        StringBuilder source,
        UnrealTypeReference type)
    {
        if (type.Kind == UnrealValueKind.Void)
        {
            source.AppendLine("        if (OutReturnValue != nullptr)");
        }
        else
        {
            source.Append("        if (OutReturnValue == nullptr || OutReturnValue->Kind != ")
                .Append(FixedNativeKind(type)).AppendLine(")");
        }
        source.AppendLine("        {");
        source.AppendLine("            return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
        source.AppendLine("                TEXT(\"Generated fixed thunk result descriptor is incompatible.\"));");
        source.AppendLine("        }");
    }

    private static void EmitFixedValueRead(
        StringBuilder source,
        UnrealTypeReference type,
        string expression,
        string variable,
        int indent)
    {
        string padding = new(' ', indent);
        source.Append(padding).Append("if (").Append(expression).Append(".Kind != ")
            .Append(FixedNativeKind(type)).AppendLine(")");
        source.Append(padding).AppendLine("{");
        source.Append(padding).AppendLine("    return Fail(OutResult, EFinareInvocationError::ValueTypeMismatch,");
        source.Append(padding).AppendLine("        TEXT(\"Generated fixed argument has an incompatible value kind.\"));");
        source.Append(padding).AppendLine("}");
        switch (type.Kind)
        {
            case UnrealValueKind.Boolean:
                source.Append(padding).Append("bool ").Append(variable).Append(" = ")
                    .Append(expression).AppendLine(".Payload0 != 0;");
                break;
            case UnrealValueKind.Int8:
                source.Append(padding).Append("int8 ").Append(variable)
                    .Append(" = static_cast<int8>(static_cast<int64>(").Append(expression).AppendLine(".Payload0));");
                break;
            case UnrealValueKind.UInt8:
                source.Append(padding).Append("uint8 ").Append(variable)
                    .Append(" = static_cast<uint8>(").Append(expression).AppendLine(".Payload0);");
                break;
            case UnrealValueKind.Int16:
                source.Append(padding).Append("int16 ").Append(variable)
                    .Append(" = static_cast<int16>(static_cast<int64>(").Append(expression).AppendLine(".Payload0));");
                break;
            case UnrealValueKind.UInt16:
                source.Append(padding).Append("uint16 ").Append(variable)
                    .Append(" = static_cast<uint16>(").Append(expression).AppendLine(".Payload0);");
                break;
            case UnrealValueKind.Int32:
                source.Append(padding).Append("int32 ").Append(variable)
                    .Append(" = static_cast<int32>(").Append(expression).AppendLine(".Payload0);");
                break;
            case UnrealValueKind.UInt32:
                source.Append(padding).Append("uint32 ").Append(variable)
                    .Append(" = static_cast<uint32>(").Append(expression).AppendLine(".Payload0);");
                break;
            case UnrealValueKind.Int64:
                source.Append(padding).Append("int64 ").Append(variable)
                    .Append(" = static_cast<int64>(").Append(expression).AppendLine(".Payload0);");
                break;
            case UnrealValueKind.UInt64:
                source.Append(padding).Append("uint64 ").Append(variable)
                    .Append(" = ").Append(expression).AppendLine(".Payload0;");
                break;
            case UnrealValueKind.Float32:
                source.Append(padding).Append("float ").Append(variable)
                    .Append(" = std::bit_cast<float>(static_cast<uint32>(").Append(expression).AppendLine(".Payload0));");
                break;
            case UnrealValueKind.Float64:
                source.Append(padding).Append("double ").Append(variable)
                    .Append(" = std::bit_cast<double>(").Append(expression).AppendLine(".Payload0);");
                break;
            case UnrealValueKind.Object:
                source.Append(padding).Append(CppType(type)).Append(' ').Append(variable)
                    .AppendLine(" = nullptr;");
                source.Append(padding).Append("if (!DecodeFixedObject(Registry, ").Append(expression)
                    .Append(", ").Append(variable).AppendLine(", OutResult))");
                source.Append(padding).AppendLine("{");
                source.Append(padding).AppendLine("    return false;");
                source.Append(padding).AppendLine("}");
                break;
            case UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Rotator":
                source.Append(padding).Append("FRotator ").Append(variable)
                    .Append("(std::bit_cast<double>(").Append(expression).Append(".Payload0), std::bit_cast<double>(")
                    .Append(expression).Append(".Payload1), std::bit_cast<double>(")
                    .Append(expression).AppendLine(".Payload2));");
                break;
            default:
                source.Append(padding).Append("FVector ").Append(variable)
                    .Append("(std::bit_cast<double>(").Append(expression).Append(".Payload0), std::bit_cast<double>(")
                    .Append(expression).Append(".Payload1), std::bit_cast<double>(")
                    .Append(expression).AppendLine(".Payload2));");
                break;
        }
    }

    private static void EmitFixedValueWrite(
        StringBuilder source,
        UnrealTypeReference type,
        string expression,
        string destination,
        int indent)
    {
        string padding = new(' ', indent);
        if (type.Kind == UnrealValueKind.Object)
        {
            source.Append(padding).Append("if (!EncodeFixedObject(Registry, GetObjectPointer(")
                .Append(expression).Append("), ").Append(destination).AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        source.Append(padding).Append(destination).AppendLine(" = {};");
        source.Append(padding).Append(destination).Append(".Kind = ")
            .Append(FixedNativeKind(type)).AppendLine(";");
        switch (type.Kind)
        {
            case UnrealValueKind.Boolean:
                source.Append(padding).Append(destination).Append(".Payload0 = ")
                    .Append(expression).AppendLine(" ? 1 : 0;");
                break;
            case UnrealValueKind.Int8:
            case UnrealValueKind.Int16:
            case UnrealValueKind.Int32:
            case UnrealValueKind.Int64:
                source.Append(padding).Append(destination).Append(".Payload0 = static_cast<uint64>(static_cast<int64>(")
                    .Append(expression).AppendLine("));");
                break;
            case UnrealValueKind.UInt8:
            case UnrealValueKind.UInt16:
            case UnrealValueKind.UInt32:
            case UnrealValueKind.UInt64:
                source.Append(padding).Append(destination).Append(".Payload0 = static_cast<uint64>(")
                    .Append(expression).AppendLine(");");
                break;
            case UnrealValueKind.Float32:
                source.Append(padding).Append(destination).Append(".Payload0 = std::bit_cast<uint32>(")
                    .Append(expression).AppendLine(");");
                break;
            case UnrealValueKind.Float64:
                source.Append(padding).Append(destination).Append(".Payload0 = std::bit_cast<uint64>(")
                    .Append(expression).AppendLine(");");
                break;
            case UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Rotator":
                source.Append(padding).Append(destination).Append(".Payload0 = std::bit_cast<uint64>(").Append(expression).AppendLine(".Pitch);");
                source.Append(padding).Append(destination).Append(".Payload1 = std::bit_cast<uint64>(").Append(expression).AppendLine(".Yaw);");
                source.Append(padding).Append(destination).Append(".Payload2 = std::bit_cast<uint64>(").Append(expression).AppendLine(".Roll);");
                break;
            default:
                source.Append(padding).Append(destination).Append(".Payload0 = std::bit_cast<uint64>(").Append(expression).AppendLine(".X);");
                source.Append(padding).Append(destination).Append(".Payload1 = std::bit_cast<uint64>(").Append(expression).AppendLine(".Y);");
                source.Append(padding).Append(destination).Append(".Payload2 = std::bit_cast<uint64>(").Append(expression).AppendLine(".Z);");
                break;
        }
    }

    private static string FixedNativeKind(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.Boolean => "EFinareNativeValueKind::Boolean",
        UnrealValueKind.Int8 => "EFinareNativeValueKind::Int8",
        UnrealValueKind.UInt8 => "EFinareNativeValueKind::UInt8",
        UnrealValueKind.Int16 => "EFinareNativeValueKind::Int16",
        UnrealValueKind.UInt16 => "EFinareNativeValueKind::UInt16",
        UnrealValueKind.Int32 => "EFinareNativeValueKind::Int32",
        UnrealValueKind.UInt32 => "EFinareNativeValueKind::UInt32",
        UnrealValueKind.Int64 => "EFinareNativeValueKind::Int64",
        UnrealValueKind.UInt64 => "EFinareNativeValueKind::UInt64",
        UnrealValueKind.Float32 => "EFinareNativeValueKind::Float32",
        UnrealValueKind.Float64 => "EFinareNativeValueKind::Float64",
        UnrealValueKind.Object => "EFinareNativeValueKind::Object",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Vector" =>
            "EFinareNativeValueKind::Vector3",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Rotator" =>
            "EFinareNativeValueKind::Rotator3",
        _ => throw new ArgumentOutOfRangeException(nameof(type)),
    };

    private static bool IsDirectArenaValueType(UnrealTypeReference type, bool allowVoid) =>
        IsFixedValueType(type, allowVoid) ||
        type.Kind is UnrealValueKind.String or UnrealValueKind.Name or UnrealValueKind.Text or UnrealValueKind.Enum ||
        type.Kind == UnrealValueKind.Struct && type.TypePath == "/Script/CoreUObject.Transform";

    private static string DirectNativeKind(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.String => "EFinareNativeValueKind::String",
        UnrealValueKind.Name => "EFinareNativeValueKind::Name",
        UnrealValueKind.Text => "EFinareNativeValueKind::Text",
        UnrealValueKind.Enum => "EFinareNativeValueKind::Enum",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform" => "EFinareNativeValueKind::Transform",
        _ => FixedNativeKind(type),
    };

    private static void EmitDirectArenaDispatchers(
        StringBuilder source,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedProperty Property)> properties,
        IReadOnlyList<(UnrealReflectedType Type, UnrealReflectedFunction Function)> functions,
        string cppNamespace)
    {
        source.AppendLine();
        source.Append("namespace ").Append(cppNamespace).AppendLine("::Private");
        source.AppendLine("{");
        source.AppendLine("inline bool DirectDecodeUtf8(const FFinareNativeValue& Cell, EFinareNativeValueKind Kind, const uint8* Buffer, uint32 EntryBytes, FString& OutStr)");
        source.AppendLine("{");
        source.AppendLine("    if (Cell.Kind != Kind || Cell.Flags != EFinareNativeValueFlags::ArenaBacked || Cell.TypeId != 0 || Cell.Reserved16 != 0 || Cell.Auxiliary != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 || Cell.Payload0 > EntryBytes || Cell.Payload1 > EntryBytes - Cell.Payload0 || Cell.Payload1 > static_cast<uint64>(MAX_int32)) return false;");
        source.AppendLine("    if (Cell.Payload1 == 0) { OutStr.Reset(); return true; }");
        source.AppendLine("    if (Buffer == nullptr) return false;");
        source.AppendLine("    const FUTF8ToTCHAR Conv(reinterpret_cast<const UTF8CHAR*>(Buffer + Cell.Payload0), static_cast<int32>(Cell.Payload1));");
        source.AppendLine("    OutStr = FString(Conv.Length(), Conv.Get());");
        source.AppendLine("    return true;");
        source.AppendLine("}");
        source.AppendLine("inline bool DirectEncodeUtf8(const FString& Str, EFinareNativeValueKind Kind, uint8* Buffer, uint32 Capacity, uint32& InOutCursor, FFinareNativeValue& OutCell)");
        source.AppendLine("{");
        source.AppendLine("    const FTCHARToUTF8 Utf8(*Str);");
        source.AppendLine("    const uint32 Len = static_cast<uint32>(Utf8.Length());");
        source.AppendLine("    if (InOutCursor > Capacity || Len > Capacity - InOutCursor) return false;");
        source.AppendLine("    if (Len > 0) { if (Buffer == nullptr) return false; FMemory::Memcpy(Buffer + InOutCursor, Utf8.Get(), Len); }");
        source.AppendLine("    OutCell = {}; OutCell.Kind = Kind; OutCell.Flags = EFinareNativeValueFlags::ArenaBacked; OutCell.Payload0 = InOutCursor; OutCell.Payload1 = Len;");
        source.AppendLine("    InOutCursor += Len; return true;");
        source.AppendLine("}");
        source.AppendLine("inline bool DirectDecodeTransform(const FFinareNativeValue& Cell, const uint8* Buffer, uint32 EntryBytes, FTransform& OutValue)");
        source.AppendLine("{");
        source.AppendLine("    constexpr uint32 Bytes = 10u * sizeof(double);");
        source.AppendLine("    if (Cell.Kind != EFinareNativeValueKind::Transform || Cell.Flags != EFinareNativeValueFlags::ArenaBacked || Cell.TypeId != 0 || Cell.Payload1 != Bytes || Cell.Payload2 != 0 || Cell.Payload3 != 0 || Cell.Payload0 > EntryBytes || Bytes > EntryBytes - Cell.Payload0 || Buffer == nullptr) return false;");
        source.AppendLine("    double V[10]; FMemory::Memcpy(V, Buffer + Cell.Payload0, Bytes);");
        source.AppendLine("    OutValue = FTransform(FQuat(V[0], V[1], V[2], V[3]), FVector(V[4], V[5], V[6]), FVector(V[7], V[8], V[9]));");
        source.AppendLine("    return true;");
        source.AppendLine("}");
        source.AppendLine("inline bool DirectEncodeTransform(const FTransform& Value, uint8* Buffer, uint32 Capacity, uint32& InOutCursor, FFinareNativeValue& OutCell)");
        source.AppendLine("{");
        source.AppendLine("    constexpr uint32 Bytes = 10u * sizeof(double);");
        source.AppendLine("    if (InOutCursor > Capacity || Bytes > Capacity - InOutCursor || Buffer == nullptr) return false;");
        source.AppendLine("    const FQuat R = Value.GetRotation(); const FVector T = Value.GetTranslation(); const FVector S = Value.GetScale3D();");
        source.AppendLine("    const double V[10] = { R.X, R.Y, R.Z, R.W, T.X, T.Y, T.Z, S.X, S.Y, S.Z };");
        source.AppendLine("    FMemory::Memcpy(Buffer + InOutCursor, V, Bytes);");
        source.AppendLine("    OutCell = {}; OutCell.Kind = EFinareNativeValueKind::Transform; OutCell.Flags = EFinareNativeValueFlags::ArenaBacked; OutCell.Payload0 = InOutCursor; OutCell.Payload1 = Bytes;");
        source.AppendLine("    InOutCursor += Bytes; return true;");
        source.AppendLine("}");
        source.AppendLine("}");

        var directReadProps = properties.Where(static item =>
            item.Property.Access.Readable &&
            item.Property.NativeExtension is null &&
            !ContainsTypedClassValue(item.Property.Type) &&
            !ContainsInterfaceValue(item.Property.Type) &&
            IsDirectArenaValueType(item.Property.Type, allowVoid: false)).ToArray();

        source.AppendLine();
        source.Append("bool ").Append(cppNamespace).AppendLine("::ReadPropertyDirect(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    FFinareNativeCallFrame& Frame,");
        source.AppendLine("    uint32 EntryByteCount,");
        source.AppendLine("    bool& bOutHandled,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        source.AppendLine("    bOutHandled = false;");
        if (directReadProps.Length > 0)
        {
            source.AppendLine("    if (Frame.ResultCount != 1 || Frame.ResultCapacity < 1 || Frame.Results == nullptr) return false;");
            source.AppendLine("    switch (MemberId)");
            source.AppendLine("    {");
            foreach (var (type, property) in directReadProps)
            {
                source.Append("    case ").Append(MemberIdLiteral(property.Path)).AppendLine(":");
                source.AppendLine("    {");
                EmitDirectDescriptorCheck(source, property.Type, "Frame.Results[0]", "return false;", 8);
                EmitResolveTarget(source, type, 8);
                source.AppendLine("        uint32 ByteCursor = EntryByteCount;");
                EmitDirectEncode(source, property.Type, $"TypedTarget->{property.Name}", "Frame.Results[0]", "Frame.ByteBuffer", "Frame.ByteCapacity", "ByteCursor", handleOverflow: false, 8);
                source.AppendLine("        Frame.ByteCount = ByteCursor;");
                source.AppendLine("        Succeed(OutResult); bOutHandled = true; return true;");
                source.AppendLine("    }");
            }
            source.AppendLine("    default: return false;");
            source.AppendLine("    }");
        }
        else
        {
            source.AppendLine("    return false;");
        }
        source.AppendLine("}");

        var directWriteProps = properties.Where(static item =>
            item.Property.Access.Writable &&
            item.Property.NativeExtension is null &&
            !ContainsTypedClassValue(item.Property.Type) &&
            !ContainsInterfaceValue(item.Property.Type) &&
            IsDirectArenaValueType(item.Property.Type, allowVoid: false)).ToArray();

        source.AppendLine();
        source.Append("bool ").Append(cppNamespace).AppendLine("::WritePropertyDirect(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    const FFinareNativeCallFrame& Frame,");
        source.AppendLine("    uint32 EntryByteCount,");
        source.AppendLine("    bool& bOutHandled,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        source.AppendLine("    bOutHandled = false;");
        if (directWriteProps.Length > 0)
        {
            source.AppendLine("    if (Frame.ArgumentCount != 1 || Frame.Arguments == nullptr) return false;");
            source.AppendLine("    switch (MemberId)");
            source.AppendLine("    {");
            foreach (var (type, property) in directWriteProps)
            {
                source.Append("    case ").Append(MemberIdLiteral(property.Path)).AppendLine(":");
                source.AppendLine("    {");
                EmitResolveTarget(source, type, 8);
                EmitDirectDecode(source, property.Type, "Frame.Arguments[0]", "Value", "Frame.ByteBuffer", "EntryByteCount", 8);
                source.Append("        TypedTarget->").Append(property.Name).AppendLine(" = Value;");
                source.AppendLine("        Succeed(OutResult); bOutHandled = true; return true;");
                source.AppendLine("    }");
            }
            source.AppendLine("    default: return false;");
            source.AppendLine("    }");
        }
        else
        {
            source.AppendLine("    return false;");
        }
        source.AppendLine("}");

        var directFunctions = functions.Where(static item =>
            item.Function.NativeBinding is null &&
            item.Function.Parameters.Count <= 4 &&
            !ContainsTypedClassValue(item.Function.ReturnType) &&
            !ContainsInterfaceValue(item.Function.ReturnType) &&
            IsDirectArenaValueType(item.Function.ReturnType, allowVoid: true) &&
            item.Function.Parameters.All(static p =>
                p.Direction == UnrealParameterDirection.Input &&
                !ContainsTypedClassValue(p.Type) &&
                !ContainsInterfaceValue(p.Type) &&
                IsDirectArenaValueType(p.Type, allowVoid: false))).ToArray();

        source.AppendLine();
        source.Append("bool ").Append(cppNamespace).AppendLine("::InvokeDirect(");
        source.AppendLine("    UObject* Target,");
        source.AppendLine("    FFinareObjectRegistry& Registry,");
        source.AppendLine("    uint64 MemberId,");
        source.AppendLine("    FFinareNativeCallFrame& Frame,");
        source.AppendLine("    uint32 EntryByteCount,");
        source.AppendLine("    bool& bOutHandled,");
        source.AppendLine("    bool& bOutBufferTooSmall,");
        source.AppendLine("    FFinareValue& OutOverflowReturnValue,");
        source.AppendLine("    FFinareInvocationResult& OutResult)");
        source.AppendLine("{");
        source.Append("    using namespace ").Append(cppNamespace).AppendLine("::Private;");
        source.AppendLine("    bOutHandled = false; bOutBufferTooSmall = false;");
        if (directFunctions.Length > 0)
        {
            source.AppendLine("    switch (MemberId)");
            source.AppendLine("    {");
            foreach (var (type, function) in directFunctions)
            {
                int expectedResults = function.ReturnType.Kind == UnrealValueKind.Void ? 0 : 1;
                source.Append("    case ").Append(MemberIdLiteral(function.Path)).AppendLine(":");
                source.AppendLine("    {");
                source.Append("        if (Frame.ArgumentCount != ").Append(function.Parameters.Count)
                    .Append(" || Frame.ResultCount != ").Append(expectedResults)
                    .Append(" || Frame.ResultCapacity < ").Append(expectedResults)
                    .AppendLine(expectedResults > 0 ? " || Frame.Results == nullptr) return false;" : ") return false;");
                if (expectedResults > 0)
                {
                    EmitDirectDescriptorCheck(source, function.ReturnType, "Frame.Results[0]", "return false;", 8);
                }
                if (!function.Traits.Static)
                {
                    EmitResolveFunctionTarget(source, type, function, 8);
                }
                for (int index = 0; index < function.Parameters.Count; index++)
                {
                    EmitDirectDecode(source, function.Parameters[index].Type, $"Frame.Arguments[{index}]", $"Argument{index}", "Frame.ByteBuffer", "EntryByteCount", 8);
                }
                string args = string.Join(", ", Enumerable.Range(0, function.Parameters.Count).Select(static i => $"Argument{i}"));
                string invocation = FunctionInvocation(type, function, args);
                if (expectedResults == 0)
                {
                    source.Append("        ").Append(invocation).AppendLine(";");
                    source.AppendLine("        Frame.ResultCount = 0; Frame.ByteCount = EntryByteCount;");
                }
                else
                {
                    source.Append("        ").Append(CppType(function.ReturnType)).Append(" ReturnValue = ").Append(invocation).AppendLine(";");
                    source.AppendLine("        uint32 ByteCursor = EntryByteCount;");
                    EmitDirectEncode(source, function.ReturnType, "ReturnValue", "Frame.Results[0]", "Frame.ByteBuffer", "Frame.ByteCapacity", "ByteCursor", handleOverflow: true, 8);
                    source.AppendLine("        Frame.ResultCount = 1; Frame.ByteCount = ByteCursor;");
                }
                source.AppendLine("        Succeed(OutResult); bOutHandled = true; return true;");
                source.AppendLine("    }");
            }
            source.AppendLine("    default: return false;");
            source.AppendLine("    }");
        }
        else
        {
            source.AppendLine("    return false;");
        }
        source.AppendLine("}");
    }

    private static void EmitDirectDescriptorCheck(
        StringBuilder source,
        UnrealTypeReference type,
        string expr,
        string onFail,
        int indent)
    {
        string pad = new(' ', indent);
        string kind = DirectNativeKind(type);
        string condition = type.Kind switch
        {
            UnrealValueKind.Enum => $"{expr}.Kind != {kind} || {expr}.Flags != EFinareNativeValueFlags::None || {expr}.TypeId != {TypeIdLiteral(type.TypePath!)} || {expr}.Reserved16 != 0 || {expr}.Auxiliary != 0",
            UnrealValueKind.String or UnrealValueKind.Name or UnrealValueKind.Text => $"{expr}.Kind != {kind} || {expr}.Flags != EFinareNativeValueFlags::ArenaBacked || {expr}.TypeId != 0 || {expr}.Reserved16 != 0 || {expr}.Auxiliary != 0",
            UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform" => $"{expr}.Kind != {kind} || {expr}.Flags != EFinareNativeValueFlags::ArenaBacked || {expr}.TypeId != 0 || {expr}.Reserved16 != 0 || {expr}.Auxiliary != 0 || ({expr}.Payload1 != 0 && {expr}.Payload1 != 80)",
            _ => $"{expr}.Kind != {kind} || {expr}.Flags != EFinareNativeValueFlags::None || {expr}.TypeId != 0 || {expr}.Reserved16 != 0 || {expr}.Auxiliary != 0",
        };
        source.Append(pad).Append("if (").Append(condition).Append(") ").AppendLine(onFail);
    }

    private static void EmitDirectDecode(
        StringBuilder source,
        UnrealTypeReference type,
        string cellExpr,
        string varName,
        string bufferExpr,
        string entryBytesExpr,
        int indent)
    {
        string pad = new(' ', indent);
        if (IsFixedValueType(type, allowVoid: false))
        {
            source.Append(pad).Append("if (").Append(cellExpr).Append(".Flags != EFinareNativeValueFlags::None || ").Append(cellExpr).Append(".TypeId != 0 || ").Append(cellExpr).Append(".Reserved16 != 0 || ").Append(cellExpr).AppendLine(".Auxiliary != 0) return false;");
            EmitFixedValueRead(source, type, cellExpr, varName, indent);
            return;
        }
        switch (type.Kind)
        {
            case UnrealValueKind.Enum:
                source.Append(pad).Append("if (").Append(cellExpr).Append(".Kind != EFinareNativeValueKind::Enum || ").Append(cellExpr).Append(".Flags != EFinareNativeValueFlags::None || ").Append(cellExpr).Append(".TypeId != ").Append(TypeIdLiteral(type.TypePath!)).Append(" || ").Append(cellExpr).Append(".Reserved16 != 0 || ").Append(cellExpr).AppendLine(".Auxiliary != 0) return false;");
                source.Append(pad).Append(CppType(type)).Append(' ').Append(varName).Append(" = static_cast<").Append(CppType(type)).Append(">(static_cast<int64>(").Append(cellExpr).AppendLine(".Payload0));");
                break;
            case UnrealValueKind.String:
                source.Append(pad).Append("FString ").Append(varName).AppendLine(";");
                source.Append(pad).Append("if (!DirectDecodeUtf8(").Append(cellExpr).Append(", EFinareNativeValueKind::String, ").Append(bufferExpr).Append(", ").Append(entryBytesExpr).Append(", ").Append(varName).AppendLine(")) return false;");
                break;
            case UnrealValueKind.Name:
                source.Append(pad).Append("FString ").Append(varName).AppendLine("Str;");
                source.Append(pad).Append("if (!DirectDecodeUtf8(").Append(cellExpr).Append(", EFinareNativeValueKind::Name, ").Append(bufferExpr).Append(", ").Append(entryBytesExpr).Append(", ").Append(varName).AppendLine("Str)) return false;");
                source.Append(pad).Append("FName ").Append(varName).Append(" = ").Append(varName).Append("Str.IsEmpty() ? NAME_None : FName(*").Append(varName).AppendLine("Str);");
                break;
            case UnrealValueKind.Text:
                source.Append(pad).Append("FString ").Append(varName).AppendLine("Str;");
                source.Append(pad).Append("if (!DirectDecodeUtf8(").Append(cellExpr).Append(", EFinareNativeValueKind::Text, ").Append(bufferExpr).Append(", ").Append(entryBytesExpr).Append(", ").Append(varName).AppendLine("Str)) return false;");
                source.Append(pad).Append("FText ").Append(varName).Append(" = ").Append(varName).Append("Str.IsEmpty() ? FText::GetEmpty() : FText::FromString(").Append(varName).AppendLine("Str);");
                break;
            case UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform":
                source.Append(pad).Append("FTransform ").Append(varName).AppendLine(";");
                source.Append(pad).Append("if (!DirectDecodeTransform(").Append(cellExpr).Append(", ").Append(bufferExpr).Append(", ").Append(entryBytesExpr).Append(", ").Append(varName).AppendLine(")) return false;");
                break;
        }
    }

    private static void EmitDirectEncode(
        StringBuilder source,
        UnrealTypeReference type,
        string valueExpr,
        string destCellExpr,
        string bufferExpr,
        string capExpr,
        string cursorExpr,
        bool handleOverflow,
        int indent)
    {
        string pad = new(' ', indent);
        if (IsFixedValueType(type, allowVoid: false))
        {
            if (type.Kind == UnrealValueKind.Object)
            {
                source.Append(pad).Append("if (!EncodeFixedObject(Registry, GetObjectPointer(").Append(valueExpr).Append("), ").Append(destCellExpr).AppendLine(", OutResult)) { bOutHandled = true; return false; }");
            }
            else
            {
                EmitFixedValueWrite(source, type, valueExpr, destCellExpr, indent);
            }
            return;
        }
        if (type.Kind == UnrealValueKind.Enum)
        {
            source.Append(pad).Append(destCellExpr).AppendLine(" = {};");
            source.Append(pad).Append(destCellExpr).AppendLine(".Kind = EFinareNativeValueKind::Enum;");
            source.Append(pad).Append(destCellExpr).Append(".TypeId = ").Append(TypeIdLiteral(type.TypePath!)).AppendLine(";");
            source.Append(pad).Append(destCellExpr).Append(".Payload0 = static_cast<uint64>(static_cast<int64>(").Append(valueExpr).AppendLine("));");
            return;
        }
        string overflowBranch = handleOverflow
            ? $"{{ OutOverflowReturnValue = {FromNative(type, valueExpr)}; bOutBufferTooSmall = true; bOutHandled = true; return true; }}"
            : "{ return false; }";
        switch (type.Kind)
        {
            case UnrealValueKind.String:
                source.Append(pad).Append("if (!DirectEncodeUtf8(").Append(valueExpr).Append(", EFinareNativeValueKind::String, ").Append(bufferExpr).Append(", ").Append(capExpr).Append(", ").Append(cursorExpr).Append(", ").Append(destCellExpr).Append(")) ").AppendLine(overflowBranch);
                break;
            case UnrealValueKind.Name:
                source.Append(pad).Append("if (!DirectEncodeUtf8((").Append(valueExpr).Append(").ToString(), EFinareNativeValueKind::Name, ").Append(bufferExpr).Append(", ").Append(capExpr).Append(", ").Append(cursorExpr).Append(", ").Append(destCellExpr).Append(")) ").AppendLine(overflowBranch);
                break;
            case UnrealValueKind.Text:
                source.Append(pad).Append("if (!DirectEncodeUtf8((").Append(valueExpr).Append(").ToString(), EFinareNativeValueKind::Text, ").Append(bufferExpr).Append(", ").Append(capExpr).Append(", ").Append(cursorExpr).Append(", ").Append(destCellExpr).Append(")) ").AppendLine(overflowBranch);
                break;
            case UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform":
                source.Append(pad).Append("if (!DirectEncodeTransform(").Append(valueExpr).Append(", ").Append(bufferExpr).Append(", ").Append(capExpr).Append(", ").Append(cursorExpr).Append(", ").Append(destCellExpr).Append(")) ").AppendLine(overflowBranch);
                break;
        }
    }

    private static void EmitResolveTarget(StringBuilder source, UnrealReflectedType type, int indent)
    {
        string padding = new(' ', indent);
        source.Append(padding).Append(type.NativeName).Append("* TypedTarget = ResolveTarget<")
            .Append(type.NativeName).Append(">(Target, TEXT(")
            .Append(CppStringLiteral(type.Path)).AppendLine("), OutResult);");
        source.Append(padding).AppendLine("if (TypedTarget == nullptr)");
        source.Append(padding).AppendLine("{");
        source.Append(padding).AppendLine("    return false;");
        source.Append(padding).AppendLine("}");
    }

    private static void EmitResolveFunctionTarget(
        StringBuilder source,
        UnrealReflectedType type,
        UnrealReflectedFunction function,
        int indent)
    {
        if (!type.Traits.Interface)
        {
            EmitResolveTarget(source, type, indent);
            return;
        }

        string padding = new(' ', indent);
        source.Append(padding).Append("if (Target == nullptr || !Target->GetClass()->ImplementsInterface(")
            .Append(type.NativeName).AppendLine("::StaticClass()))");
        source.Append(padding).AppendLine("{");
        source.Append(padding).AppendLine("    return Fail(");
        source.Append(padding).AppendLine("        OutResult,");
        source.Append(padding).AppendLine("        EFinareInvocationError::TargetTypeMismatch,");
        source.Append(padding).Append("        FString::Printf(TEXT(\"Object '%s' does not implement generated thunk interface '%s'.\"), *GetNameSafe(Target), TEXT(")
            .Append(CppStringLiteral(type.Path)).AppendLine(")));");
        source.Append(padding).AppendLine("}");
        if (function.Traits.NativeInterfaceCall)
        {
            string interfaceName = InterfaceCppName(type);
            source.Append(padding).Append(interfaceName).Append("* NativeInterface = static_cast<")
                .Append(interfaceName).AppendLine("*>(Target->GetNativeInterfaceAddress(" + type.NativeName + "::StaticClass()));");
            source.Append(padding).AppendLine("if (NativeInterface == nullptr)");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return Fail(");
            source.Append(padding).AppendLine("        OutResult,");
            source.Append(padding).AppendLine("        EFinareInvocationError::TargetTypeMismatch,");
            source.Append(padding).Append("        FString::Printf(TEXT(\"Object '%s' has no native interface address for '%s'.\"), *GetNameSafe(Target), TEXT(")
                .Append(CppStringLiteral(type.Path)).AppendLine(")));");
            source.Append(padding).AppendLine("}");
        }
    }

    private static string FunctionInvocation(
        UnrealReflectedType type,
        UnrealReflectedFunction function,
        string arguments)
    {
        if (function.NativeBinding is { } binding)
        {
            string parameters = string.Join(", ", function.Parameters.Select((parameter, index) =>
                binding.Parameters[index] switch
                {
                    UnrealNativeParameterPassing.ConstReference => $"{CppType(parameter.Type)} const&",
                    UnrealNativeParameterPassing.Reference => $"{CppType(parameter.Type)}&",
                    _ => CppType(parameter.Type),
                }));
            string pointer = function.Traits.Static
                ? $"{CppType(function.ReturnType)} (*)({parameters})"
                : $"{CppType(function.ReturnType)} ({type.NativeName}::*)({parameters}){(binding.Const ? " const" : "")}";
            string method = $"static_cast<{pointer}>(&{type.NativeName}::{function.Name})";
            return function.Traits.Static
                ? $"({method})({arguments})"
                : $"(TypedTarget->*{method})({arguments})";
        }
        if (function.Traits.Static)
        {
            return $"{type.NativeName}::{function.Name}({arguments})";
        }
        if (!type.Traits.Interface)
        {
            return $"TypedTarget->{function.Name}({arguments})";
        }

        string interfaceName = InterfaceCppName(type);
        if (function.Traits.NativeInterfaceCall)
        {
            return $"NativeInterface->{function.Name}({arguments})";
        }
        string forwardedArguments = string.IsNullOrEmpty(arguments)
            ? "Target"
            : $"Target, {arguments}";
        return $"{interfaceName}::Execute_{function.Name}({forwardedArguments})";
    }

    private static string InterfaceCppName(UnrealReflectedType type) =>
        type.NativeName.Length > 1 && type.NativeName[0] == 'U'
            ? $"I{type.NativeName[1..]}"
            : $"I{type.NativeName}";

    private static void EmitValueRead(
        StringBuilder source,
        UnrealTypeReference type,
        string expression,
        string variable,
        int indent,
        string memberPath)
    {
        string padding = new(' ', indent);
        if (type.Kind == UnrealValueKind.Callback)
        {
            source.Append(padding).Append("FScriptDelegate ").Append(variable).AppendLine("Delegate;");
            source.Append(padding).Append("if (!Finare_ResolveCallback(Registry, ").Append(expression)
                .Append(", ").Append(TypeIdLiteral(type.TypePath!)).Append(", ").Append(variable).AppendLine("Delegate, OutResult)) return false;");
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable).AppendLine(";");
            source.Append(padding).Append(variable).Append(".BindUFunction(").Append(variable).Append("Delegate.GetUObject(), ")
                .Append(variable).AppendLine("Delegate.GetFunctionName());");
            return;
        }
        if (IsContainer(type))
        {
            EmitContainerRead(source, type, expression, variable, indent, memberPath);
            return;
        }
        if (type.Kind == UnrealValueKind.Struct && !IsCoreStruct(type.TypePath))
        {
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable)
                .Append(" = ").Append(CppDefault(type)).AppendLine(";");
            source.Append(padding).Append("if (!DecodeStruct_")
                .Append(StructCodecSuffix(type.TypePath!)).Append('(')
                .Append(expression).Append(", Registry, ").Append(variable)
                .AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        if (type.Kind is UnrealValueKind.SoftObject or UnrealValueKind.SoftClass)
        {
            source.Append(padding).Append("FString ").Append(variable).AppendLine("Path;");
            source.Append(padding).Append("if (!").Append(expression).Append(".TryGetString(")
                .Append(variable).AppendLine("Path))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return Fail(");
            source.Append(padding).AppendLine("        OutResult,");
            source.Append(padding).AppendLine("        EFinareInvocationError::ValueTypeMismatch,");
            source.Append(padding).Append("        TEXT(")
                .Append(CppStringLiteral($"Generated native member '{memberPath}' received an incompatible soft path."))
                .AppendLine("));");
            source.Append(padding).AppendLine("}");
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable)
                .Append("{FSoftObjectPath(").Append(variable).AppendLine("Path)};");
            return;
        }
        if (type.Kind == UnrealValueKind.Enum)
        {
            source.Append(padding).Append("int64 ").Append(variable).AppendLine("Raw = 0;");
            source.Append(padding).Append("if (!").Append(expression)
                .Append(".TryGetEnumById(").Append(variable).Append("Raw, ")
                .Append(TypeIdLiteral(type.TypePath!)).AppendLine("))");
        }
        else if (type.Kind == UnrealValueKind.Interface)
        {
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable).AppendLine(" = {};" );
            source.Append(padding).Append("if (!DecodeInterface<").Append(CppInterfaceType(type))
                .Append(">(Registry, ").Append(expression).Append(", ")
                .Append(CppInterfaceClass(type)).Append("::StaticClass(), ")
                .Append(variable).AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        else if (IsObject(type))
        {
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable)
                .AppendLine(" = nullptr;");
            source.Append(padding).Append("if (!DecodeObject(Registry, ").Append(expression)
                .Append(", ").Append(type.Kind == UnrealValueKind.Class ? "true" : "false")
                .Append(", ").Append(variable).AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        else
        {
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable)
                .Append(" = ").Append(CppDefault(type)).AppendLine(";");
            source.Append(padding).Append("if (!").Append(expression).Append('.')
                .Append(TryGetMethod(type)).Append('(').Append(variable).AppendLine("))");
        }
        source.Append(padding).AppendLine("{");
        source.Append(padding).AppendLine("    return Fail(");
        source.Append(padding).AppendLine("        OutResult,");
        source.Append(padding).AppendLine("        EFinareInvocationError::ValueTypeMismatch,");
        source.Append(padding).Append("        TEXT(")
            .Append(CppStringLiteral($"Generated native member '{memberPath}' received an incompatible value."))
            .AppendLine("));");
        source.Append(padding).AppendLine("}");
        if (type.Kind == UnrealValueKind.Enum)
        {
            string castType = CppType(type);
            if (castType.StartsWith("TEnumAsByte<", StringComparison.Ordinal) && castType.EndsWith('>'))
            {
                castType = castType[12..^1].Trim();
                source.Append(padding).Append("if (").Append(variable).Append("Raw < 0 || ")
                    .Append(variable).AppendLine("Raw > 255)");
                source.Append(padding).AppendLine("{");
                EmitFailure(source, "ValueTypeMismatch", "TEnumAsByte value is outside its byte range.", indent + 4);
                source.Append(padding).AppendLine("}");
            }
            source.Append(padding).Append(CppType(type)).Append(' ').Append(variable)
                .Append(" = static_cast<").Append(castType).Append(">(")
                .Append(variable).AppendLine("Raw);");
        }
    }

    private static void EmitContainerRead(
        StringBuilder source,
        UnrealTypeReference type,
        string expression,
        string variable,
        int indent,
        string memberPath)
    {
        string padding = new(' ', indent);
        string values = variable + "Values";
        source.Append(padding).Append("TConstArrayView<FFinareValue> ")
            .Append(values).AppendLine(";");
        source.Append(padding).Append("if (!").Append(expression).Append('.')
            .Append(type.Kind switch
            {
                UnrealValueKind.Array => "TryGetArray",
                UnrealValueKind.Set => "TryGetSet",
                UnrealValueKind.Map => "TryGetMap",
                _ => throw new ArgumentOutOfRangeException(nameof(type)),
            })
            .Append('(').Append(TypeIdLiteral(WireNativeName(type))).Append(", ")
            .Append(values).AppendLine("))");
        source.Append(padding).AppendLine("{");
        source.Append(padding).AppendLine("    return Fail(");
        source.Append(padding).AppendLine("        OutResult,");
        source.Append(padding).AppendLine("        EFinareInvocationError::ValueTypeMismatch,");
        source.Append(padding).Append("        TEXT(")
            .Append(CppStringLiteral($"Generated native member '{memberPath}' received an incompatible container value."))
            .AppendLine("));");
        source.Append(padding).AppendLine("}");
        source.Append(padding).Append(CppType(type)).Append(' ').Append(variable).AppendLine(";");
        if (type.Kind == UnrealValueKind.Array)
        {
            source.Append(padding).Append(variable).Append(".Reserve(").Append(values).AppendLine(".Num());");
            source.Append(padding).Append("for (const FFinareValue& ")
                .Append(variable).Append("Cell : ").Append(values).AppendLine(")");
            source.Append(padding).AppendLine("{");
            EmitValueRead(
                source,
                type.ElementType!,
                variable + "Cell",
                variable + "Element",
                indent + 4,
                memberPath);
            source.Append(padding).Append("    ").Append(variable).Append(".Add(MoveTemp(")
                .Append(variable).AppendLine("Element));");
            source.Append(padding).AppendLine("}");
            return;
        }
        if (type.Kind == UnrealValueKind.Set)
        {
            source.Append(padding).Append(variable).Append(".Reserve(").Append(values).AppendLine(".Num());");
            source.Append(padding).Append("for (const FFinareValue& ")
                .Append(variable).Append("Cell : ").Append(values).AppendLine(")");
            source.Append(padding).AppendLine("{");
            EmitValueRead(
                source,
                type.ElementType!,
                variable + "Cell",
                variable + "Element",
                indent + 4,
                memberPath);
            source.Append(padding).Append("    ").Append(variable).Append(".Add(MoveTemp(")
                .Append(variable).AppendLine("Element));");
            source.Append(padding).AppendLine("}");
            return;
        }

        source.Append(padding).Append(variable).Append(".Reserve(").Append(values)
            .AppendLine(".Num() / 2);");
        source.Append(padding).Append("for (int32 ").Append(variable).Append("Index = 0; ")
            .Append(variable).Append("Index < ").Append(values).Append(".Num(); ")
            .Append(variable).AppendLine("Index += 2)");
        source.Append(padding).AppendLine("{");
        EmitValueRead(
            source,
            type.KeyType!,
            $"{values}[{variable}Index]",
            variable + "Key",
            indent + 4,
            memberPath);
        EmitValueRead(
            source,
            type.ValueType!,
            $"{values}[{variable}Index + 1]",
            variable + "MappedValue",
            indent + 4,
            memberPath);
        source.Append(padding).Append("    ").Append(variable).Append(".Add(MoveTemp(")
            .Append(variable).Append("Key), MoveTemp(").Append(variable).AppendLine("MappedValue));");
        source.Append(padding).AppendLine("}");
    }

    private static void EmitValueWrite(
        StringBuilder source,
        UnrealTypeReference type,
        string expression,
        string output,
        int indent)
    {
        string padding = new(' ', indent);
        if (IsContainer(type))
        {
            EmitContainerWrite(source, type, expression, output, indent);
            return;
        }
        if (type.Kind == UnrealValueKind.Struct && !IsCoreStruct(type.TypePath))
        {
            source.Append(padding).Append("if (!EncodeStruct_")
                .Append(StructCodecSuffix(type.TypePath!)).Append('(')
                .Append(expression).Append(", Registry, ").Append(output)
                .AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        if (type.Kind == UnrealValueKind.Interface)
        {
            source.Append(padding).Append("if (!EncodeInterface<").Append(CppInterfaceType(type))
                .Append(">(Registry, ").Append(expression).Append(", ")
                .Append(output).AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        if (IsObject(type))
        {
            source.Append(padding).Append("if (!EncodeObject(Registry, GetObjectPointer(")
                .Append(expression).Append(')')
                .Append(", ").Append(type.Kind == UnrealValueKind.Class ? "true" : "false")
                .Append(", ").Append(output).AppendLine(", OutResult))");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    return false;");
            source.Append(padding).AppendLine("}");
            return;
        }
        if (type.Kind is UnrealValueKind.SoftObject or UnrealValueKind.SoftClass)
        {
            source.Append(padding).Append(output).Append(" = FFinareValue::FromString(")
                .Append(expression).AppendLine(".ToSoftObjectPath().ToString());");
            return;
        }
        source.Append(padding).Append(output).Append(" = ")
            .Append(FromNative(type, expression)).AppendLine(";");
    }

    private static void EmitContainerWrite(
        StringBuilder source,
        UnrealTypeReference type,
        string expression,
        string output,
        int indent)
    {
        string padding = new(' ', indent);
        string cells = output + "Cells";
        source.Append(padding).Append("TArray<FFinareValue> ").Append(cells).AppendLine(";");
        source.Append(padding).Append(cells).Append(".Reserve(").Append(expression).Append(".Num()")
            .AppendLine(type.Kind == UnrealValueKind.Map ? " * 2);" : ");");
        if (type.Kind is UnrealValueKind.Array or UnrealValueKind.Set)
        {
            source.Append(padding).Append("for (const auto& ").Append(output).Append("Element : ")
                .Append(expression).AppendLine(")");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    FFinareValue EncodedElement;");
            EmitValueWrite(
                source,
                type.ElementType!,
                output + "Element",
                "EncodedElement",
                indent + 4);
            source.Append(padding).Append("    ").Append(cells)
                .AppendLine(".Add(MoveTemp(EncodedElement));");
            source.Append(padding).AppendLine("}");
        }
        else
        {
            source.Append(padding).Append("for (const auto& ").Append(output).Append("Entry : ")
                .Append(expression).AppendLine(")");
            source.Append(padding).AppendLine("{");
            source.Append(padding).AppendLine("    FFinareValue EncodedKey;");
            EmitValueWrite(source, type.KeyType!, output + "Entry.Key", "EncodedKey", indent + 4);
            source.Append(padding).AppendLine("    FFinareValue EncodedMappedValue;");
            EmitValueWrite(
                source,
                type.ValueType!,
                output + "Entry.Value",
                "EncodedMappedValue",
                indent + 4);
            source.Append(padding).Append("    ").Append(cells).AppendLine(".Add(MoveTemp(EncodedKey));");
            source.Append(padding).Append("    ").Append(cells)
                .AppendLine(".Add(MoveTemp(EncodedMappedValue));");
            source.Append(padding).AppendLine("}");
        }
        source.Append(padding).Append(output).Append(" = FFinareValue::From")
            .Append(type.Kind).Append("(MoveTemp(").Append(cells).Append("), ")
            .Append(TypeIdLiteral(WireNativeName(type))).AppendLine(");");
    }

    private static void EmitFailure(
        StringBuilder source,
        string error,
        string message,
        int indent)
    {
        string padding = new(' ', indent);
        source.Append(padding).AppendLine("return Fail(");
        source.Append(padding).AppendLine("    OutResult,");
        source.Append(padding).Append("    EFinareInvocationError::")
            .Append(error).AppendLine(",");
        source.Append(padding).Append("    TEXT(").Append(CppStringLiteral(message)).AppendLine("));");
    }

    private static void EnsureUniqueMemberIds(
        IEnumerable<(UnrealReflectedType Type, UnrealReflectedProperty Property)> properties,
        IEnumerable<(UnrealReflectedType Type, UnrealReflectedFunction Function)> functions)
    {
        var ids = new Dictionary<ulong, string>();
        foreach (string path in properties.Select(static item => item.Property.Path)
                     .Concat(functions.Select(static item => item.Function.Path)))
        {
            ulong id = UnrealMemberId.FromPath(path);
            if (ids.TryGetValue(id, out string? previous))
            {
                throw new InvalidOperationException(
                    $"Native member ID collision between '{previous}' and '{path}'.");
            }
            ids.Add(id, path);
        }
    }

    private static HashSet<string> GetInterfaceBearingStructPaths(
        IReadOnlyList<UnrealReflectedType> structTypes)
    {
        var interfaceBearing = new HashSet<string>(StringComparer.Ordinal);
        bool changed;
        do
        {
            changed = false;
            foreach (UnrealReflectedType type in structTypes)
            {
                if (interfaceBearing.Contains(type.Path) ||
                    !type.Properties.Any(field =>
                        ContainsInterfaceValue(field.Type) ||
                        field.Type.Kind == UnrealValueKind.Struct &&
                        field.Type.TypePath is not null &&
                        interfaceBearing.Contains(field.Type.TypePath)))
                {
                    continue;
                }

                interfaceBearing.Add(type.Path);
                changed = true;
            }
        }
        while (changed);

        return interfaceBearing;
    }

    private static HashSet<string> GetSupportedStructPaths(
        IReadOnlyList<UnrealReflectedType> structTypes,
        IReadOnlySet<string> interfaceBearingStructPaths)
    {
        var supported = new HashSet<string>(StringComparer.Ordinal);
        bool changed;
        do
        {
            changed = false;
            foreach (UnrealReflectedType type in structTypes)
            {
                if (supported.Contains(type.Path) || interfaceBearingStructPaths.Contains(type.Path) ||
                    type.Properties.Count == 0 ||
                    type.Properties.Any(field =>
                        field.Access.NativeAccess != UnrealNativeAccess.Public ||
                        !IsNativeValueType(field.Type, allowVoid: false, supported)))
                {
                    continue;
                }
                supported.Add(type.Path);
                changed = true;
            }
        }
        while (changed);
        return supported;
    }

    public static bool IsNativeValueType(
        UnrealTypeReference type,
        bool allowVoid,
        IReadOnlySet<string> supportedStructPaths) =>
        type.Kind == UnrealValueKind.Callback && ContainsInterfaceValue(type) ? false : type.Kind is
            UnrealValueKind.Boolean or
            UnrealValueKind.Int8 or UnrealValueKind.UInt8 or
            UnrealValueKind.Int16 or UnrealValueKind.UInt16 or
            UnrealValueKind.Int32 or UnrealValueKind.UInt32 or
            UnrealValueKind.Int64 or UnrealValueKind.UInt64 or
            UnrealValueKind.Float32 or UnrealValueKind.Float64 or
            UnrealValueKind.String or UnrealValueKind.Name or UnrealValueKind.Text or
            UnrealValueKind.Enum or UnrealValueKind.Object or UnrealValueKind.Interface or UnrealValueKind.Class or
            UnrealValueKind.SoftObject or UnrealValueKind.SoftClass or UnrealValueKind.ByteBuffer ||
        type.Kind == UnrealValueKind.Callback && type.CallbackSignature is { } signature &&
            IsNativeValueType(signature.ReturnType, true, supportedStructPaths) &&
            signature.Parameters.All(p => IsNativeValueType(p.Type, false, supportedStructPaths)) ||
        type.Kind == UnrealValueKind.Struct &&
            (IsCoreStruct(type.TypePath) ||
             type.TypePath is not null && supportedStructPaths.Contains(type.TypePath)) ||
        type.Kind is UnrealValueKind.Array or UnrealValueKind.Set &&
            type.ElementType is not null &&
            IsNativeValueType(type.ElementType, allowVoid: false, supportedStructPaths) ||
        type.Kind == UnrealValueKind.Map &&
            type.KeyType is not null && type.ValueType is not null &&
            IsNativeValueType(type.KeyType, allowVoid: false, supportedStructPaths) &&
            IsNativeValueType(type.ValueType, allowVoid: false, supportedStructPaths) ||
        allowVoid && type.Kind == UnrealValueKind.Void;

    private static bool IsCoreStruct(string? typePath) =>
        typePath is
            "/Script/CoreUObject.Vector" or
            "/Script/CoreUObject.Rotator" or
            "/Script/CoreUObject.Transform";

    private static bool IsObject(UnrealTypeReference type) =>
        type.Kind is UnrealValueKind.Object or UnrealValueKind.Class;

    private static bool ContainsInterfaceValue(UnrealTypeReference type) =>
        type.Kind == UnrealValueKind.Interface ||
        type.ElementType is not null && ContainsInterfaceValue(type.ElementType) ||
        type.KeyType is not null && ContainsInterfaceValue(type.KeyType) ||
        type.ValueType is not null && ContainsInterfaceValue(type.ValueType) ||
        type.CallbackSignature is { } signature &&
            (ContainsInterfaceValue(signature.ReturnType) ||
             signature.Parameters.Any(parameter => ContainsInterfaceValue(parameter.Type)));

    private static bool ContainsTypedClassValue(UnrealTypeReference type) =>
        type.Kind == UnrealValueKind.Class &&
            type.NativeName.StartsWith("TSubclassOf<", StringComparison.Ordinal) &&
            type.NativeName.EndsWith('>') ||
        type.ElementType is not null && ContainsTypedClassValue(type.ElementType) ||
        type.KeyType is not null && ContainsTypedClassValue(type.KeyType) ||
        type.ValueType is not null && ContainsTypedClassValue(type.ValueType) ||
        type.CallbackSignature is { } signature &&
            (ContainsTypedClassValue(signature.ReturnType) ||
             signature.Parameters.Any(parameter => ContainsTypedClassValue(parameter.Type)));

    private static bool IsContainer(UnrealTypeReference type) =>
        type.Kind is UnrealValueKind.Array or UnrealValueKind.Set or UnrealValueKind.Map;

    private static string NativeValueKind(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.Void => "Void",
        UnrealValueKind.Boolean => "Boolean",
        UnrealValueKind.Int8 => "Int8",
        UnrealValueKind.UInt8 => "UInt8",
        UnrealValueKind.Int16 => "Int16",
        UnrealValueKind.UInt16 => "UInt16",
        UnrealValueKind.Int32 => "Int32",
        UnrealValueKind.UInt32 => "UInt32",
        UnrealValueKind.Int64 => "Int64",
        UnrealValueKind.UInt64 => "UInt64",
        UnrealValueKind.Float32 => "Float32",
        UnrealValueKind.Float64 => "Float64",
        UnrealValueKind.String => "String",
        UnrealValueKind.Name => "Name",
        UnrealValueKind.Text => "Text",
        UnrealValueKind.Enum => "Enum",
        UnrealValueKind.Object => "Object",
        UnrealValueKind.Interface => "Object",
        UnrealValueKind.Class => "Class",
        UnrealValueKind.SoftObject or UnrealValueKind.SoftClass => "String",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Vector" => "Vector",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Rotator" => "Rotator",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform" => "Transform",
        UnrealValueKind.Struct => "Struct",
        UnrealValueKind.Array => "Array",
        UnrealValueKind.Set => "Set",
        UnrealValueKind.Map => "Map",
        UnrealValueKind.ByteBuffer => "ByteBuffer",
        UnrealValueKind.Callback => "Callback",
        _ => throw new ArgumentOutOfRangeException(nameof(type)),
    };

    private static string HeaderFor(UnrealReflectedType type)
    {
        if (!string.IsNullOrWhiteSpace(type.HeaderPath))
        {
            return type.HeaderPath!;
        }

        string name = type.NativeName;
        if (name.Length > 1 && name[0] is 'U' or 'A' or 'F')
        {
            name = name[1..];
        }
        return $"{name}.h";
    }

    private static bool IsPrivateHeader(string? path) =>
        path?.StartsWith("Private/", StringComparison.OrdinalIgnoreCase) == true ||
        path?.StartsWith("Internal/", StringComparison.OrdinalIgnoreCase) == true;

    private static IEnumerable<UnrealTypeReference> EnumerateTypeReferences(
        UnrealTypeReference type)
    {
        yield return type;
        if (type.ElementType is not null)
        {
            foreach (UnrealTypeReference nested in EnumerateTypeReferences(type.ElementType))
            {
                yield return nested;
            }
        }
        if (type.KeyType is not null)
        {
            foreach (UnrealTypeReference nested in EnumerateTypeReferences(type.KeyType))
            {
                yield return nested;
            }
        }
        if (type.ValueType is not null)
        {
            foreach (UnrealTypeReference nested in EnumerateTypeReferences(type.ValueType))
            {
                yield return nested;
            }
        }
        if (type.CallbackSignature is { } signature)
        {
            foreach (var nested in EnumerateTypeReferences(signature.ReturnType)) yield return nested;
            foreach (var parameter in signature.Parameters)
                foreach (var nested in EnumerateTypeReferences(parameter.Type)) yield return nested;
        }
    }

    private static bool IsHeaderPath(string value) =>
        !string.IsNullOrWhiteSpace(value) &&
        value.EndsWith(".h", StringComparison.OrdinalIgnoreCase) &&
        !Path.IsPathRooted(value) &&
        !value.Replace('\\', '/').Split('/').Any(static item => item is "" or "." or "..");

    private static bool IsCppNamespace(string value) =>
        !string.IsNullOrWhiteSpace(value) &&
        value.Split("::", StringSplitOptions.None).All(static component =>
            component.Length > 0 &&
            (char.IsAsciiLetter(component[0]) || component[0] == '_') &&
            component.Skip(1).All(static character =>
                char.IsAsciiLetterOrDigit(character) || character == '_'));

    private static string FromNative(UnrealTypeReference type, string expression) => type.Kind switch
    {
        UnrealValueKind.ByteBuffer => $"FFinareValue::FromByteBuffer({expression})",
        UnrealValueKind.Boolean => $"FFinareValue::FromBoolean({expression})",
        UnrealValueKind.Int8 => $"FFinareValue::FromInt8({expression})",
        UnrealValueKind.UInt8 => $"FFinareValue::FromUInt8({expression})",
        UnrealValueKind.Int16 => $"FFinareValue::FromInt16({expression})",
        UnrealValueKind.UInt16 => $"FFinareValue::FromUInt16({expression})",
        UnrealValueKind.Int32 => $"FFinareValue::FromInt32({expression})",
        UnrealValueKind.UInt32 => $"FFinareValue::FromUInt32({expression})",
        UnrealValueKind.Int64 => $"FFinareValue::FromInt64({expression})",
        UnrealValueKind.UInt64 => $"FFinareValue::FromUInt64({expression})",
        UnrealValueKind.Float32 => $"FFinareValue::FromFloat32({expression})",
        UnrealValueKind.Float64 => $"FFinareValue::FromFloat64({expression})",
        UnrealValueKind.String => $"FFinareValue::FromString({expression})",
        UnrealValueKind.Name => $"FFinareValue::FromName({expression})",
        UnrealValueKind.Text => $"FFinareValue::FromText({expression})",
        UnrealValueKind.SoftObject or UnrealValueKind.SoftClass =>
            $"FFinareValue::FromString({expression}.ToSoftObjectPath().ToString())",
        UnrealValueKind.Enum =>
            $"FFinareValue::FromEnumTypeId(static_cast<int64>({expression}), {TypeIdLiteral(type.TypePath!)})",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Vector" =>
            $"FFinareValue::FromVector({expression})",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Rotator" =>
            $"FFinareValue::FromRotator({expression})",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform" =>
            $"FFinareValue::FromTransform({expression})",
        _ => throw new ArgumentOutOfRangeException(nameof(type)),
    };

    private static string CppType(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.ByteBuffer => "FFinareByteBuffer",
        UnrealValueKind.Void => "void",
        UnrealValueKind.Boolean => "bool",
        UnrealValueKind.Int8 => "int8",
        UnrealValueKind.UInt8 => "uint8",
        UnrealValueKind.Int16 => "int16",
        UnrealValueKind.UInt16 => "uint16",
        UnrealValueKind.Int32 => "int32",
        UnrealValueKind.UInt32 => "uint32",
        UnrealValueKind.Int64 => "int64",
        UnrealValueKind.UInt64 => "uint64",
        UnrealValueKind.Float32 => "float",
        UnrealValueKind.Float64 => "double",
        UnrealValueKind.String => "FString",
        UnrealValueKind.Name => "FName",
        UnrealValueKind.Text => "FText",
        UnrealValueKind.Enum or UnrealValueKind.Struct or UnrealValueKind.Callback => type.NativeName,
        UnrealValueKind.Interface => type.NativeName,
        UnrealValueKind.Object or UnrealValueKind.Class => CppObjectType(type.NativeName),
        UnrealValueKind.SoftObject or UnrealValueKind.SoftClass => type.NativeName,
        UnrealValueKind.Array or UnrealValueKind.Set or UnrealValueKind.Map => type.NativeName,
        _ => throw new ArgumentOutOfRangeException(nameof(type)),
    };

    private static string CppDefault(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.ByteBuffer => "{}",
        UnrealValueKind.Boolean => "false",
        UnrealValueKind.Int8 or UnrealValueKind.UInt8 or
        UnrealValueKind.Int16 or UnrealValueKind.UInt16 or
        UnrealValueKind.Int32 or UnrealValueKind.UInt32 or
        UnrealValueKind.Int64 or UnrealValueKind.UInt64 => "0",
        UnrealValueKind.Float32 => "0.0f",
        UnrealValueKind.Float64 => "0.0",
        UnrealValueKind.String or UnrealValueKind.Name or UnrealValueKind.Text or
        UnrealValueKind.Enum or UnrealValueKind.Struct or UnrealValueKind.Array or UnrealValueKind.Set or UnrealValueKind.Map => "{}",
        UnrealValueKind.SoftObject or UnrealValueKind.SoftClass or UnrealValueKind.Callback => "{}",
        UnrealValueKind.Interface => "{}",
        UnrealValueKind.Object or UnrealValueKind.Class => "nullptr",
        _ => throw new ArgumentOutOfRangeException(nameof(type)),
    };

    private static string CppObjectType(string nativeName)
    {
        if (nativeName.StartsWith("TSubclassOf<", StringComparison.Ordinal) &&
            nativeName.EndsWith('>'))
        {
            return nativeName;
        }
        const string objectPtrPrefix = "TObjectPtr<";
        if (nativeName.StartsWith(objectPtrPrefix, StringComparison.Ordinal) &&
            nativeName.EndsWith('>'))
        {
            return nativeName[objectPtrPrefix.Length..^1] + "*";
        }
        return nativeName.EndsWith('*') ? nativeName : nativeName + "*";
    }

    private static string WireNativeName(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.Object or UnrealValueKind.Interface => "UObject*",
        UnrealValueKind.Class => "UClass*",
        UnrealValueKind.SoftObject => "FSoftObjectPath",
        UnrealValueKind.SoftClass => "FSoftClassPath",
        UnrealValueKind.Array => $"TArray<{WireNativeName(type.ElementType!)}>",
        UnrealValueKind.Set => $"TSet<{WireNativeName(type.ElementType!)}>",
        UnrealValueKind.Map => $"TMap<{WireNativeName(type.KeyType!)},{WireNativeName(type.ValueType!)}>",
        _ => type.NativeName,
    };

    private static string CppInterfaceType(UnrealTypeReference type)
    {
        const string prefix = "TScriptInterface<";
        if (!type.NativeName.StartsWith(prefix, StringComparison.Ordinal) || !type.NativeName.EndsWith('>'))
        {
            throw new InvalidOperationException($"Interface type '{type.NativeName}' is not a TScriptInterface spelling.");
        }
        return type.NativeName[prefix.Length..^1].Trim();
    }

    private static string CppInterfaceClass(UnrealTypeReference type)
    {
        string interfaceType = CppInterfaceType(type);
        return interfaceType.StartsWith('I') && interfaceType.Length > 1
            ? "U" + interfaceType[1..]
            : "U" + interfaceType;
    }

    private static string TryGetMethod(UnrealTypeReference type) => type.Kind switch
    {
        UnrealValueKind.ByteBuffer => "TryGetByteBuffer",
        UnrealValueKind.Boolean => "TryGetBoolean",
        UnrealValueKind.Int8 => "TryGetInt8",
        UnrealValueKind.UInt8 => "TryGetUInt8",
        UnrealValueKind.Int16 => "TryGetInt16",
        UnrealValueKind.UInt16 => "TryGetUInt16",
        UnrealValueKind.Int32 => "TryGetInt32",
        UnrealValueKind.UInt32 => "TryGetUInt32",
        UnrealValueKind.Int64 => "TryGetInt64",
        UnrealValueKind.UInt64 => "TryGetUInt64",
        UnrealValueKind.Float32 => "TryGetFloat32",
        UnrealValueKind.Float64 => "TryGetFloat64",
        UnrealValueKind.String => "TryGetString",
        UnrealValueKind.Name => "TryGetName",
        UnrealValueKind.Text => "TryGetText",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Vector" => "TryGetVector",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Rotator" => "TryGetRotator",
        UnrealValueKind.Struct when type.TypePath == "/Script/CoreUObject.Transform" => "TryGetTransform",
        _ => throw new ArgumentOutOfRangeException(nameof(type)),
    };

    private static string MemberIdLiteral(string memberPath) =>
        $"0x{UnrealMemberId.FromPath(memberPath):X16}ull";

    private static string TypeIdLiteral(string typePath) =>
        $"0x{UnrealTypeId.FromPath(typePath):X16}ull";

    private static string StructCodecSuffix(string typePath) =>
        $"{UnrealTypeId.FromPath(typePath):X16}";

    private static string CppStringLiteral(string value) =>
        $"\"{value.Replace("\\", "\\\\", StringComparison.Ordinal).Replace("\"", "\\\"", StringComparison.Ordinal)}\"";
}
