using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Finare.Unreal;

internal static partial class UnrealNativeValueCodecV3
{
    private const int MaxCodecRecursionDepth = 16;

    // Collectible-ALC-safe metadata caches for non-generic Type-keyed entry points.
    private static readonly ConditionalWeakTable<Type, CachedEnumMetadata> EnumMetadataTable = new();
    private static readonly ConditionalWeakTable<Type, CachedStructMetadata> StructMetadataTable = new();
    private static readonly ConditionalWeakTable<Type, CachedContainerMetadata> ContainerMetadataTable = new();
    private static readonly ConditionalWeakTable<Type, CachedResultDescriptor> ResultDescriptorTable = new();

    private sealed class CachedEnumMetadata(UnrealEnumShape? shape, ulong typeId)
    {
        public UnrealEnumShape? Shape { get; } = shape;
        public ulong TypeId { get; } = typeId;
    }

    private sealed class CachedStructMetadata(UnrealStructShape? shape, ulong typeId)
    {
        public UnrealStructShape? Shape { get; } = shape;
        public ulong TypeId { get; } = typeId;
    }

    private sealed class CachedContainerMetadata(
        bool isContainer,
        UnrealNativeValueKindV3 kind,
        Type? elementType,
        Type? keyType,
        Type? valueType,
        string nativeName,
        ulong typeId)
    {
        public bool IsContainer { get; } = isContainer;
        public UnrealNativeValueKindV3 Kind { get; } = kind;
        public Type? ElementType { get; } = elementType;
        public Type? KeyType { get; } = keyType;
        public Type? ValueType { get; } = valueType;
        public string NativeName { get; } = nativeName;
        public ulong TypeId { get; } = typeId;
    }

    private sealed class CachedResultDescriptor(
        bool supported,
        UnrealNativeValueV3 descriptor,
        UnrealNativeCapabilitiesV3 capability)
    {
        public bool Supported { get; } = supported;
        public UnrealNativeValueV3 Descriptor { get; } = descriptor;
        public UnrealNativeCapabilitiesV3 Capability { get; } = capability;
    }

    private static CachedEnumMetadata GetCachedEnumMetadata(Type type) =>
        EnumMetadataTable.GetValue(type, static t =>
        {
            if (TryBuildEnumShapeUncached(t, out UnrealEnumShape shape))
            {
                return new CachedEnumMetadata(shape, UnrealTypeIdV3.FromPath(shape.Attribute.Path));
            }
            return new CachedEnumMetadata(null, 0);
        });

    private static CachedStructMetadata GetCachedStructMetadata(Type type) =>
        StructMetadataTable.GetValue(type, static t =>
        {
            if (TryBuildStructShapeUncached(t, out UnrealStructShape shape))
            {
                return new CachedStructMetadata(shape, UnrealTypeIdV3.FromPath(shape.Attribute.Path));
            }
            return new CachedStructMetadata(null, 0);
        });

    private static CachedContainerMetadata GetCachedContainerMetadata(Type type) =>
        ContainerMetadataTable.GetValue(type, static t =>
        {
            if (TryBuildContainerShapeUncached(
                    t,
                    out UnrealNativeValueKindV3 kind,
                    out Type? elementType,
                    out Type? keyType,
                    out Type? valueType,
                    out string nativeName))
            {
                return new CachedContainerMetadata(
                    true,
                    kind,
                    elementType,
                    keyType,
                    valueType,
                    nativeName,
                    UnrealTypeIdV3.FromPath(nativeName));
            }
            return new CachedContainerMetadata(false, default, null, null, null, string.Empty, 0);
        });

    private static CachedResultDescriptor GetCachedResultDescriptor(Type type) =>
        ResultDescriptorTable.GetValue(type, static t =>
        {
            bool supported = TryCreateResultDescriptorUncached(
                t,
                out UnrealNativeValueV3 descriptor,
                out UnrealNativeCapabilitiesV3 capability);
            return new CachedResultDescriptor(supported, descriptor, capability);
        });

    // O(1) per-T generic caches. Never referenced by any non-generic static collection,
    // so collectible AssemblyLoadContexts unload cleanly with their generic instantiations.
    private static class ResultDescriptorCache<T>
    {
        public static readonly bool Supported;
        public static readonly UnrealNativeValueV3 Descriptor;
        public static readonly UnrealNativeCapabilitiesV3 Capability;

        static ResultDescriptorCache()
        {
            Supported = TryCreateResultDescriptorUncached(
                typeof(T),
                out Descriptor,
                out Capability);
        }
    }

    private static class EnumCodecCache<T>
    {
        public static readonly bool IsEnum;
        public static readonly ulong TypeId;
        public static readonly Func<long, T>? Create;

        static EnumCodecCache()
        {
            if (!TryBuildEnumShapeUncached(typeof(T), out UnrealEnumShape shape))
            {
                return;
            }
            ulong typeId = UnrealTypeIdV3.FromPath(shape.Attribute.Path);
            if (typeId == 0)
            {
                return;
            }
            ParameterExpression valueParam = Expression.Parameter(typeof(long), "value");
            Create = Expression.Lambda<Func<long, T>>(
                Expression.New(shape.Constructor, valueParam),
                valueParam).Compile();
            TypeId = typeId;
            IsEnum = true;
        }
    }

    private abstract class TypedStructCodec<TStruct>
    {
        public abstract bool TryEncode(
            in TStruct value,
            Span<byte> arena,
            ref int byteCount,
            out UnrealNativeValueV3 encoded,
            out UnrealNativeCapabilitiesV3 requiredCapability);

        public abstract bool TryDecode(
            in UnrealNativeValueV3 value,
            ReadOnlySpan<byte> arena,
            int byteCount,
            int depth,
            out TStruct decoded);
    }

    private static class StructCodecCache<TStruct>
    {
        public static readonly TypedStructCodec<TStruct>? Instance = Create();

