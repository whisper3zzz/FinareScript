using System.Runtime.InteropServices;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealNativeAbiTests
{
    [Fact]
    public void ValueLayoutMatchesNativeContract()
    {
        Assert.Equal(UnrealNativeAbi.ValueSize, Marshal.SizeOf<UnrealNativeValue>());
        Assert.Equal(0, OffsetOf<UnrealNativeValue>(nameof(UnrealNativeValue.Kind)));
        Assert.Equal(1, OffsetOf<UnrealNativeValue>(nameof(UnrealNativeValue.Flags)));
        Assert.Equal(4, OffsetOf<UnrealNativeValue>(nameof(UnrealNativeValue.Auxiliary)));
        Assert.Equal(8, OffsetOf<UnrealNativeValue>(nameof(UnrealNativeValue.TypeId)));
        Assert.Equal(16, OffsetOf<UnrealNativeValue>(nameof(UnrealNativeValue.Payload0)));
        Assert.Equal(40, OffsetOf<UnrealNativeValue>(nameof(UnrealNativeValue.Payload3)));
    }

    [Fact]
    public void CallFrameLayoutMatchesNativeContract()
    {
        Assert.Equal(UnrealNativeAbi.CallFrameSize, Marshal.SizeOf<UnrealNativeCallFrame>());
        Assert.Equal(0, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.Arguments)));
        Assert.Equal(16, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.Results)));
        Assert.Equal(32, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.ByteBuffer)));
        Assert.Equal(48, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.RequiredResultCapacity)));
        Assert.Equal(58, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.Status)));
        Assert.Equal(60, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.ErrorMessageOffset)));
        Assert.Equal(68, OffsetOf<UnrealNativeCallFrame>(nameof(UnrealNativeCallFrame.Reserved32)));
    }

    [Fact]
    public void StableEnumValuesAreAppendOnly()
    {
        Assert.Equal(0, (byte)UnrealNativeValueKind.Void);
        Assert.Equal(12, (byte)UnrealNativeValueKind.Enum);
        Assert.Equal(18, (byte)UnrealNativeValueKind.Vector3);
        Assert.Equal(24, (byte)UnrealNativeValueKind.Map);
        Assert.Equal(5, (byte)UnrealNativeCallStatus.TransportUnavailable);
    }

    [Fact]
    public void SoftHandlesRoundTripAsUtf8AssetPathsWithoutAbiExpansion()
    {
        Span<byte> arena = stackalloc byte[256];
        int byteCount = 0;
        var softObject = new UnrealSoftObjectHandle("/Game/Items/BP_Item.BP_Item");
        Assert.True(UnrealNativeValueCodec.TryEncode(
            softObject,
            arena,
            ref byteCount,
            out UnrealNativeValue encodedObject,
            out UnrealNativeCapabilities objectCapability));
        Assert.Equal(UnrealNativeValueKind.String, encodedObject.Kind);
        Assert.Equal(UnrealNativeCapabilities.Utf8Text, objectCapability);
        Assert.True(UnrealNativeValueCodec.TryDecode(
            encodedObject,
            arena,
            byteCount,
            out UnrealSoftObjectHandle decodedObject));
        Assert.Equal(softObject, decodedObject);

        int classByteCount = 0;
        var softClass = new UnrealSoftClassHandle("/Game/Pawns/BP_Pawn.BP_Pawn_C");
        Assert.True(UnrealNativeValueCodec.TryEncode(
            softClass,
            arena,
            ref classByteCount,
            out UnrealNativeValue encodedClass,
            out _));
        Assert.True(UnrealNativeValueCodec.TryDecode(
            encodedClass,
            arena,
            classByteCount,
            out UnrealSoftClassHandle decodedClass));
        Assert.Equal(softClass, decodedClass);
    }

    private static int OffsetOf<T>(string fieldName)
        where T : struct => Marshal.OffsetOf<T>(fieldName).ToInt32();
}
