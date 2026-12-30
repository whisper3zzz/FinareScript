using System.Runtime.InteropServices;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealNativeEventAbiTests
{
    [Fact]
    public void EventFrameLayoutMatchesNativeContract()
    {
        Assert.Equal(
            UnrealNativeEventAbi.FrameSize,
            Marshal.SizeOf<UnrealNativeEventFrame>());
        Assert.Equal(0, OffsetOf<UnrealNativeEventFrame>(nameof(UnrealNativeEventFrame.AbiVersion)));
        Assert.Equal(8, OffsetOf<UnrealNativeEventFrame>(nameof(UnrealNativeEventFrame.SubscriptionId)));
        Assert.Equal(32, OffsetOf<UnrealNativeEventFrame>(nameof(UnrealNativeEventFrame.Arguments)));
        Assert.Equal(48, OffsetOf<UnrealNativeEventFrame>(nameof(UnrealNativeEventFrame.ByteBuffer)));
        Assert.Equal(60, OffsetOf<UnrealNativeEventFrame>(nameof(UnrealNativeEventFrame.Reserved2)));
    }

    [Fact]
    public void EventTransportTableLayoutMatchesNativeContract()
    {
        Assert.Equal(
            UnrealNativeEventAbi.TransportTableSize,
            Marshal.SizeOf<UnrealNativeEventTransportTable>());
        Assert.Equal(0, OffsetOf<UnrealNativeEventTransportTable>(nameof(UnrealNativeEventTransportTable.AbiVersion)));
        Assert.Equal(16, OffsetOf<UnrealNativeEventTransportTable>(nameof(UnrealNativeEventTransportTable.RetainContext)));
        Assert.Equal(32, OffsetOf<UnrealNativeEventTransportTable>(nameof(UnrealNativeEventTransportTable.Subscribe)));
        Assert.Equal(40, OffsetOf<UnrealNativeEventTransportTable>(nameof(UnrealNativeEventTransportTable.Unsubscribe)));
    }

    private static int OffsetOf<T>(string fieldName)
        where T : struct => Marshal.OffsetOf<T>(fieldName).ToInt32();
}
