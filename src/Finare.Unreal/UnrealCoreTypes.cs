namespace Finare.Unreal;

[AttributeUsage(AttributeTargets.Class | AttributeTargets.Struct, AllowMultiple = false, Inherited = false)]
public sealed class UnrealInheritanceAttribute(string? baseTypePath, params string[] interfacePaths) : Attribute
{
    public string? BaseTypePath { get; } = baseTypePath;

    public IReadOnlyList<string> InterfacePaths { get; } = interfacePaths;
}

[AttributeUsage(
    AttributeTargets.Class | AttributeTargets.Struct | AttributeTargets.Property | AttributeTargets.Method,
    AllowMultiple = false,
    Inherited = false)]
public sealed class UnrealBlueprintMetadataAttribute : Attribute
{
    public string? DisplayName { get; set; }

    public string? Category { get; set; }

    public string? Tooltip { get; set; }

    public string? WorldContextParameter { get; set; }

    public bool Latent { get; set; }

    public string? LatentInfoParameter { get; set; }

    public bool ThreadSafe { get; set; }

    public bool CallableWithoutWorldContext { get; set; }
}

[AttributeUsage(AttributeTargets.Method, AllowMultiple = false, Inherited = false)]
public sealed class UnrealStaticFunctionAttribute : Attribute;

/// <summary>Identifies a generated, field-addressable UScriptStruct value.</summary>
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false, Inherited = false)]
public sealed class UnrealStructAttribute(string path, string nativeName) : Attribute
{
    public string Path { get; } = string.IsNullOrWhiteSpace(path)
        ? throw new ArgumentException("A canonical Unreal struct path is required.", nameof(path))
        : path;

    public string NativeName { get; } = string.IsNullOrWhiteSpace(nativeName)
        ? throw new ArgumentException("A native Unreal struct name is required.", nameof(nativeName))
        : nativeName;
}

/// <summary>Identifies a generated, strongly typed UEnum value.</summary>
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false, Inherited = false)]
public sealed class UnrealEnumAttribute(string path, string nativeName) : Attribute
{
    public string Path { get; } = string.IsNullOrWhiteSpace(path)
        ? throw new ArgumentException("A canonical Unreal enum path is required.", nameof(path))
        : path;

    public string NativeName { get; } = string.IsNullOrWhiteSpace(nativeName)
        ? throw new ArgumentException("A native Unreal enum name is required.", nameof(nativeName))
        : nativeName;
}

/// <summary>Preserves the exact integral value of a generated Unreal enum constant.</summary>
[AttributeUsage(AttributeTargets.Property, AllowMultiple = false, Inherited = false)]
public sealed class UnrealEnumConstantAttribute(long value) : Attribute
{
    public long Value { get; } = value;
}

/// <summary>Common value contract implemented by generated strongly typed UEnum wrappers.</summary>
public interface IUnrealEnumValue
{
    long Value { get; }
}

/// <summary>Preserves the canonical reflected field order used by ABI v3.</summary>
[AttributeUsage(AttributeTargets.Property, AllowMultiple = false, Inherited = false)]
public sealed class UnrealStructFieldAttribute : Attribute
{
    public UnrealStructFieldAttribute(int index)
    {
        Index = index >= 0
            ? index
            : throw new ArgumentOutOfRangeException(nameof(index));
        NativeName = string.Empty;
    }

    public UnrealStructFieldAttribute(int index, string nativeName)
    {
        Index = index >= 0
            ? index
            : throw new ArgumentOutOfRangeException(nameof(index));
        NativeName = string.IsNullOrWhiteSpace(nativeName)
            ? throw new ArgumentException("A native Unreal field name is required.", nameof(nativeName))
            : nativeName;
    }

    public int Index { get; }

    public string NativeName { get; }
}

/// <summary>Strongly typed FName value used by generated Unreal bindings.</summary>
[UnrealValue]
public readonly record struct UnrealName
{
    private readonly string? _value;

    public UnrealName(string value)
    {
        _value = value ?? throw new ArgumentNullException(nameof(value));
    }

    public string Value => _value ?? string.Empty;

    public override string ToString() => Value;
}

/// <summary>Strongly typed FText value used by generated Unreal bindings.</summary>
[UnrealValue]
public readonly record struct UnrealText
{
    private readonly string? _value;

    public UnrealText(string value)
    {
        _value = value ?? throw new ArgumentNullException(nameof(value));
    }

    public string Value => _value ?? string.Empty;

    public override string ToString() => Value;
}

/// <summary>Type-checked value for a reflected UEnum whose symbols are not yet exported.</summary>
[UnrealValue]
public readonly record struct UnrealEnumValue
{
    public UnrealEnumValue(string typePath, long value)
    {
        if (string.IsNullOrWhiteSpace(typePath))
        {
            throw new ArgumentException("A canonical Unreal enum type path is required.", nameof(typePath));
        }

        TypePath = typePath;
        Value = value;
    }

    public string TypePath { get; }

    public long Value { get; }
}

