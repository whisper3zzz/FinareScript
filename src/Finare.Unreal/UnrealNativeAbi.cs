using System.Runtime.InteropServices;

namespace Finare.Unreal;

/// <summary>
/// Stable value-kind numbers shared with FFinareNativeValue.
/// Append-only after ABI v3 is published.
/// </summary>
public enum UnrealNativeValueKind : byte
{
    Void = 0,
    Boolean = 1,
    Int8 = 2,
    UInt8 = 3,
    Int16 = 4,
    UInt16 = 5,
    Int32 = 6,
    UInt32 = 7,
    Int64 = 8,
    UInt64 = 9,
    Float32 = 10,
    Float64 = 11,
    Enum = 12,
    Name = 13,
    String = 14,
    Text = 15,
    Object = 16,
    Class = 17,
    Vector3 = 18,
    Rotator3 = 19,
    Transform = 20,
    Struct = 21,
    Array = 22,
    Set = 23,
    Map = 24,
    ByteBuffer = 25,
    // Valid only on the separate native-object transport, never a UObject cell.
    NativeObject = 26,
    Callback = 27,
}

[Flags]
public enum UnrealNativeValueFlags : byte
{
    None = 0,
    Null = 1 << 0,
    ArenaBacked = 1 << 1,
}

public enum UnrealNativeCallStatus : byte
{
    Uninitialized = 0,
    Success = 1,
    InvocationFailure = 2,
    BufferTooSmall = 3,
    InvalidFrame = 4,
    TransportUnavailable = 5,
}

[Flags]
public enum UnrealNativeCapabilities : ulong
{
    None = 0,
    FixedScalars = 1UL << 0,
    Enums = 1UL << 1,
    ObjectHandles = 1UL << 2,
    VectorAndRotator = 1UL << 3,
    Transform = 1UL << 4,
    Utf8Text = 1UL << 5,
    Containers = 1UL << 6,
    OutputAndReference = 1UL << 7,
    Utf8Results = 1UL << 8,
    ContainerResults = 1UL << 9,
    Structs = 1UL << 10,
    ByteBuffers = 1UL << 11,
    CallbackArguments = 1UL << 12,
    CorrelatedResults = 1UL << 13,
    BlueprintParentCalls = 1UL << 14,
    DirectScalarProperties = 1UL << 15,
}

[Flags]
public enum UnrealNativeCallFrameFlags : uint
{
    None = 0,
    BlueprintParent = 1U << 0,
}

/// <summary>
/// Fixed 48-byte value cell used by ABI v3. Variable-size payloads use
/// offsets into the caller-owned call-frame byte arena.
/// </summary>
[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealNativeValue
{
    public UnrealNativeValueKind Kind;
    public UnrealNativeValueFlags Flags;
    public ushort Reserved16;
    public uint Auxiliary;
    public ulong TypeId;
    public ulong Payload0;
    public ulong Payload1;
    public ulong Payload2;
    public ulong Payload3;
}

/// <summary>
/// Fixed 72-byte synchronous request/response frame used by ABI v3. All
/// pointers are borrowed only for the duration of the native call.
/// </summary>
[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealNativeCallFrame
{
    public nint Arguments;
    public uint ArgumentCount;
    public uint Flags;
    public nint Results;
    public uint ResultCapacity;
    // In/out: expected result descriptors on entry, produced cells on success.
    public uint ResultCount;
    public nint ByteBuffer;
    public uint ByteCapacity;
    // In/out arena cursor: input bytes occupied on entry, total bytes used on success.
    public uint ByteCount;
    public uint RequiredResultCapacity;
    public uint RequiredByteCapacity;
    public byte InvocationError;
    public byte HandleError;
    public UnrealNativeCallStatus Status;
    public byte Reserved8;
    public uint ErrorMessageOffset;
    public uint ErrorMessageLength;
    public uint Reserved32;
}

public static class UnrealNativeAbi
{
    public const uint Version = 3;
    public const int ValueSize = 48;
    public const int CallFrameSize = 72;
    public const int MaximumFixedArgumentCount = 4;
}