        private static TypedStructCodec<TStruct>? Create()
        {
            if (!TryBuildStructShapeUncached(typeof(TStruct), out UnrealStructShape shape))
            {
                return null;
            }
            ulong typeId = UnrealTypeIdV3.FromPath(shape.Attribute.Path);
            if (typeId == 0)
            {
                return null;
            }
            int count = shape.Fields.Length;
            if (count is >= 1 and <= 8)
            {
                Type[] typeArgs = new Type[count + 1];
                typeArgs[0] = typeof(TStruct);
                for (int i = 0; i < count; i++)
                {
                    typeArgs[i + 1] = shape.Fields[i].PropertyType;
                }
                Type openCodec = count switch
                {
                    1 => typeof(StructCodec1<,>),
                    2 => typeof(StructCodec2<,,>),
                    3 => typeof(StructCodec3<,,,>),
                    4 => typeof(StructCodec4<,,,,>),
                    5 => typeof(StructCodec5<,,,,,>),
                    6 => typeof(StructCodec6<,,,,,,>),
                    7 => typeof(StructCodec7<,,,,,,,>),
                    8 => typeof(StructCodec8<,,,,,,,,>),
                    _ => throw new InvalidOperationException(),
                };
                return (TypedStructCodec<TStruct>)Activator.CreateInstance(
                    openCodec.MakeGenericType(typeArgs),
                    shape,
                    typeId)!;
            }
            return new GeneralStructCodec<TStruct>(shape, typeId);
        }
    }

