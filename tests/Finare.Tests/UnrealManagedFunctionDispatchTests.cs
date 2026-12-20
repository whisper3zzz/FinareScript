using Finare;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealManagedFunctionDispatchTests
{
    [Fact]
    public unsafe void ScalarDispatchUsesCallFrameAbiV2WithoutReflectionInvokeOrBoxing()
    {
        var transport = new FunctionTransport();
        var bridge = new NativeUnrealInvocationBridge(transport, worldHostId: 71);
        UnrealObjectHandle handle = UnrealObjectHandle.Create(1, 1);
        using var instance = UnrealWorldManagedEntryPoint.ManagedScriptInstance.Create(
            worldId: 71,
            instanceId: 91,
            bridge,
            handle,
            handle,
            typeof(ManagedFunctionDispatchScript).Assembly.Location,
            typeof(ManagedFunctionDispatchScript).FullName!);
        instance.Start();

        static unsafe T InvokeInstanceV2<T>(
            UnrealWorldManagedEntryPoint.ManagedScriptInstance scriptInstance,
            string name,
            ReadOnlySpan<UnrealNativeValueV3> args)
        {
            Span<UnrealNativeValueV3> results = stackalloc UnrealNativeValueV3[1];
            fixed (UnrealNativeValueV3* argPtr = args)
            fixed (UnrealNativeValueV3* resPtr = results)
            {
                var frame = new UnrealNativeCallFrameV3
                {
                    Arguments = (nint)argPtr,
                    ArgumentCount = (uint)args.Length,
                    Results = (nint)resPtr,
                    ResultCapacity = 1,
                };
                scriptInstance.InvokeFunctionV2(name, (nint)(&frame));
                Assert.Equal(UnrealNativeCallStatusV3.Success, frame.Status);
                Assert.True(UnrealNativeValueCodecV3.TryDecode(
                    in results[0], ReadOnlySpan<byte>.Empty, 0, out T decoded));
                return decoded;
            }
        }

        Span<UnrealNativeValueV3> mixArgs = stackalloc UnrealNativeValueV3[4];
        int bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(20, Span<byte>.Empty, ref bytes, out mixArgs[0], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(true, Span<byte>.Empty, ref bytes, out mixArgs[1], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode((byte)2, Span<byte>.Empty, ref bytes, out mixArgs[2], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(5L, Span<byte>.Empty, ref bytes, out mixArgs[3], out _));
        Assert.Equal(47L, InvokeInstanceV2<long>(instance, nameof(ManagedFunctionDispatchScript.Mix), mixArgs));

        Span<UnrealNativeValueV3> floatArgs = stackalloc UnrealNativeValueV3[2];
        Assert.True(UnrealNativeValueCodecV3.TryEncode(2.5, Span<byte>.Empty, ref bytes, out floatArgs[0], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(4.0f, Span<byte>.Empty, ref bytes, out floatArgs[1], out _));
        Assert.Equal(10.0, InvokeInstanceV2<double>(instance, nameof(ManagedFunctionDispatchScript.Multiply), floatArgs));

        Assert.True(InvokeInstanceV2<bool>(instance, nameof(ManagedFunctionDispatchScript.AlwaysTrue), []));
        Assert.Equal(17, InvokeInstanceV2<int>(instance, nameof(ManagedFunctionDispatchScript.BlueprintEventOnly), []));

        Span<UnrealNativeValueV3> inputArgs = stackalloc UnrealNativeValueV3[1];
        Assert.True(UnrealNativeValueCodecV3.TryEncode(2.5f, Span<byte>.Empty, ref bytes, out inputArgs[0], out _));
        fixed (UnrealNativeValueV3* argPtr = inputArgs)
        {
            var frame = new UnrealNativeCallFrameV3
            {
                Arguments = (nint)argPtr,
                ArgumentCount = 1,
            };
            instance.InvokeFunctionV2(nameof(ManagedFunctionDispatchScript.OnMove), (nint)(&frame));
            Assert.Equal(UnrealNativeCallStatusV3.Success, frame.Status);
            Assert.Equal(0U, frame.ResultCount);
        }

        Span<UnrealNativeValueV3> ifaceArgs = stackalloc UnrealNativeValueV3[1];
        Assert.True(UnrealNativeValueCodecV3.TryEncode(14, Span<byte>.Empty, ref bytes, out ifaceArgs[0], out _));
        Assert.Equal(42, InvokeInstanceV2<int>(instance, nameof(ManagedFunctionDispatchScript.TransformManagedValue), ifaceArgs));
    }

    [Fact]
    public unsafe void DispatchRejectsWrongAbiAndNonCallableVisualMethods()
    {
        var bridge = new NativeUnrealInvocationBridge(
            new FunctionTransport(),
            worldHostId: 72);
        UnrealObjectHandle handle = UnrealObjectHandle.Create(1, 1);
        using var instance = UnrealWorldManagedEntryPoint.ManagedScriptInstance.Create(
            worldId: 72,
            instanceId: 92,
            bridge,
            handle,
            handle,
            typeof(ManagedFunctionDispatchScript).Assembly.Location,
            typeof(ManagedFunctionDispatchScript).FullName!);
        instance.Start();

        Span<UnrealNativeValueV3> wrong = stackalloc UnrealNativeValueV3[2];
        int bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(1, Span<byte>.Empty, ref bytes, out wrong[0], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(2, Span<byte>.Empty, ref bytes, out wrong[1], out _));
        Span<UnrealNativeValueV3> results = stackalloc UnrealNativeValueV3[1];
        fixed (UnrealNativeValueV3* argPtr = wrong)
        fixed (UnrealNativeValueV3* resPtr = results)
        {
            var frame = new UnrealNativeCallFrameV3
            {
                Arguments = (nint)argPtr,
                ArgumentCount = 2,
                Results = (nint)resPtr,
                ResultCapacity = 1,
            };
            ArgumentException? error = null;
            try
            {
                instance.InvokeFunctionV2(nameof(ManagedFunctionDispatchScript.Multiply), (nint)(&frame));
            }
            catch (ArgumentException exception)
            {
                error = exception;
            }
            Assert.NotNull(error);
        }
        Assert.Throws<MissingMethodException>(() =>
        {
            var emptyFrame = new UnrealNativeCallFrameV3();
            instance.InvokeFunctionV2(nameof(ManagedFunctionDispatchScript.OnTick), (nint)(&emptyFrame));
        });
    }

    [Fact]
    public void CallableOverloadsFailBeforeManagedLifecycleStarts()
    {
        var bridge = new NativeUnrealInvocationBridge(
            new FunctionTransport(),
            worldHostId: 73);
        UnrealObjectHandle handle = UnrealObjectHandle.Create(1, 1);

        InvalidOperationException error = Assert.Throws<InvalidOperationException>(() =>
            UnrealWorldManagedEntryPoint.ManagedScriptInstance.Create(
                worldId: 73,
                instanceId: 93,
                bridge,
                handle,
                handle,
                typeof(OverloadedManagedFunctionScript).Assembly.Location,
                typeof(OverloadedManagedFunctionScript).FullName!));

        Assert.Contains("cannot overload", error.Message, StringComparison.Ordinal);
    }

    [Fact]
    public unsafe void V2DispatchesStaticStringHandleVectorAndInheritedFunctions()
    {
        UnrealManagedFunctionDispatcherV2 library =
            UnrealManagedFunctionDispatcherV2.Create(
                typeof(ManagedFunctionLibrary),
                staticOnly: true);
        Span<UnrealNativeValueV3> arguments = stackalloc UnrealNativeValueV3[3];
        Span<UnrealNativeValueV3> results = stackalloc UnrealNativeValueV3[1];
        Span<byte> arena = stackalloc byte[1024];
        int inputBytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            UnrealObjectHandle.Create(3, 2),
            arena,
            ref inputBytes,
            out arguments[0],
            out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            new UnrealVector(1.5, 2.5, 3.5),
            arena,
            ref inputBytes,
            out arguments[1],
            out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            "bridge",
            arena,
            ref inputBytes,
            out arguments[2],
            out _));

        fixed (UnrealNativeValueV3* argumentPointer = arguments)
        fixed (UnrealNativeValueV3* resultPointer = results)
        fixed (byte* arenaPointer = arena)
        {
            var frame = new UnrealNativeCallFrameV3
            {
                Arguments = (nint)argumentPointer,
                ArgumentCount = (uint)arguments.Length,
                Results = (nint)resultPointer,
                ResultCapacity = (uint)results.Length,
                ByteBuffer = (nint)arenaPointer,
                ByteCapacity = (uint)arena.Length,
                ByteCount = (uint)inputBytes,
            };
            library.Invoke(
                target: null,
                nameof(ManagedFunctionLibrary.Describe),
                (nint)(&frame));

            Assert.Equal(UnrealNativeCallStatusV3.Success, frame.Status);
            Assert.Equal(1U, frame.ResultCount);
            Assert.True(UnrealNativeValueCodecV3.TryDecode(
                in results[0],
                arena,
                checked((int)frame.ByteCount),
                out string description));
            Assert.Equal("bridge:3:1.5,2.5,3.5", description);
        }

        var inheritedTarget = new InheritedManagedFunctionScript();
        UnrealManagedFunctionDispatcherV2 inherited =
            UnrealManagedFunctionDispatcherV2.Create(
                typeof(InheritedManagedFunctionScript),
                staticOnly: false);
        arguments = stackalloc UnrealNativeValueV3[1];
        results = stackalloc UnrealNativeValueV3[1];
        inputBytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            new UnrealVector(4.0, 5.0, 6.0),
            Span<byte>.Empty,
            ref inputBytes,
            out arguments[0],
            out _));
        fixed (UnrealNativeValueV3* argumentPointer = arguments)
        fixed (UnrealNativeValueV3* resultPointer = results)
        {
            var frame = new UnrealNativeCallFrameV3
            {
                Arguments = (nint)argumentPointer,
                ArgumentCount = 1,
                Results = (nint)resultPointer,
                ResultCapacity = 1,
            };
            inherited.Invoke(
                inheritedTarget,
                nameof(InheritedManagedFunctionBase.Offset),
                (nint)(&frame));
            Assert.Equal(UnrealNativeCallStatusV3.Success, frame.Status);
            Assert.True(UnrealNativeValueCodecV3.TryDecode(
                in results[0],
                ReadOnlySpan<byte>.Empty,
                0,
                out UnrealVector offset));
            Assert.Equal(new UnrealVector(5.0, 7.0, 9.0), offset);
        }
    }

    [Fact]
    public unsafe void V2DispatchesStrongEnumAndRecursiveStructValues()
    {
        UnrealManagedFunctionDispatcherV2 library =
            UnrealManagedFunctionDispatcherV2.Create(
                typeof(TypedManagedFunctionLibrary),
                staticOnly: true);
        var expected = new ManagedFunctionPayload(
            17,
            ManagedFunctionMode.Suspended,
            new UnrealVector(1.0, 2.0, 3.0));
        Span<UnrealNativeValueV3> arguments = stackalloc UnrealNativeValueV3[1];
        Span<UnrealNativeValueV3> results = stackalloc UnrealNativeValueV3[1];
        Span<byte> arena = stackalloc byte[2048];
        int inputBytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            expected,
            arena,
            ref inputBytes,
            out arguments[0],
            out UnrealNativeCapabilitiesV3 required));
        Assert.True(required.HasFlag(UnrealNativeCapabilitiesV3.Enums));
        Assert.True(required.HasFlag(UnrealNativeCapabilitiesV3.Structs));

        fixed (UnrealNativeValueV3* argumentPointer = arguments)
        fixed (UnrealNativeValueV3* resultPointer = results)
        fixed (byte* arenaPointer = arena)
        {
            var frame = new UnrealNativeCallFrameV3
            {
                Arguments = (nint)argumentPointer,
                ArgumentCount = 1,
                Results = (nint)resultPointer,
                ResultCapacity = 1,
                ByteBuffer = (nint)arenaPointer,
                ByteCapacity = (uint)arena.Length,
                ByteCount = (uint)inputBytes,
            };
            library.Invoke(null, nameof(TypedManagedFunctionLibrary.Echo), (nint)(&frame));

            Assert.Equal(UnrealNativeCallStatusV3.Success, frame.Status);
            Assert.True(UnrealNativeValueCodecV3.TryDecode(
                in results[0],
                arena,
                checked((int)frame.ByteCount),
                out ManagedFunctionPayload actual));
            Assert.Equal(expected, actual);
        }
    }

    [Fact]
    public unsafe void V2DispatchesCommonValuesAndMultipleOutRefResults()
    {
        UnrealManagedFunctionDispatcherV2 library =
            UnrealManagedFunctionDispatcherV2.Create(
                typeof(DirectionManagedFunctionLibrary),
                staticOnly: true);
        Span<UnrealNativeValueV3> arguments = stackalloc UnrealNativeValueV3[4];
        Span<UnrealNativeValueV3> results = stackalloc UnrealNativeValueV3[3];
        Span<byte> arena = stackalloc byte[2048];
        int inputBytes = 0;
        UnrealTransform transform = new(
            UnrealQuaternion.Identity,
            new UnrealVector(10.0, 20.0, 30.0),
            UnrealVector.One);
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            new UnrealName("Player"), arena, ref inputBytes, out arguments[0], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            new UnrealRotator(1.0, 2.0, 3.0), arena, ref inputBytes, out arguments[1], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            default(UnrealText), arena, ref inputBytes, out arguments[2], out _));
        Assert.True(UnrealNativeValueCodecV3.TryEncode(
            transform, arena, ref inputBytes, out arguments[3], out _));

        fixed (UnrealNativeValueV3* argumentPointer = arguments)
        fixed (UnrealNativeValueV3* resultPointer = results)
        fixed (byte* arenaPointer = arena)
        {
            var frame = new UnrealNativeCallFrameV3
            {
                Arguments = (nint)argumentPointer,
                ArgumentCount = (uint)arguments.Length,
                Results = (nint)resultPointer,
                ResultCapacity = (uint)results.Length,
                ByteBuffer = (nint)arenaPointer,
                ByteCapacity = (uint)arena.Length,
                ByteCount = (uint)inputBytes,
            };
            library.Invoke(
                null,
                nameof(DirectionManagedFunctionLibrary.Resolve),
                (nint)(&frame));

            Assert.Equal(UnrealNativeCallStatusV3.Success, frame.Status);
            Assert.Equal(3U, frame.ResultCount);
            Assert.True(UnrealNativeValueCodecV3.TryDecode(
                in results[0], arena, checked((int)frame.ByteCount),
                out UnrealClassHandle classHandle));
            Assert.Equal(0x0000000200000003UL, classHandle.Value);
            Assert.True(UnrealNativeValueCodecV3.TryDecode(
                in results[1], arena, checked((int)frame.ByteCount),
                out UnrealRotator rotation));
            Assert.Equal(new UnrealRotator(11.0, 22.0, 33.0), rotation);
            Assert.True(UnrealNativeValueCodecV3.TryDecode(
                in results[2], arena, checked((int)frame.ByteCount),
                out UnrealText label));
            Assert.Equal("Player:10", label.Value);
        }
    }

    private sealed class FunctionTransport : IUnrealNativeInvocationTransport
    {
        public UnrealInvocationResponse ReadProperty(
            UnrealObjectHandle target,
            string propertyPath) => UnrealInvocationResponse.Failed(
                UnrealInvocationError.PropertyNotFound,
                propertyPath);

        public UnrealInvocationResponse WriteProperty(
            UnrealObjectHandle target,
            string propertyPath,
            UnrealInvocationValue value) =>
            UnrealInvocationResponse.Succeeded(UnrealInvocationValue.Void);

        public UnrealInvocationResponse Invoke(
            UnrealObjectHandle target,
            string functionPath,
            IReadOnlyList<UnrealInvocationValue> arguments) =>
            UnrealInvocationResponse.Failed(
                UnrealInvocationError.FunctionNotFound,
                functionPath);
    }
}

