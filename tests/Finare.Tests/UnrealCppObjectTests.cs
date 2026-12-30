using System.Text;
using Finare.Unreal;
using Xunit;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealCppObjectTests
{
    private const string TypePath = "/Cpp/Tests/Widget";
    private const string BaseTypePath = "/Cpp/Tests/BaseWidget";

    private sealed class FakeNativeObjectTransport : IUnrealNativeObjectTransport
    {
        public ulong LastScope;
        public ulong LastTarget;
        public ulong LastMemberId;
        public List<UnrealNativeValue> LastArgs = [];
        public byte[] LastTextInput = [];
        public int ReleaseCount;
        public int CloseCount;
        public bool MemoryBorrowed;
        public bool SupportsNativeObjects => true;
        public bool SupportsNativeObjectArguments => true;
        public bool SupportsNativeObjectText => true;
        public uint NativeObjectTextMaxInputBytes => 1024 * 1024;
        public uint NativeObjectTextMaxOutputBytes => 1024 * 1024;

        public UnrealNativeValue NextValue;
        public UnrealNativeObjectHandle NextHandle;
        public byte[] NextTextBytes = [];
        private readonly float[] _buffer = [1f, 2f, 3f];
        private ulong _nextToken = 10;

        public UnrealNativeObjectStatus OpenNativeObjectScope(out ulong scope)
        {
            scope = 42;
            return UnrealNativeObjectStatus.Success;
        }

        public UnrealNativeObjectStatus CloseNativeObjectScope(ulong scope)
        {
            CloseCount++;
            return UnrealNativeObjectStatus.Success;
        }

        public UnrealNativeObjectStatus ReleaseNativeObject(ulong scope, UnrealNativeObjectHandle handle)
        {
            ReleaseCount++;
            return UnrealNativeObjectStatus.Success;
        }

        public UnrealNativeObjectStatus InvokeNativeObject(
            ulong scope,
            UnrealNativeObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValue> arguments,
            out UnrealNativeObjectCallResult result)
        {
            LastScope = scope;
            LastTarget = target.Value;
            LastMemberId = memberId;
            LastArgs = arguments.ToArray().ToList();
            result = new UnrealNativeObjectCallResult(NextValue, NextHandle);
            return UnrealNativeObjectStatus.Success;
        }

        public UnrealNativeObjectStatus BeginNativeObjectText(
            ulong scope,
            UnrealNativeObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValue> arguments,
            ReadOnlySpan<byte> input,
            out ulong token,
            out uint requiredBytes)
        {
            LastScope = scope;
            LastTarget = target.Value;
            LastMemberId = memberId;
            LastArgs = arguments.ToArray().ToList();
            LastTextInput = input.ToArray();
            token = _nextToken++;
            requiredBytes = (uint)NextTextBytes.Length;
            return UnrealNativeObjectStatus.Success;
        }

        public UnrealNativeObjectStatus ReadNativeObjectText(
            ulong scope,
            ulong token,
            Span<byte> output,
            out uint requiredBytes,
            out UnrealNativeObjectCallResult result)
        {
            requiredBytes = (uint)NextTextBytes.Length;
            if (output.Length < NextTextBytes.Length)
            {
                result = default;
                return UnrealNativeObjectStatus.TextBufferTooSmall;
            }
            NextTextBytes.CopyTo(output);
            result = new UnrealNativeObjectCallResult(NextValue, NextHandle);
            return UnrealNativeObjectStatus.Success;
        }

        public UnrealNativeObjectStatus DiscardNativeObjectText(ulong scope, ulong token) =>
            UnrealNativeObjectStatus.Success;

        public void BorrowNativeObjectMemory<T>(
            ulong scope,
            UnrealNativeObjectHandle target,
            ulong member,
            bool write,
            UnrealSpanAction<T> action) where T : unmanaged
        {
            LastScope = scope;
            LastTarget = target.Value;
            LastMemberId = member;
            MemoryBorrowed = true;
            if (typeof(T) == typeof(float))
            {
                Span<float> span = _buffer.AsSpan();
                action(System.Runtime.InteropServices.MemoryMarshal.Cast<float, T>(span));
            }
        }
    }

    [Fact]
    public void CreatePropertyMethodMemoryTextStaticAndDisposeUseCanonicalMemberIds()
    {
        var transport = new FakeNativeObjectTransport();
        using var scope = new UnrealNativeObjectScope(transport);

        // Constructor
        transport.NextHandle = new UnrealNativeObjectHandle(100);
        using var obj = UnrealCppObject.Create(scope, TypePath, 7);
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:#ctor"), transport.LastMemberId);
        Assert.Equal(100UL, obj.Handle.Value);
        Assert.Single(transport.LastArgs);
        Assert.Equal(7, UnrealNativeObjectValues.Decode<int>(transport.LastArgs[0]));

        // Fixed property Get/Set
        transport.NextValue = UnrealNativeObjectValues.Encode(99);
        Assert.Equal(99, obj.Get<int>("Count"));
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Count#get"), transport.LastMemberId);

        obj.Set("Count", 123);
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Count#set"), transport.LastMemberId);
        Assert.Equal(123, UnrealNativeObjectValues.Decode<int>(transport.LastArgs[0]));

        // Text property GetText/SetText
        byte[] hello = Encoding.UTF8.GetBytes("hello-cpp");
        transport.NextTextBytes = hello;
        transport.NextValue = new UnrealNativeValue
        {
            Kind = UnrealNativeValueKind.String,
            Flags = UnrealNativeValueFlags.ArenaBacked,
            Payload0 = 0,
            Payload1 = (ulong)hello.Length,
        };
        Assert.Equal("hello-cpp", obj.GetText("Label"));
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Label#get"), transport.LastMemberId);

        transport.NextTextBytes = [];
        transport.NextValue = default;
        obj.SetText("Label", "updated");
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Label#set"), transport.LastMemberId);
        Assert.Equal("updated", Encoding.UTF8.GetString(transport.LastTextInput));

        // Memory borrow
        float sum = 0f;
        obj.BorrowMemory<float>("Samples", write: false, span =>
        {
            foreach (float v in span) sum += v;
        });
        Assert.True(transport.MemoryBorrowed);
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Samples#memory"), transport.LastMemberId);
        Assert.Equal(6f, sum);

        // Method call
        transport.NextValue = UnrealNativeObjectValues.Encode(15);
        Assert.Equal(15, obj.Call<int, int, int>("Add", 6, 9));
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Add"), transport.LastMemberId);
        Assert.Equal(100UL, transport.LastTarget);

        // Static call uses target 0
        transport.NextValue = UnrealNativeObjectValues.Encode(42);
        Assert.Equal(42, UnrealCppObject.CallStatic<int, int>(scope, TypePath, "Double", 21));
        Assert.Equal(0UL, transport.LastTarget);
        Assert.Equal(UnrealMemberId.FromPath($"{TypePath}:Double"), transport.LastMemberId);

        // Base-class object argument encoding
        UnrealNativeValue asBase = obj.EncodeAsBase(scope, BaseTypePath);
        Assert.Equal(UnrealNativeValueKind.NativeObject, asBase.Kind);
        Assert.Equal(UnrealMemberId.FromPath(BaseTypePath), asBase.TypeId);
        Assert.Equal(100UL, asBase.Payload0);

        // Owned child return
        transport.NextHandle = new UnrealNativeObjectHandle(200);
        using (UnrealCppObject child = obj.CallOwned("CreateChild", TypePath))
        {
            Assert.Equal(200UL, child.Handle.Value);
        }
        Assert.Equal(1, transport.ReleaseCount);
    }
}