    private static Func<TStruct, TField> CompileGetter<TStruct, TField>(PropertyInfo property)
    {
        ParameterExpression param = Expression.Parameter(typeof(TStruct), "s");
        return Expression.Lambda<Func<TStruct, TField>>(
            Expression.Property(param, property),
            param).Compile();
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static bool TryEncodeNestedField<TField>(
        TField value,
        Span<byte> arena,
        ref int byteCount,
        out UnrealNativeValueV3 cell,
        out UnrealNativeCapabilitiesV3 capability)
    {
        if (!typeof(TField).IsValueType && value is null)
        {
            cell = default;
            capability = UnrealNativeCapabilitiesV3.None;
            return false;
        }
        return TryEncode(value, arena, ref byteCount, out cell, out capability);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static bool ValidateStructHeader(
        in UnrealNativeValueV3 value,
        ulong expectedTypeId,
        int fieldCount,
        int descriptorBytes,
        int arenaLength,
        int byteCount,
        int depth,
        out int descriptorOffset)
    {
        descriptorOffset = 0;
        if (depth > MaxCodecRecursionDepth ||
            value.Kind != UnrealNativeValueKindV3.Struct ||
            value.Flags != UnrealNativeValueFlagsV3.ArenaBacked ||
            value.TypeId != expectedTypeId ||
            value.Payload2 != (ulong)fieldCount ||
            value.Payload3 != UnrealNativeAbiV3.ValueSize ||
            byteCount < 0 || byteCount > arenaLength ||
            value.Payload0 > (ulong)byteCount ||
            value.Payload1 != (ulong)descriptorBytes ||
            value.Payload1 > (ulong)byteCount - value.Payload0)
        {
            return false;
        }
        descriptorOffset = (int)value.Payload0;
        return true;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static void FinishStructCell(
        ulong typeId,
        int descriptorOffset,
        int descriptorBytes,
        int fieldCount,
        out UnrealNativeValueV3 encoded)
    {
        encoded = default;
        encoded.Kind = UnrealNativeValueKindV3.Struct;
        encoded.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
        encoded.TypeId = typeId;
        encoded.Payload0 = (ulong)descriptorOffset;
        encoded.Payload1 = (ulong)descriptorBytes;
        encoded.Payload2 = (ulong)fieldCount;
        encoded.Payload3 = UnrealNativeAbiV3.ValueSize;
    }

    private sealed class StructCodec1<TStruct, T0> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<T0, TStruct> _ctor;
        private const int DescriptorBytes = 1 * UnrealNativeAbiV3.ValueSize;

        public StructCodec1(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            _ctor = Expression.Lambda<Func<T0, TStruct>>(Expression.New(shape.Constructor, p0), p0).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0)) return false;
            requiredCapability |= cap0;
            WriteCell(arena, offset, 0, c0);
            FinishStructCell(_typeId, offset, DescriptorBytes, 1, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 1, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0)) return false;
            decoded = _ctor(f0);
            return true;
        }
    }

    private sealed class StructCodec2<TStruct, T0, T1> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<T0, T1, TStruct> _ctor;
        private const int DescriptorBytes = 2 * UnrealNativeAbiV3.ValueSize;

        public StructCodec2(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            _ctor = Expression.Lambda<Func<T0, T1, TStruct>>(Expression.New(shape.Constructor, p0, p1), p0, p1).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1)) return false;
            requiredCapability |= cap0 | cap1;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            FinishStructCell(_typeId, offset, DescriptorBytes, 2, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 2, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1)) return false;
            decoded = _ctor(f0, f1);
            return true;
        }
    }

    private sealed class StructCodec3<TStruct, T0, T1, T2> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<TStruct, T2> _g2;
        private readonly Func<T0, T1, T2, TStruct> _ctor;
        private const int DescriptorBytes = 3 * UnrealNativeAbiV3.ValueSize;

        public StructCodec3(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            _g2 = CompileGetter<TStruct, T2>(shape.Fields[2]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            var p2 = Expression.Parameter(typeof(T2), "p2");
            _ctor = Expression.Lambda<Func<T0, T1, T2, TStruct>>(Expression.New(shape.Constructor, p0, p1, p2), p0, p1, p2).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1) ||
                !TryEncodeNestedField(_g2(value), arena, ref byteCount, out UnrealNativeValueV3 c2, out UnrealNativeCapabilitiesV3 cap2)) return false;
            requiredCapability |= cap0 | cap1 | cap2;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            WriteCell(arena, offset, 2, c2);
            FinishStructCell(_typeId, offset, DescriptorBytes, 3, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 3, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            UnrealNativeValueV3 c2 = ReadCell(arena, offset, 2);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1) ||
                !TryDecodeCore(in c2, arena, byteCount, depth + 1, out T2 f2)) return false;
            decoded = _ctor(f0, f1, f2);
            return true;
        }
    }

    private sealed class StructCodec4<TStruct, T0, T1, T2, T3> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<TStruct, T2> _g2;
        private readonly Func<TStruct, T3> _g3;
        private readonly Func<T0, T1, T2, T3, TStruct> _ctor;
        private const int DescriptorBytes = 4 * UnrealNativeAbiV3.ValueSize;

        public StructCodec4(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            _g2 = CompileGetter<TStruct, T2>(shape.Fields[2]);
            _g3 = CompileGetter<TStruct, T3>(shape.Fields[3]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            var p2 = Expression.Parameter(typeof(T2), "p2");
            var p3 = Expression.Parameter(typeof(T3), "p3");
            _ctor = Expression.Lambda<Func<T0, T1, T2, T3, TStruct>>(Expression.New(shape.Constructor, p0, p1, p2, p3), p0, p1, p2, p3).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1) ||
                !TryEncodeNestedField(_g2(value), arena, ref byteCount, out UnrealNativeValueV3 c2, out UnrealNativeCapabilitiesV3 cap2) ||
                !TryEncodeNestedField(_g3(value), arena, ref byteCount, out UnrealNativeValueV3 c3, out UnrealNativeCapabilitiesV3 cap3)) return false;
            requiredCapability |= cap0 | cap1 | cap2 | cap3;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            WriteCell(arena, offset, 2, c2);
            WriteCell(arena, offset, 3, c3);
            FinishStructCell(_typeId, offset, DescriptorBytes, 4, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 4, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            UnrealNativeValueV3 c2 = ReadCell(arena, offset, 2);
            UnrealNativeValueV3 c3 = ReadCell(arena, offset, 3);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1) ||
                !TryDecodeCore(in c2, arena, byteCount, depth + 1, out T2 f2) ||
                !TryDecodeCore(in c3, arena, byteCount, depth + 1, out T3 f3)) return false;
            decoded = _ctor(f0, f1, f2, f3);
            return true;
        }
    }

    private sealed class StructCodec5<TStruct, T0, T1, T2, T3, T4> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<TStruct, T2> _g2;
        private readonly Func<TStruct, T3> _g3;
        private readonly Func<TStruct, T4> _g4;
        private readonly Func<T0, T1, T2, T3, T4, TStruct> _ctor;
        private const int DescriptorBytes = 5 * UnrealNativeAbiV3.ValueSize;

        public StructCodec5(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            _g2 = CompileGetter<TStruct, T2>(shape.Fields[2]);
            _g3 = CompileGetter<TStruct, T3>(shape.Fields[3]);
            _g4 = CompileGetter<TStruct, T4>(shape.Fields[4]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            var p2 = Expression.Parameter(typeof(T2), "p2");
            var p3 = Expression.Parameter(typeof(T3), "p3");
            var p4 = Expression.Parameter(typeof(T4), "p4");
            _ctor = Expression.Lambda<Func<T0, T1, T2, T3, T4, TStruct>>(
                Expression.New(shape.Constructor, p0, p1, p2, p3, p4), p0, p1, p2, p3, p4).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1) ||
                !TryEncodeNestedField(_g2(value), arena, ref byteCount, out UnrealNativeValueV3 c2, out UnrealNativeCapabilitiesV3 cap2) ||
                !TryEncodeNestedField(_g3(value), arena, ref byteCount, out UnrealNativeValueV3 c3, out UnrealNativeCapabilitiesV3 cap3) ||
                !TryEncodeNestedField(_g4(value), arena, ref byteCount, out UnrealNativeValueV3 c4, out UnrealNativeCapabilitiesV3 cap4)) return false;
            requiredCapability |= cap0 | cap1 | cap2 | cap3 | cap4;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            WriteCell(arena, offset, 2, c2);
            WriteCell(arena, offset, 3, c3);
            WriteCell(arena, offset, 4, c4);
            FinishStructCell(_typeId, offset, DescriptorBytes, 5, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 5, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            UnrealNativeValueV3 c2 = ReadCell(arena, offset, 2);
            UnrealNativeValueV3 c3 = ReadCell(arena, offset, 3);
            UnrealNativeValueV3 c4 = ReadCell(arena, offset, 4);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1) ||
                !TryDecodeCore(in c2, arena, byteCount, depth + 1, out T2 f2) ||
                !TryDecodeCore(in c3, arena, byteCount, depth + 1, out T3 f3) ||
                !TryDecodeCore(in c4, arena, byteCount, depth + 1, out T4 f4)) return false;
            decoded = _ctor(f0, f1, f2, f3, f4);
            return true;
        }
    }

    private sealed class StructCodec6<TStruct, T0, T1, T2, T3, T4, T5> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<TStruct, T2> _g2;
        private readonly Func<TStruct, T3> _g3;
        private readonly Func<TStruct, T4> _g4;
        private readonly Func<TStruct, T5> _g5;
        private readonly Func<T0, T1, T2, T3, T4, T5, TStruct> _ctor;
        private const int DescriptorBytes = 6 * UnrealNativeAbiV3.ValueSize;

        public StructCodec6(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            _g2 = CompileGetter<TStruct, T2>(shape.Fields[2]);
            _g3 = CompileGetter<TStruct, T3>(shape.Fields[3]);
            _g4 = CompileGetter<TStruct, T4>(shape.Fields[4]);
            _g5 = CompileGetter<TStruct, T5>(shape.Fields[5]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            var p2 = Expression.Parameter(typeof(T2), "p2");
            var p3 = Expression.Parameter(typeof(T3), "p3");
            var p4 = Expression.Parameter(typeof(T4), "p4");
            var p5 = Expression.Parameter(typeof(T5), "p5");
            _ctor = Expression.Lambda<Func<T0, T1, T2, T3, T4, T5, TStruct>>(
                Expression.New(shape.Constructor, p0, p1, p2, p3, p4, p5), p0, p1, p2, p3, p4, p5).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1) ||
                !TryEncodeNestedField(_g2(value), arena, ref byteCount, out UnrealNativeValueV3 c2, out UnrealNativeCapabilitiesV3 cap2) ||
                !TryEncodeNestedField(_g3(value), arena, ref byteCount, out UnrealNativeValueV3 c3, out UnrealNativeCapabilitiesV3 cap3) ||
                !TryEncodeNestedField(_g4(value), arena, ref byteCount, out UnrealNativeValueV3 c4, out UnrealNativeCapabilitiesV3 cap4) ||
                !TryEncodeNestedField(_g5(value), arena, ref byteCount, out UnrealNativeValueV3 c5, out UnrealNativeCapabilitiesV3 cap5)) return false;
            requiredCapability |= cap0 | cap1 | cap2 | cap3 | cap4 | cap5;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            WriteCell(arena, offset, 2, c2);
            WriteCell(arena, offset, 3, c3);
            WriteCell(arena, offset, 4, c4);
            WriteCell(arena, offset, 5, c5);
            FinishStructCell(_typeId, offset, DescriptorBytes, 6, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 6, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            UnrealNativeValueV3 c2 = ReadCell(arena, offset, 2);
            UnrealNativeValueV3 c3 = ReadCell(arena, offset, 3);
            UnrealNativeValueV3 c4 = ReadCell(arena, offset, 4);
            UnrealNativeValueV3 c5 = ReadCell(arena, offset, 5);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1) ||
                !TryDecodeCore(in c2, arena, byteCount, depth + 1, out T2 f2) ||
                !TryDecodeCore(in c3, arena, byteCount, depth + 1, out T3 f3) ||
                !TryDecodeCore(in c4, arena, byteCount, depth + 1, out T4 f4) ||
                !TryDecodeCore(in c5, arena, byteCount, depth + 1, out T5 f5)) return false;
            decoded = _ctor(f0, f1, f2, f3, f4, f5);
            return true;
        }
    }

    private sealed class StructCodec7<TStruct, T0, T1, T2, T3, T4, T5, T6> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<TStruct, T2> _g2;
        private readonly Func<TStruct, T3> _g3;
        private readonly Func<TStruct, T4> _g4;
        private readonly Func<TStruct, T5> _g5;
        private readonly Func<TStruct, T6> _g6;
        private readonly Func<T0, T1, T2, T3, T4, T5, T6, TStruct> _ctor;
        private const int DescriptorBytes = 7 * UnrealNativeAbiV3.ValueSize;

        public StructCodec7(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            _g2 = CompileGetter<TStruct, T2>(shape.Fields[2]);
            _g3 = CompileGetter<TStruct, T3>(shape.Fields[3]);
            _g4 = CompileGetter<TStruct, T4>(shape.Fields[4]);
            _g5 = CompileGetter<TStruct, T5>(shape.Fields[5]);
            _g6 = CompileGetter<TStruct, T6>(shape.Fields[6]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            var p2 = Expression.Parameter(typeof(T2), "p2");
            var p3 = Expression.Parameter(typeof(T3), "p3");
            var p4 = Expression.Parameter(typeof(T4), "p4");
            var p5 = Expression.Parameter(typeof(T5), "p5");
            var p6 = Expression.Parameter(typeof(T6), "p6");
            _ctor = Expression.Lambda<Func<T0, T1, T2, T3, T4, T5, T6, TStruct>>(
                Expression.New(shape.Constructor, p0, p1, p2, p3, p4, p5, p6), p0, p1, p2, p3, p4, p5, p6).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1) ||
                !TryEncodeNestedField(_g2(value), arena, ref byteCount, out UnrealNativeValueV3 c2, out UnrealNativeCapabilitiesV3 cap2) ||
                !TryEncodeNestedField(_g3(value), arena, ref byteCount, out UnrealNativeValueV3 c3, out UnrealNativeCapabilitiesV3 cap3) ||
                !TryEncodeNestedField(_g4(value), arena, ref byteCount, out UnrealNativeValueV3 c4, out UnrealNativeCapabilitiesV3 cap4) ||
                !TryEncodeNestedField(_g5(value), arena, ref byteCount, out UnrealNativeValueV3 c5, out UnrealNativeCapabilitiesV3 cap5) ||
                !TryEncodeNestedField(_g6(value), arena, ref byteCount, out UnrealNativeValueV3 c6, out UnrealNativeCapabilitiesV3 cap6)) return false;
            requiredCapability |= cap0 | cap1 | cap2 | cap3 | cap4 | cap5 | cap6;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            WriteCell(arena, offset, 2, c2);
            WriteCell(arena, offset, 3, c3);
            WriteCell(arena, offset, 4, c4);
            WriteCell(arena, offset, 5, c5);
            WriteCell(arena, offset, 6, c6);
            FinishStructCell(_typeId, offset, DescriptorBytes, 7, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 7, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            UnrealNativeValueV3 c2 = ReadCell(arena, offset, 2);
            UnrealNativeValueV3 c3 = ReadCell(arena, offset, 3);
            UnrealNativeValueV3 c4 = ReadCell(arena, offset, 4);
            UnrealNativeValueV3 c5 = ReadCell(arena, offset, 5);
            UnrealNativeValueV3 c6 = ReadCell(arena, offset, 6);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1) ||
                !TryDecodeCore(in c2, arena, byteCount, depth + 1, out T2 f2) ||
                !TryDecodeCore(in c3, arena, byteCount, depth + 1, out T3 f3) ||
                !TryDecodeCore(in c4, arena, byteCount, depth + 1, out T4 f4) ||
                !TryDecodeCore(in c5, arena, byteCount, depth + 1, out T5 f5) ||
                !TryDecodeCore(in c6, arena, byteCount, depth + 1, out T6 f6)) return false;
            decoded = _ctor(f0, f1, f2, f3, f4, f5, f6);
            return true;
        }
    }

    private sealed class StructCodec8<TStruct, T0, T1, T2, T3, T4, T5, T6, T7> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly Func<TStruct, T0> _g0;
        private readonly Func<TStruct, T1> _g1;
        private readonly Func<TStruct, T2> _g2;
        private readonly Func<TStruct, T3> _g3;
        private readonly Func<TStruct, T4> _g4;
        private readonly Func<TStruct, T5> _g5;
        private readonly Func<TStruct, T6> _g6;
        private readonly Func<TStruct, T7> _g7;
        private readonly Func<T0, T1, T2, T3, T4, T5, T6, T7, TStruct> _ctor;
        private const int DescriptorBytes = 8 * UnrealNativeAbiV3.ValueSize;

        public StructCodec8(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _g0 = CompileGetter<TStruct, T0>(shape.Fields[0]);
            _g1 = CompileGetter<TStruct, T1>(shape.Fields[1]);
            _g2 = CompileGetter<TStruct, T2>(shape.Fields[2]);
            _g3 = CompileGetter<TStruct, T3>(shape.Fields[3]);
            _g4 = CompileGetter<TStruct, T4>(shape.Fields[4]);
            _g5 = CompileGetter<TStruct, T5>(shape.Fields[5]);
            _g6 = CompileGetter<TStruct, T6>(shape.Fields[6]);
            _g7 = CompileGetter<TStruct, T7>(shape.Fields[7]);
            var p0 = Expression.Parameter(typeof(T0), "p0");
            var p1 = Expression.Parameter(typeof(T1), "p1");
            var p2 = Expression.Parameter(typeof(T2), "p2");
            var p3 = Expression.Parameter(typeof(T3), "p3");
            var p4 = Expression.Parameter(typeof(T4), "p4");
            var p5 = Expression.Parameter(typeof(T5), "p5");
            var p6 = Expression.Parameter(typeof(T6), "p6");
            var p7 = Expression.Parameter(typeof(T7), "p7");
            _ctor = Expression.Lambda<Func<T0, T1, T2, T3, T4, T5, T6, T7, TStruct>>(
                Expression.New(shape.Constructor, p0, p1, p2, p3, p4, p5, p6, p7), p0, p1, p2, p3, p4, p5, p6, p7).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || DescriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += DescriptorBytes;
            if (!TryEncodeNestedField(_g0(value), arena, ref byteCount, out UnrealNativeValueV3 c0, out UnrealNativeCapabilitiesV3 cap0) ||
                !TryEncodeNestedField(_g1(value), arena, ref byteCount, out UnrealNativeValueV3 c1, out UnrealNativeCapabilitiesV3 cap1) ||
                !TryEncodeNestedField(_g2(value), arena, ref byteCount, out UnrealNativeValueV3 c2, out UnrealNativeCapabilitiesV3 cap2) ||
                !TryEncodeNestedField(_g3(value), arena, ref byteCount, out UnrealNativeValueV3 c3, out UnrealNativeCapabilitiesV3 cap3) ||
                !TryEncodeNestedField(_g4(value), arena, ref byteCount, out UnrealNativeValueV3 c4, out UnrealNativeCapabilitiesV3 cap4) ||
                !TryEncodeNestedField(_g5(value), arena, ref byteCount, out UnrealNativeValueV3 c5, out UnrealNativeCapabilitiesV3 cap5) ||
                !TryEncodeNestedField(_g6(value), arena, ref byteCount, out UnrealNativeValueV3 c6, out UnrealNativeCapabilitiesV3 cap6) ||
                !TryEncodeNestedField(_g7(value), arena, ref byteCount, out UnrealNativeValueV3 c7, out UnrealNativeCapabilitiesV3 cap7)) return false;
            requiredCapability |= cap0 | cap1 | cap2 | cap3 | cap4 | cap5 | cap6 | cap7;
            WriteCell(arena, offset, 0, c0);
            WriteCell(arena, offset, 1, c1);
            WriteCell(arena, offset, 2, c2);
            WriteCell(arena, offset, 3, c3);
            WriteCell(arena, offset, 4, c4);
            WriteCell(arena, offset, 5, c5);
            WriteCell(arena, offset, 6, c6);
            WriteCell(arena, offset, 7, c7);
            FinishStructCell(_typeId, offset, DescriptorBytes, 8, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, 8, DescriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            UnrealNativeValueV3 c0 = ReadCell(arena, offset, 0);
            UnrealNativeValueV3 c1 = ReadCell(arena, offset, 1);
            UnrealNativeValueV3 c2 = ReadCell(arena, offset, 2);
            UnrealNativeValueV3 c3 = ReadCell(arena, offset, 3);
            UnrealNativeValueV3 c4 = ReadCell(arena, offset, 4);
            UnrealNativeValueV3 c5 = ReadCell(arena, offset, 5);
            UnrealNativeValueV3 c6 = ReadCell(arena, offset, 6);
            UnrealNativeValueV3 c7 = ReadCell(arena, offset, 7);
            if (!TryDecodeCore(in c0, arena, byteCount, depth + 1, out T0 f0) ||
                !TryDecodeCore(in c1, arena, byteCount, depth + 1, out T1 f1) ||
                !TryDecodeCore(in c2, arena, byteCount, depth + 1, out T2 f2) ||
                !TryDecodeCore(in c3, arena, byteCount, depth + 1, out T3 f3) ||
                !TryDecodeCore(in c4, arena, byteCount, depth + 1, out T4 f4) ||
                !TryDecodeCore(in c5, arena, byteCount, depth + 1, out T5 f5) ||
                !TryDecodeCore(in c6, arena, byteCount, depth + 1, out T6 f6) ||
                !TryDecodeCore(in c7, arena, byteCount, depth + 1, out T7 f7)) return false;
            decoded = _ctor(f0, f1, f2, f3, f4, f5, f6, f7);
            return true;
        }
    }

    private sealed class GeneralStructCodec<TStruct> : TypedStructCodec<TStruct>
    {
        private readonly ulong _typeId;
        private readonly int _fieldCount;
        private readonly int _descriptorBytes;
        private readonly Type[] _fieldTypes;
        private readonly Func<TStruct, object?>[] _getters;
        private readonly Func<object?[], TStruct> _ctor;

        public GeneralStructCodec(UnrealStructShape shape, ulong typeId)
        {
            _typeId = typeId;
            _fieldCount = shape.Fields.Length;
            _descriptorBytes = checked(_fieldCount * UnrealNativeAbiV3.ValueSize);
            _fieldTypes = new Type[_fieldCount];
            _getters = new Func<TStruct, object?>[_fieldCount];
            ParameterExpression structParam = Expression.Parameter(typeof(TStruct), "s");
            ParameterExpression argsParam = Expression.Parameter(typeof(object?[]), "args");
            var ctorArgs = new Expression[_fieldCount];
            for (int i = 0; i < _fieldCount; i++)
            {
                PropertyInfo prop = shape.Fields[i];
                _fieldTypes[i] = prop.PropertyType;
                _getters[i] = Expression.Lambda<Func<TStruct, object?>>(
                    Expression.Convert(Expression.Property(structParam, prop), typeof(object)),
                    structParam).Compile();
                ctorArgs[i] = Expression.Convert(
                    Expression.ArrayIndex(argsParam, Expression.Constant(i)),
                    prop.PropertyType);
            }
            _ctor = Expression.Lambda<Func<object?[], TStruct>>(
                Expression.New(shape.Constructor, ctorArgs),
                argsParam).Compile();
        }

        public override bool TryEncode(in TStruct value, Span<byte> arena, ref int byteCount, out UnrealNativeValueV3 encoded, out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Structs;
            if (byteCount < 0 || _descriptorBytes > arena.Length - byteCount) return false;
            int offset = byteCount;
            byteCount += _descriptorBytes;
            for (int i = 0; i < _fieldCount; i++)
            {
                if (!TryEncodeDynamic(_getters[i](value), _fieldTypes[i], arena, ref byteCount, out UnrealNativeValueV3 cell, out UnrealNativeCapabilitiesV3 fieldCap))
                {
                    return false;
                }
                requiredCapability |= fieldCap;
                WriteCell(arena, offset, i, cell);
            }
            FinishStructCell(_typeId, offset, _descriptorBytes, _fieldCount, out encoded);
            return true;
        }

        public override bool TryDecode(in UnrealNativeValueV3 value, ReadOnlySpan<byte> arena, int byteCount, int depth, out TStruct decoded)
        {
            decoded = default!;
            if (!ValidateStructHeader(in value, _typeId, _fieldCount, _descriptorBytes, arena.Length, byteCount, depth, out int offset)) return false;
            var args = new object?[_fieldCount];
            for (int i = 0; i < _fieldCount; i++)
            {
                UnrealNativeValueV3 cell = ReadCell(arena, offset, i);
                if (!TryDecodeNested(_fieldTypes[i], cell, arena, byteCount, depth + 1, out args[i])) return false;
            }
            decoded = _ctor(args);
            return true;
        }
    }

    private abstract class TypedContainerCodec<TContainer>
    {
        public abstract bool TryEncode(
            TContainer value,
            Span<byte> arena,
            ref int byteCount,
            out UnrealNativeValueV3 encoded,
            out UnrealNativeCapabilitiesV3 requiredCapability);

        public abstract bool TryDecode(
            in UnrealNativeValueV3 container,
            ReadOnlySpan<byte> arena,
            int byteCount,
            int depth,
            out TContainer decoded);
    }

    private static class ContainerCodecCache<TContainer>
    {
        public static readonly TypedContainerCodec<TContainer>? Instance = Create();

        private static TypedContainerCodec<TContainer>? Create()
        {
            Type t = typeof(TContainer);
            if (!TryBuildContainerShapeUncached(
                    t,
                    out UnrealNativeValueKindV3 kind,
                    out Type? elementType,
                    out Type? keyType,
                    out Type? valueType,
                    out string nativeName))
            {
                return null;
            }
            ulong typeId = UnrealTypeIdV3.FromPath(nativeName);
            if (typeId == 0)
            {
                return null;
            }
            if (kind == UnrealNativeValueKindV3.Array && elementType is not null)
            {
                return (TypedContainerCodec<TContainer>)Activator.CreateInstance(
                    typeof(ArrayContainerCodec<>).MakeGenericType(elementType),
                    typeId)!;
            }
            if (kind == UnrealNativeValueKindV3.Set && elementType is not null)
            {
                return (TypedContainerCodec<TContainer>)Activator.CreateInstance(
                    typeof(SetContainerCodec<>).MakeGenericType(elementType),
                    typeId)!;
            }
            if (kind == UnrealNativeValueKindV3.Map && keyType is not null && valueType is not null)
            {
                return (TypedContainerCodec<TContainer>)Activator.CreateInstance(
                    typeof(MapContainerCodec<,>).MakeGenericType(keyType, valueType),
                    typeId)!;
            }
            return null;
        }
    }

    private static IEqualityComparer<T>? CreateTypedIdentityComparer<T>()
    {
        if (typeof(T) == typeof(UnrealName))
            return (IEqualityComparer<T>)(object)UnrealNameComparer.Instance;
        if (typeof(T) == typeof(UnrealSoftObjectHandle))
            return (IEqualityComparer<T>)(object)UnrealSoftObjectComparer.Instance;
        if (typeof(T) == typeof(UnrealSoftClassHandle))
            return (IEqualityComparer<T>)(object)UnrealSoftClassComparer.Instance;
        return null;
    }

    private sealed class ArrayContainerCodec<TElement>(ulong typeId) : TypedContainerCodec<IReadOnlyList<TElement>>
    {
        private readonly ulong _typeId = typeId;

        public override bool TryEncode(
            IReadOnlyList<TElement> value,
            Span<byte> arena,
            ref int byteCount,
            out UnrealNativeValueV3 encoded,
            out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Containers;
            if (value is null) return false;
            int count = value.Count;
            if (count < 0) return false;
            int descriptorBytes;
            try
            {
                descriptorBytes = checked(count * UnrealNativeAbiV3.ValueSize);
            }
            catch (OverflowException)
            {
                return false;
            }
            if (byteCount < 0 || descriptorBytes > arena.Length - byteCount) return false;
            int descriptorOffset = byteCount;
            byteCount += descriptorBytes;

            if (value is TElement[] array)
            {
                for (int i = 0; i < array.Length; i++)
                {
                    if (!TryEncodeNestedField(array[i], arena, ref byteCount, out UnrealNativeValueV3 cell, out UnrealNativeCapabilitiesV3 elemCap))
                        return false;
                    requiredCapability |= elemCap;
                    WriteCell(arena, descriptorOffset, i, cell);
                }
            }
            else if (value is List<TElement> list)
            {
                for (int i = 0; i < count; i++)
                {
                    if (!TryEncodeNestedField(list[i], arena, ref byteCount, out UnrealNativeValueV3 cell, out UnrealNativeCapabilitiesV3 elemCap))
                        return false;
                    requiredCapability |= elemCap;
                    WriteCell(arena, descriptorOffset, i, cell);
                }
            }
            else
            {
                for (int i = 0; i < count; i++)
                {
                    if (!TryEncodeNestedField(value[i], arena, ref byteCount, out UnrealNativeValueV3 cell, out UnrealNativeCapabilitiesV3 elemCap))
                        return false;
                    requiredCapability |= elemCap;
                    WriteCell(arena, descriptorOffset, i, cell);
                }
            }

            encoded.Kind = UnrealNativeValueKindV3.Array;
            encoded.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
            encoded.TypeId = _typeId;
            encoded.Payload0 = (ulong)descriptorOffset;
            encoded.Payload1 = (ulong)descriptorBytes;
            encoded.Payload2 = (ulong)count;
            encoded.Payload3 = UnrealNativeAbiV3.ValueSize;
            return true;
        }

        public override bool TryDecode(
            in UnrealNativeValueV3 container,
            ReadOnlySpan<byte> arena,
            int byteCount,
            int depth,
            out IReadOnlyList<TElement> decoded)
        {
            decoded = null!;
            if (depth > MaxCodecRecursionDepth ||
                container.Kind != UnrealNativeValueKindV3.Array ||
                container.Flags != UnrealNativeValueFlagsV3.ArenaBacked ||
                container.TypeId != _typeId ||
                container.Payload2 > int.MaxValue ||
                container.Payload3 != UnrealNativeAbiV3.ValueSize ||
                byteCount < 0 || byteCount > arena.Length)
            {
                return false;
            }
            int entries = (int)container.Payload2;
            int descriptorBytes;
            try
            {
                descriptorBytes = checked(entries * UnrealNativeAbiV3.ValueSize);
            }
            catch (OverflowException)
            {
                return false;
            }
            if (container.Payload0 > (ulong)byteCount ||
                container.Payload1 != (ulong)descriptorBytes ||
                container.Payload1 > (ulong)byteCount - container.Payload0)
            {
                return false;
            }
            int descriptorOffset = (int)container.Payload0;
            var list = new List<TElement>(entries);
            for (int i = 0; i < entries; i++)
            {
                UnrealNativeValueV3 cell = ReadCell(arena, descriptorOffset, i);
                if (!TryDecodeCore(in cell, arena, byteCount, depth + 1, out TElement item))
                {
                    return false;
                }
                list.Add(item);
            }
            decoded = list;
            return true;
        }
    }

    private sealed class SetContainerCodec<TElement>(ulong typeId) : TypedContainerCodec<IReadOnlySet<TElement>>
    {
        private readonly ulong _typeId = typeId;
        private readonly IEqualityComparer<TElement>? _comparer = CreateTypedIdentityComparer<TElement>();

        public override bool TryEncode(
            IReadOnlySet<TElement> value,
            Span<byte> arena,
            ref int byteCount,
            out UnrealNativeValueV3 encoded,
            out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Containers;
            if (value is null) return false;
            int count = value.Count;
            if (count < 0) return false;
            int descriptorBytes;
            try
            {
                descriptorBytes = checked(count * UnrealNativeAbiV3.ValueSize);
            }
            catch (OverflowException)
            {
                return false;
            }
            if (byteCount < 0 || descriptorBytes > arena.Length - byteCount) return false;
            int descriptorOffset = byteCount;
            byteCount += descriptorBytes;
            HashSet<TElement> seen = _comparer is null
                ? new HashSet<TElement>(count)
                : new HashSet<TElement>(count, _comparer);
            int index = 0;
            foreach (TElement item in value)
            {
                if ((!typeof(TElement).IsValueType && item is null) || !seen.Add(item) || index >= count)
                    return false;
                if (!TryEncodeNestedField(item, arena, ref byteCount, out UnrealNativeValueV3 cell, out UnrealNativeCapabilitiesV3 elemCap))
                    return false;
                requiredCapability |= elemCap;
                WriteCell(arena, descriptorOffset, index++, cell);
            }
            if (index != count) return false;
            encoded.Kind = UnrealNativeValueKindV3.Set;
            encoded.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
            encoded.TypeId = _typeId;
            encoded.Payload0 = (ulong)descriptorOffset;
            encoded.Payload1 = (ulong)descriptorBytes;
            encoded.Payload2 = (ulong)count;
            encoded.Payload3 = UnrealNativeAbiV3.ValueSize;
            return true;
        }

        public override bool TryDecode(
            in UnrealNativeValueV3 container,
            ReadOnlySpan<byte> arena,
            int byteCount,
            int depth,
            out IReadOnlySet<TElement> decoded)
        {
            decoded = null!;
            if (depth > MaxCodecRecursionDepth ||
                container.Kind != UnrealNativeValueKindV3.Set ||
                container.Flags != UnrealNativeValueFlagsV3.ArenaBacked ||
                container.TypeId != _typeId ||
                container.Payload2 > int.MaxValue ||
                container.Payload3 != UnrealNativeAbiV3.ValueSize ||
                byteCount < 0 || byteCount > arena.Length)
            {
                return false;
            }
            int entries = (int)container.Payload2;
            int descriptorBytes;
            try
            {
                descriptorBytes = checked(entries * UnrealNativeAbiV3.ValueSize);
            }
            catch (OverflowException)
            {
                return false;
            }
            if (container.Payload0 > (ulong)byteCount ||
                container.Payload1 != (ulong)descriptorBytes ||
                container.Payload1 > (ulong)byteCount - container.Payload0)
            {
                return false;
            }
            int descriptorOffset = (int)container.Payload0;
            HashSet<TElement> set = _comparer is null
                ? new HashSet<TElement>(entries)
                : new HashSet<TElement>(entries, _comparer);
            for (int i = 0; i < entries; i++)
            {
                UnrealNativeValueV3 cell = ReadCell(arena, descriptorOffset, i);
                if (!TryDecodeCore(in cell, arena, byteCount, depth + 1, out TElement item) ||
                    !set.Add(item))
                {
                    return false;
                }
            }
            decoded = set;
            return true;
        }
    }

    private sealed class MapContainerCodec<TKey, TValue>(ulong typeId) : TypedContainerCodec<IReadOnlyDictionary<TKey, TValue>>
        where TKey : notnull
    {
        private readonly ulong _typeId = typeId;
        private readonly IEqualityComparer<TKey>? _keyComparer = CreateTypedIdentityComparer<TKey>();

        public override bool TryEncode(
            IReadOnlyDictionary<TKey, TValue> value,
            Span<byte> arena,
            ref int byteCount,
            out UnrealNativeValueV3 encoded,
            out UnrealNativeCapabilitiesV3 requiredCapability)
        {
            encoded = default;
            requiredCapability = UnrealNativeCapabilitiesV3.Containers;
            if (value is null) return false;
            int count = value.Count;
            if (count < 0) return false;
            int cellCount;
            int descriptorBytes;
            try
            {
                cellCount = checked(count * 2);
                descriptorBytes = checked(cellCount * UnrealNativeAbiV3.ValueSize);
            }
            catch (OverflowException)
            {
                return false;
            }
            if (byteCount < 0 || descriptorBytes > arena.Length - byteCount) return false;
            int descriptorOffset = byteCount;
            byteCount += descriptorBytes;
            HashSet<TKey> seenKeys = _keyComparer is null
                ? new HashSet<TKey>(count)
                : new HashSet<TKey>(count, _keyComparer);
            int cellIndex = 0;
            foreach (KeyValuePair<TKey, TValue> pair in value)
            {
                if ((!typeof(TKey).IsValueType && pair.Key is null) || !seenKeys.Add(pair.Key) || cellIndex + 2 > cellCount)
                    return false;
                if (!TryEncodeNestedField(pair.Key, arena, ref byteCount, out UnrealNativeValueV3 keyCell, out UnrealNativeCapabilitiesV3 keyCap) ||
                    !TryEncodeNestedField(pair.Value, arena, ref byteCount, out UnrealNativeValueV3 valCell, out UnrealNativeCapabilitiesV3 valCap))
                    return false;
                requiredCapability |= keyCap | valCap;
                WriteCell(arena, descriptorOffset, cellIndex++, keyCell);
                WriteCell(arena, descriptorOffset, cellIndex++, valCell);
            }
            if (cellIndex != cellCount) return false;
            encoded.Kind = UnrealNativeValueKindV3.Map;
            encoded.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
            encoded.TypeId = _typeId;
            encoded.Payload0 = (ulong)descriptorOffset;
            encoded.Payload1 = (ulong)descriptorBytes;
            encoded.Payload2 = (ulong)count;
            encoded.Payload3 = UnrealNativeAbiV3.ValueSize;
            return true;
        }

        public override bool TryDecode(
            in UnrealNativeValueV3 container,
            ReadOnlySpan<byte> arena,
            int byteCount,
            int depth,
            out IReadOnlyDictionary<TKey, TValue> decoded)
        {
            decoded = null!;
            if (depth > MaxCodecRecursionDepth ||
                container.Kind != UnrealNativeValueKindV3.Map ||
                container.Flags != UnrealNativeValueFlagsV3.ArenaBacked ||
                container.TypeId != _typeId ||
                container.Payload2 > int.MaxValue ||
                container.Payload3 != UnrealNativeAbiV3.ValueSize ||
                byteCount < 0 || byteCount > arena.Length)
            {
                return false;
            }
            int entries = (int)container.Payload2;
            int descriptorBytes;
            try
            {
                int cellCount = checked(entries * 2);
                descriptorBytes = checked(cellCount * UnrealNativeAbiV3.ValueSize);
            }
            catch (OverflowException)
            {
                return false;
            }
            if (container.Payload0 > (ulong)byteCount ||
                container.Payload1 != (ulong)descriptorBytes ||
                container.Payload1 > (ulong)byteCount - container.Payload0)
            {
                return false;
            }
            int descriptorOffset = (int)container.Payload0;
            Dictionary<TKey, TValue> dict = _keyComparer is null
                ? new Dictionary<TKey, TValue>(entries)
                : new Dictionary<TKey, TValue>(entries, _keyComparer);
            for (int i = 0; i < entries; i++)
            {
                UnrealNativeValueV3 keyCell = ReadCell(arena, descriptorOffset, i * 2);
                UnrealNativeValueV3 valCell = ReadCell(arena, descriptorOffset, i * 2 + 1);
                if (!TryDecodeCore(in keyCell, arena, byteCount, depth + 1, out TKey key) ||
                    !TryDecodeCore(in valCell, arena, byteCount, depth + 1, out TValue val) ||
                    (!typeof(TKey).IsValueType && key is null) ||
                    !dict.TryAdd(key, val))
                {
                    return false;
                }
            }
            decoded = dict;
            return true;
        }
    }
}