public sealed class ManagedFunctionDispatchScript : IUnrealManagedScript
{
    [Visual]
    public long Mix(int value, bool doubleValue, byte increment, long bias) =>
        (doubleValue ? value * 2L : value) + increment + bias;

    [Visual]
    public double Multiply(double left, float right) => left * right;

    [Visual]
    public bool AlwaysTrue() => true;

    [UnrealBlueprintEvent]
    public int BlueprintEventOnly() => 17;

    [UnrealInputAction(
        "/Script/FinareRuntime.FinareInputActionFixture",
        ValueType = UnrealInputValueType.Axis1D)]
    public void OnMove(float value)
    {
        if (value != 2.5f)
        {
            throw new InvalidOperationException("Enhanced Input value did not reach managed dispatch.");
        }
    }

    [UnrealInterfaceFunction(
        "/Script/FinareRuntime.FinareInteropContract",
        "TransformManagedValue")]
    public int TransformManagedValue(int value) => value * 3;

    [Visual]
    public string UnsupportedString(string value) => value;

    public void OnStart(UnrealScriptContext context)
    {
    }

    public void OnTick(float deltaSeconds)
    {
    }

    public void OnStop()
    {
    }
}

public sealed class OverloadedManagedFunctionScript : IUnrealManagedScript
{
    [Visual]
    public int Resolve(int value) => value;