/// <summary>Asset-path value for a reflected TSoftObjectPtr without forcing a synchronous load.</summary>
[UnrealValue]
public readonly record struct UnrealSoftObjectHandle
{
    public UnrealSoftObjectHandle(string assetPath)
    {
        AssetPath = assetPath ?? throw new ArgumentNullException(nameof(assetPath));
    }

    public string AssetPath { get; }

    public bool IsNull => string.IsNullOrEmpty(AssetPath);

    public override string ToString() => AssetPath ?? string.Empty;
}

/// <summary>Asset-path value for a reflected TSoftClassPtr without loading the class.</summary>
[UnrealValue]
public readonly record struct UnrealSoftClassHandle
{
    public UnrealSoftClassHandle(string assetPath)
    {
        AssetPath = assetPath ?? throw new ArgumentNullException(nameof(assetPath));
    }

    public string AssetPath { get; }

    public bool IsNull => string.IsNullOrEmpty(AssetPath);

    public override string ToString() => AssetPath ?? string.Empty;
}

/// <summary>Double-precision FVector shape used by UE5 large world coordinates.</summary>
[UnrealValue]
public readonly record struct UnrealVector(double X, double Y, double Z)
{
    public static UnrealVector Zero => default;

    public static UnrealVector One => new(1.0, 1.0, 1.0);

    public double LengthSquared => (X * X) + (Y * Y) + (Z * Z);

    public double Length => Math.Sqrt(LengthSquared);

    public UnrealVector Normalize(double tolerance = 1e-8)
    {
        double lengthSquared = LengthSquared;
        if (lengthSquared <= tolerance * tolerance)
        {
            return Zero;
        }
        return this / Math.Sqrt(lengthSquared);
    }

    public static double Dot(UnrealVector a, UnrealVector b) =>
        (a.X * b.X) + (a.Y * b.Y) + (a.Z * b.Z);

    public static UnrealVector Cross(UnrealVector a, UnrealVector b) =>
        new(
            (a.Y * b.Z) - (a.Z * b.Y),
            (a.Z * b.X) - (a.X * b.Z),
            (a.X * b.Y) - (a.Y * b.X));

    public static double DistanceSquared(UnrealVector a, UnrealVector b) =>
        (a - b).LengthSquared;

    public static double Distance(UnrealVector a, UnrealVector b) =>
        (a - b).Length;

    public static UnrealVector operator +(UnrealVector a, UnrealVector b) =>
        new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);

    public static UnrealVector operator -(UnrealVector a, UnrealVector b) =>
        new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);

    public static UnrealVector operator -(UnrealVector value) =>
        new(-value.X, -value.Y, -value.Z);

    public static UnrealVector operator *(UnrealVector value, double scalar) =>
        new(value.X * scalar, value.Y * scalar, value.Z * scalar);

    public static UnrealVector operator *(double scalar, UnrealVector value) =>
        new(value.X * scalar, value.Y * scalar, value.Z * scalar);

    public static UnrealVector operator /(UnrealVector value, double scalar) =>
        new(value.X / scalar, value.Y / scalar, value.Z / scalar);
}

/// <summary>Double-precision FRotator shape in Pitch/Yaw/Roll order.</summary>
[UnrealValue]
public readonly record struct UnrealRotator(double Pitch, double Yaw, double Roll)
{
    public static UnrealRotator Zero => default;

    public static UnrealRotator operator +(UnrealRotator a, UnrealRotator b) =>
        new(a.Pitch + b.Pitch, a.Yaw + b.Yaw, a.Roll + b.Roll);

    public static UnrealRotator operator -(UnrealRotator a, UnrealRotator b) =>
        new(a.Pitch - b.Pitch, a.Yaw - b.Yaw, a.Roll - b.Roll);

    public static UnrealRotator operator -(UnrealRotator value) =>
        new(-value.Pitch, -value.Yaw, -value.Roll);

    public static UnrealRotator operator *(UnrealRotator value, double scalar) =>
        new(value.Pitch * scalar, value.Yaw * scalar, value.Roll * scalar);

    public static UnrealRotator operator *(double scalar, UnrealRotator value) =>
        new(value.Pitch * scalar, value.Yaw * scalar, value.Roll * scalar);
}

/// <summary>Double-precision FQuat shape in X/Y/Z/W order.</summary>
public readonly record struct UnrealQuaternion(double X, double Y, double Z, double W)
{
    public static UnrealQuaternion Identity => new(0.0, 0.0, 0.0, 1.0);
}

/// <summary>FTransform shape with quaternion rotation and double-precision vectors.</summary>
[UnrealValue]
public readonly record struct UnrealTransform(
    UnrealQuaternion Rotation,
    UnrealVector Translation,
    UnrealVector Scale3D)
{
    public static UnrealTransform Identity =>
        new(UnrealQuaternion.Identity, UnrealVector.Zero, UnrealVector.One);
}

public enum UnrealParameterDirection
{
    Input,
    Output,
    InputOutput,
}

public enum UnrealDelegateKind
{
    SingleCast,
    Multicast,
}
