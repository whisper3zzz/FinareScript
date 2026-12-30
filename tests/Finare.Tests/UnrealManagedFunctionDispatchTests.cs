using Finare;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealManagedFunctionDispatchTests
{
    [Fact]
    public unsafe void ScalarDispatchUsesCallFrameAbiWithoutReflectionInvokeOrBoxing()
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

        static unsafe T InvokeInstance<T>(
            UnrealWorldManagedEntryPoint.ManagedScriptInstance scriptInstance,
            string name,
            ReadOnlySpan<UnrealNativeValue> args)
        {
            Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
            fixed (UnrealNativeValue* argPtr = args)
            fixed (UnrealNativeValue* resPtr = results)
            {
                var frame = new UnrealNativeCallFrame
                {
                    Arguments = (nint)argPtr,
                    ArgumentCount = (uint)args.Length,
                    Results = (nint)resPtr,
                    ResultCapacity = 1,
                };
                scriptInstance.InvokeManagedFunction(name, (nint)(&frame));
                Assert.Equal(UnrealNativeCallStatus.Success, frame.Status);
                Assert.True(UnrealNativeValueCodec.TryDecode(
                    in results[0], ReadOnlySpan<byte>.Empty, 0, out T decoded));
                return decoded;
            }
        }

        Span<UnrealNativeValue> mixArgs = stackalloc UnrealNativeValue[4];
        int bytes = 0;
        Assert.True(UnrealNativeValueCodec.TryEncode(20, Span<byte>.Empty, ref bytes, out mixArgs[0], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(true, Span<byte>.Empty, ref bytes, out mixArgs[1], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode((byte)2, Span<byte>.Empty, ref bytes, out mixArgs[2], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(5L, Span<byte>.Empty, ref bytes, out mixArgs[3], out _));
        Assert.Equal(47L, InvokeInstance<long>(instance, nameof(ManagedFunctionDispatchScript.Mix), mixArgs));

        Span<UnrealNativeValue> floatArgs = stackalloc UnrealNativeValue[2];
        Assert.True(UnrealNativeValueCodec.TryEncode(2.5, Span<byte>.Empty, ref bytes, out floatArgs[0], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(4.0f, Span<byte>.Empty, ref bytes, out floatArgs[1], out _));
        Assert.Equal(10.0, InvokeInstance<double>(instance, nameof(ManagedFunctionDispatchScript.Multiply), floatArgs));

        Assert.True(InvokeInstance<bool>(instance, nameof(ManagedFunctionDispatchScript.AlwaysTrue), []));
        Assert.Equal(17, InvokeInstance<int>(instance, nameof(ManagedFunctionDispatchScript.BlueprintEventOnly), []));

        Span<UnrealNativeValue> inputArgs = stackalloc UnrealNativeValue[1];
        Assert.True(UnrealNativeValueCodec.TryEncode(2.5f, Span<byte>.Empty, ref bytes, out inputArgs[0], out _));
        fixed (UnrealNativeValue* argPtr = inputArgs)
        {
            var frame = new UnrealNativeCallFrame
            {
                Arguments = (nint)argPtr,
                ArgumentCount = 1,
            };
            instance.InvokeManagedFunction(nameof(ManagedFunctionDispatchScript.OnMove), (nint)(&frame));
            Assert.Equal(UnrealNativeCallStatus.Success, frame.Status);
            Assert.Equal(0U, frame.ResultCount);
        }

        Span<UnrealNativeValue> ifaceArgs = stackalloc UnrealNativeValue[1];
        Assert.True(UnrealNativeValueCodec.TryEncode(14, Span<byte>.Empty, ref bytes, out ifaceArgs[0], out _));
        Assert.Equal(42, InvokeInstance<int>(instance, nameof(ManagedFunctionDispatchScript.TransformManagedValue), ifaceArgs));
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

        Span<UnrealNativeValue> wrong = stackalloc UnrealNativeValue[2];
        int bytes = 0;
        Assert.True(UnrealNativeValueCodec.TryEncode(1, Span<byte>.Empty, ref bytes, out wrong[0], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(2, Span<byte>.Empty, ref bytes, out wrong[1], out _));
        Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
        fixed (UnrealNativeValue* argPtr = wrong)
        fixed (UnrealNativeValue* resPtr = results)
        {
            var frame = new UnrealNativeCallFrame
            {
                Arguments = (nint)argPtr,
                ArgumentCount = 2,
                Results = (nint)resPtr,
                ResultCapacity = 1,
            };
            ArgumentException? error = null;
            try
            {
                instance.InvokeManagedFunction(nameof(ManagedFunctionDispatchScript.Multiply), (nint)(&frame));
            }
            catch (ArgumentException exception)
            {
                error = exception;
            }
            Assert.NotNull(error);
        }
        Assert.Throws<MissingMethodException>(() =>
        {
            var emptyFrame = new UnrealNativeCallFrame();
            instance.InvokeManagedFunction(nameof(ManagedFunctionDispatchScript.OnTick), (nint)(&emptyFrame));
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
    public unsafe void DispatchesStaticStringHandleVectorAndInheritedFunctions()
    {
        UnrealManagedFunctionDispatcher library =
            UnrealManagedFunctionDispatcher.Create(
                typeof(ManagedFunctionLibrary),
                staticOnly: true);
        Span<UnrealNativeValue> arguments = stackalloc UnrealNativeValue[3];
        Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
        Span<byte> arena = stackalloc byte[1024];
        int inputBytes = 0;
        Assert.True(UnrealNativeValueCodec.TryEncode(
            UnrealObjectHandle.Create(3, 2),
            arena,
            ref inputBytes,
            out arguments[0],
            out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(
            new UnrealVector(1.5, 2.5, 3.5),
            arena,
            ref inputBytes,
            out arguments[1],
            out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(
            "bridge",
            arena,
            ref inputBytes,
            out arguments[2],
            out _));

        fixed (UnrealNativeValue* argumentPointer = arguments)
        fixed (UnrealNativeValue* resultPointer = results)
        fixed (byte* arenaPointer = arena)
        {
            var frame = new UnrealNativeCallFrame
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

            Assert.Equal(UnrealNativeCallStatus.Success, frame.Status);
            Assert.Equal(1U, frame.ResultCount);
            Assert.True(UnrealNativeValueCodec.TryDecode(
                in results[0],
                arena,
                checked((int)frame.ByteCount),
                out string description));
            Assert.Equal("bridge:3:1.5,2.5,3.5", description);
        }

        var inheritedTarget = new InheritedManagedFunctionScript();
        UnrealManagedFunctionDispatcher inherited =
            UnrealManagedFunctionDispatcher.Create(
                typeof(InheritedManagedFunctionScript),
                staticOnly: false);
        arguments = stackalloc UnrealNativeValue[1];
        results = stackalloc UnrealNativeValue[1];
        inputBytes = 0;
        Assert.True(UnrealNativeValueCodec.TryEncode(
            new UnrealVector(4.0, 5.0, 6.0),
            Span<byte>.Empty,
            ref inputBytes,
            out arguments[0],
            out _));
        fixed (UnrealNativeValue* argumentPointer = arguments)
        fixed (UnrealNativeValue* resultPointer = results)
        {
            var frame = new UnrealNativeCallFrame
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
            Assert.Equal(UnrealNativeCallStatus.Success, frame.Status);
            Assert.True(UnrealNativeValueCodec.TryDecode(
                in results[0],
                ReadOnlySpan<byte>.Empty,
                0,
                out UnrealVector offset));
            Assert.Equal(new UnrealVector(5.0, 7.0, 9.0), offset);
        }
    }

    [Fact]
    public unsafe void DispatchesStrongEnumAndRecursiveStructValues()
    {
        UnrealManagedFunctionDispatcher library =
            UnrealManagedFunctionDispatcher.Create(
                typeof(TypedManagedFunctionLibrary),
                staticOnly: true);
        var expected = new ManagedFunctionPayload(
            17,
            ManagedFunctionMode.Suspended,
            new UnrealVector(1.0, 2.0, 3.0));
        Span<UnrealNativeValue> arguments = stackalloc UnrealNativeValue[1];
        Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
        Span<byte> arena = stackalloc byte[2048];
        int inputBytes = 0;
        Assert.True(UnrealNativeValueCodec.TryEncode(
            expected,
            arena,
            ref inputBytes,
            out arguments[0],
            out UnrealNativeCapabilities required));
        Assert.True(required.HasFlag(UnrealNativeCapabilities.Enums));
        Assert.True(required.HasFlag(UnrealNativeCapabilities.Structs));

        fixed (UnrealNativeValue* argumentPointer = arguments)
        fixed (UnrealNativeValue* resultPointer = results)
        fixed (byte* arenaPointer = arena)
        {
            var frame = new UnrealNativeCallFrame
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

            Assert.Equal(UnrealNativeCallStatus.Success, frame.Status);
            Assert.True(UnrealNativeValueCodec.TryDecode(
                in results[0],
                arena,
                checked((int)frame.ByteCount),
                out ManagedFunctionPayload actual));
            Assert.Equal(expected, actual);
        }
    }

    [Fact]
    public unsafe void DispatchesCommonValuesAndMultipleOutRefResults()
    {
        UnrealManagedFunctionDispatcher library =
            UnrealManagedFunctionDispatcher.Create(
                typeof(DirectionManagedFunctionLibrary),
                staticOnly: true);
        Span<UnrealNativeValue> arguments = stackalloc UnrealNativeValue[4];
        Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[3];
        Span<byte> arena = stackalloc byte[2048];
        int inputBytes = 0;
        UnrealTransform transform = new(
            UnrealQuaternion.Identity,
            new UnrealVector(10.0, 20.0, 30.0),
            UnrealVector.One);
        Assert.True(UnrealNativeValueCodec.TryEncode(
            new UnrealName("Player"), arena, ref inputBytes, out arguments[0], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(
            new UnrealRotator(1.0, 2.0, 3.0), arena, ref inputBytes, out arguments[1], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(
            default(UnrealText), arena, ref inputBytes, out arguments[2], out _));
        Assert.True(UnrealNativeValueCodec.TryEncode(
            transform, arena, ref inputBytes, out arguments[3], out _));

        fixed (UnrealNativeValue* argumentPointer = arguments)
        fixed (UnrealNativeValue* resultPointer = results)
        fixed (byte* arenaPointer = arena)
        {
            var frame = new UnrealNativeCallFrame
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

            Assert.Equal(UnrealNativeCallStatus.Success, frame.Status);
            Assert.Equal(3U, frame.ResultCount);
            Assert.True(UnrealNativeValueCodec.TryDecode(
                in results[0], arena, checked((int)frame.ByteCount),
                out UnrealClassHandle classHandle));
            Assert.Equal(0x0000000200000003UL, classHandle.Value);
            Assert.True(UnrealNativeValueCodec.TryDecode(
                in results[1], arena, checked((int)frame.ByteCount),
                out UnrealRotator rotation));
            Assert.Equal(new UnrealRotator(11.0, 22.0, 33.0), rotation);
            Assert.True(UnrealNativeValueCodec.TryDecode(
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