    [Visual]
    public float Resolve(float value) => value;

    public void OnStart(UnrealScriptContext context)
    {
    }

    public void OnTick(float deltaSeconds)
    {
    }

    public void OnStop()
    {
    }
}

public static class ManagedFunctionLibrary
{
    [Visual]
    public static string Describe(
        UnrealObjectHandle handle,
        UnrealVector vector,
        string label) =>
        $"{label}:{handle.SlotIndex}:{vector.X:0.0},{vector.Y:0.0},{vector.Z:0.0}";
}

[UnrealEnum("/Script/FixtureRuntime.EManagedFunctionMode", "EManagedFunctionMode")]
[UnrealValue]
public readonly record struct ManagedFunctionMode(long Value) : IUnrealEnumValue
{
    public static ManagedFunctionMode Suspended { get; } = new(2);
}

[UnrealStruct("/Script/FixtureRuntime.ManagedFunctionPayload", "FManagedFunctionPayload")]
[UnrealValue]
public readonly record struct ManagedFunctionPayload(
    [property: UnrealStructField(0, "Count")] int Count,
    [property: UnrealStructField(1, "Mode")] ManagedFunctionMode Mode,
    [property: UnrealStructField(2, "Location")] UnrealVector Location);

public static class TypedManagedFunctionLibrary
{
    [Visual]
    public static ManagedFunctionPayload Echo(ManagedFunctionPayload value) => value;
}

public static class DirectionManagedFunctionLibrary
{
    [Visual]
    public static UnrealClassHandle Resolve(
        UnrealName name,
        ref UnrealRotator rotation,
        out UnrealText label,
        UnrealTransform transform)
    {
        rotation = new UnrealRotator(
            rotation.Pitch + transform.Translation.X,
            rotation.Yaw + transform.Translation.Y,
            rotation.Roll + transform.Translation.Z);
        label = new UnrealText($"{name.Value}:{transform.Translation.X:0}");
        return new UnrealClassHandle(0x0000000200000003UL);
    }
}

public abstract class InheritedManagedFunctionBase : IUnrealManagedScript
{
    [Visual]
    public UnrealVector Offset(UnrealVector value) =>
        new(value.X + 1.0, value.Y + 2.0, value.Z + 3.0);

    public void OnStart(UnrealScriptContext context)
    {
    }

    public void OnTick(float deltaSeconds)
    {
    }

    public void OnStop()
    {
    }
}

public sealed class InheritedManagedFunctionScript : InheritedManagedFunctionBase
{
}
