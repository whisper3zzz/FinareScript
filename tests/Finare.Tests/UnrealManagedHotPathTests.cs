using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed unsafe class UnrealManagedHotPathTests
{
    private static readonly object StateGate = new();
    private static int _retainCount;
    private static int _releaseCount;
    private static int _byIdCount;
    private static int _directReadCount;
    private static int _directWriteCount;
    private static int _correlatedInvokeCount;
    private static int _correlatedReleaseCount;
    private static byte _directReadHandled;
    private static byte _directWriteHandled;
    private static int _scalarValue;
    private static int _correlatedStringCalls;
    private static ManualResetEventSlim? _inFlightEntered;
    private static ManualResetEventSlim? _allowInFlightExit;

    [Fact]
    public void DirectScalarPropertiesHitBypassesByIdAndMissFallsBack()
    {
        var mock = new DirectScalarMockTransport { ReadHandled = true, WriteHandled = true, Value = 1234 };
        var bridge = new NativeUnrealInvocationBridge(mock);
        var target = UnrealObjectHandle.Create(11, 1);

        Assert.Equal(1234, bridge.ReadProperty<int>(target, 0xA1UL, "/Script/Test.Obj:Score"));
        Assert.Equal(1, mock.DirectReadCount);
        Assert.Equal(0, mock.ByIdCount);
        Assert.Equal(1, bridge.CallFrameInvocationCount);

        bridge.WriteProperty(target, 0xA1UL, "/Script/Test.Obj:Score", 5678);
        Assert.Equal(1, mock.DirectWriteCount);
        Assert.Equal(0, mock.ByIdCount);
        Assert.Equal(5678, mock.Value);
        Assert.Equal(2, bridge.CallFrameInvocationCount);

        // Miss on both read and write seamlessly falls back to ExecuteById.
        mock.ReadHandled = false;
        mock.WriteHandled = false;
        Assert.Equal(5678, bridge.ReadProperty<int>(target, 0xA1UL, "/Script/Test.Obj:Score"));
        Assert.Equal(2, mock.DirectReadCount);
        Assert.Equal(1, mock.ByIdCount);

        bridge.WriteProperty(target, 0xA1UL, "/Script/Test.Obj:Score", 9999);
        Assert.Equal(2, mock.DirectWriteCount);
        Assert.Equal(2, mock.ByIdCount);
        Assert.Equal(9999, mock.Value);

        // Verify ABI gating on InProcessUnrealNativeInvocationTransport without invoking
        // a managed [UnmanagedCallersOnly] stub through SuppressGCTransition.
        lock (StateGate)
        {
            ResetCounters();
            UnrealDispatchApi enabled = CreateDispatchApi(
                UnrealNativeCapabilities.FixedScalars | UnrealNativeCapabilities.DirectScalarProperties,
                includeDirectScalar: true,
                includeCorrelated: false);
            UnrealHostApi enabledHost = CreateHostApi(&enabled);
            using (var t = new InProcessUnrealNativeInvocationTransport((nint)0x2010, (nint)(&enabledHost)))
            {
                Assert.True(((IUnrealNativeScalarPropertyTransport)t).SupportsDirectScalarProperties);
            }

            UnrealDispatchApi noCap = CreateDispatchApi(
                UnrealNativeCapabilities.FixedScalars,
                includeDirectScalar: true,
                includeCorrelated: false);
            UnrealHostApi noCapHost = CreateHostApi(&noCap);
            using (var t = new InProcessUnrealNativeInvocationTransport((nint)0x2011, (nint)(&noCapHost)))
            {
                Assert.False(((IUnrealNativeScalarPropertyTransport)t).SupportsDirectScalarProperties);
            }

            UnrealDispatchApi nullPtrs = CreateDispatchApi(
                UnrealNativeCapabilities.FixedScalars | UnrealNativeCapabilities.DirectScalarProperties,
                includeDirectScalar: false,
                includeCorrelated: false);
            UnrealHostApi nullPtrsHost = CreateHostApi(&nullPtrs);
            using (var t = new InProcessUnrealNativeInvocationTransport((nint)0x2012, (nint)(&nullPtrsHost)))
            {
                Assert.False(((IUnrealNativeScalarPropertyTransport)t).SupportsDirectScalarProperties);
            }
        }
    }

    [Fact]
    public void Legacy120ByteDispatchTableRemainsCompatibleWithoutDirectScalarPointers()
    {
        lock (StateGate)
        {
            ResetCounters();
            _scalarValue = 77;

            UnrealDispatchApi full = CreateDispatchApi(
                UnrealNativeCapabilities.FixedScalars,
                includeDirectScalar: false,
                includeCorrelated: false);
            full.StructSize = 120;
            byte* legacyBuffer = stackalloc byte[120];
            new ReadOnlySpan<byte>(&full, 120).CopyTo(new Span<byte>(legacyBuffer, 120));

            UnrealHostApi hostApi = new()
            {
                AbiVersion = UnrealHostAbi.Version,
                StructSize = (uint)UnrealHostAbi.HostApiSize,
                Capabilities = UnrealHostCapabilities.Dispatch,
                RetainContext = (nint)(delegate* unmanaged[Cdecl]<nint, byte>)&StubRetain,
                ReleaseContext = (nint)(delegate* unmanaged[Cdecl]<nint, void>)&StubRelease,
                Dispatch = (nint)legacyBuffer,
            };

            using var transport = new InProcessUnrealNativeInvocationTransport((nint)0x2002, (nint)(&hostApi));
            Assert.False(((IUnrealNativeScalarPropertyTransport)transport).SupportsDirectScalarProperties);
            var bridge = new NativeUnrealInvocationBridge(transport);
            Assert.Equal(77, bridge.ReadProperty<int>(UnrealObjectHandle.Create(12, 1), 0xB1UL, "/Script/Test.Obj:Score"));
            Assert.Equal(0, _directReadCount);
            Assert.Equal(1, _byIdCount);
        }
    }

    [Fact]
    public void LockFreeLifetimeHandlesConcurrentCallsDisposeWhileInFlightAndPostDispose()
    {
        lock (StateGate)
        {
            ResetCounters();
            _inFlightEntered = new ManualResetEventSlim(false);
            _allowInFlightExit = new ManualResetEventSlim(false);
            _scalarValue = 321;

            UnrealDispatchApi dispatch = CreateDispatchApi(
                UnrealNativeCapabilities.FixedScalars,
                includeDirectScalar: false,
                includeCorrelated: false);
            dispatch.ReadPropertyById =
                (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubBlockingReadById;
            UnrealHostApi hostApi = CreateHostApi(&dispatch);
            var transport = new InProcessUnrealNativeInvocationTransport((nint)0x2003, (nint)(&hostApi));
            var target = UnrealObjectHandle.Create(13, 1);

            int threadResult = 0;
            Exception? threadError = null;
            var inFlight = new Thread(() =>
            {
                try
                {
                    Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
                    UnrealNativeCallOutcome outcome = transport.ExecuteById(
                        UnrealCallFrameOperation.ReadProperty,
                        target,
                        0xC1UL,
                        ReadOnlySpan<UnrealNativeValue>.Empty,
                        results,
                        Span<byte>.Empty,
                        0);
                    Assert.Equal(UnrealNativeCallStatus.Success, outcome.Status);
                    threadResult = unchecked((int)results[0].Payload0);
                }
                catch (Exception ex)
                {
                    threadError = ex;
                }
            });
            inFlight.Start();

            Assert.True(_inFlightEntered.Wait(TimeSpan.FromSeconds(5)));

            // Disposing while in-flight must not release the native context yet.
            transport.Dispose();
            Assert.Equal(0, _releaseCount);

            // Post-dispose calls fail immediately with ObjectDisposedException.
            Assert.Throws<ObjectDisposedException>(() =>
            {
                Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
                transport.ExecuteById(
                    UnrealCallFrameOperation.ReadProperty,
                    target,
                    0xC1UL,
                    ReadOnlySpan<UnrealNativeValue>.Empty,
                    results,
                    Span<byte>.Empty,
                    0);
            });

            _allowInFlightExit.Set();
            Assert.True(inFlight.Join(TimeSpan.FromSeconds(5)));
            Assert.Null(threadError);
            Assert.Equal(321, threadResult);
            Assert.Equal(1, _releaseCount);

            // Second Dispose is a no-op.
            transport.Dispose();
            Assert.Equal(1, _releaseCount);

            // Concurrent enter/exit stress on a fresh transport.
            ResetCounters();
            dispatch.ReadPropertyById =
                (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubReadPropertyById;
            using (var stressTransport = new InProcessUnrealNativeInvocationTransport((nint)0x2004, (nint)(&hostApi)))
            {
                Parallel.For(0, 64, _ =>
                {
                    Span<UnrealNativeValue> results = stackalloc UnrealNativeValue[1];
                    for (int i = 0; i < 64; i++)
                    {
                        UnrealNativeCallOutcome outcome = stressTransport.ExecuteById(
                            UnrealCallFrameOperation.ReadProperty,
                            target,
                            0xC2UL,
                            ReadOnlySpan<UnrealNativeValue>.Empty,
                            results,
                            Span<byte>.Empty,
                            0);
                        Assert.Equal(UnrealNativeCallStatus.Success, outcome.Status);
                    }
                });
                Assert.Equal(0, _releaseCount);
            }
            Assert.Equal(1, _releaseCount);

            _inFlightEntered.Dispose();
            _allowInFlightExit.Dispose();
            _inFlightEntered = null;
            _allowInFlightExit = null;
        }
    }

    [Fact]
    public void FixedReturnInvokeSkipsCorrelationWhileArenaReturnCorrelatesAndRetries()
    {
        var mock = new CorrelationTrackingTransport();
        var bridge = new NativeUnrealInvocationBridge(mock);
        var target = UnrealObjectHandle.Create(14, 1);

        int intResult = bridge.Invoke<int>(target, 0xD1UL, "/Script/Test.Obj:GetInt");
        Assert.Equal(42, intResult);
        Assert.Equal(0, mock.BeginScopeCount);
        Assert.Equal(1, mock.DirectExecuteCount);

        string stringResult = bridge.Invoke<string>(target, 0xD2UL, "/Script/Test.Obj:GetLongString");
        Assert.Equal(new string('S', 5000), stringResult);
        Assert.Equal(1, mock.BeginScopeCount);
        Assert.Equal(2, mock.ScopedExecuteCount);
        Assert.Equal(1, mock.DisposeScopeCount);

        lock (StateGate)
        {
            ResetCounters();
            UnrealDispatchApi dispatch = CreateDispatchApi(
                UnrealNativeCapabilities.FixedScalars |
                UnrealNativeCapabilities.Utf8Results |
                UnrealNativeCapabilities.CorrelatedResults,
                includeDirectScalar: false,
                includeCorrelated: true);
            UnrealHostApi hostApi = CreateHostApi(&dispatch);
            using var transport = new InProcessUnrealNativeInvocationTransport((nint)0x2005, (nint)(&hostApi));
            var inProcessBridge = new NativeUnrealInvocationBridge(transport);

            Assert.Equal(42, inProcessBridge.Invoke<int>(target, 0xD1UL, "/Script/Test.Obj:GetInt"));
            Assert.Equal(1, _byIdCount);
            Assert.Equal(0, _correlatedInvokeCount);
            Assert.Equal(0, _correlatedReleaseCount);

            string result = inProcessBridge.Invoke<string>(target, 0xD2UL, "/Script/Test.Obj:GetLongString");
            Assert.Equal(new string('C', 5000), result);
            Assert.Equal(2, _correlatedInvokeCount);
            Assert.Equal(1, _correlatedReleaseCount);
        }
    }

    private static void ResetCounters()
    {
        _retainCount = 0;
        _releaseCount = 0;
        _byIdCount = 0;
        _directReadCount = 0;
        _directWriteCount = 0;
        _correlatedInvokeCount = 0;
        _correlatedReleaseCount = 0;
        _directReadHandled = 0;
        _directWriteHandled = 0;
        _scalarValue = 0;
        _correlatedStringCalls = 0;
    }

    private static UnrealDispatchApi CreateDispatchApi(
        UnrealNativeCapabilities capabilities,
        bool includeDirectScalar,
        bool includeCorrelated) => new()
        {
            StructSize = (uint)UnrealHostAbi.DispatchApiSize,
            ValueSize = (uint)UnrealHostAbi.ValueSize,
            CallFrameSize = (uint)UnrealHostAbi.CallFrameSize,
            Capabilities = capabilities,
            ReadPropertyByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrame*, void>)&StubNoopPath,
            WritePropertyByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrame*, void>)&StubNoopPath,
            InvokeByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrame*, void>)&StubNoopPath,
            ReadPropertyById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubReadPropertyById,
            WritePropertyById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubWritePropertyById,
            InvokeById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubInvokeById,
            InvokeCorrelatedById = includeCorrelated
                ? (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, ulong, UnrealNativeCallFrame*, void>)&StubInvokeCorrelatedById
                : nint.Zero,
            ReleaseCorrelatedResult = includeCorrelated
                ? (nint)(delegate* unmanaged[Cdecl]<nint, ulong, void>)&StubReleaseCorrelatedResult
                : nint.Zero,
            TryReadScalarPropertyById = includeDirectScalar
                ? (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeValue*, byte>)&StubTryReadScalar
                : nint.Zero,
            TryWriteScalarPropertyById = includeDirectScalar
                ? (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeValue*, byte>)&StubTryWriteScalar
                : nint.Zero,
        };

    private static UnrealHostApi CreateHostApi(UnrealDispatchApi* dispatch) => new()
    {
        AbiVersion = UnrealHostAbi.Version,
        StructSize = (uint)UnrealHostAbi.HostApiSize,
        Capabilities = UnrealHostCapabilities.Dispatch,
        RetainContext = (nint)(delegate* unmanaged[Cdecl]<nint, byte>)&StubRetain,
        ReleaseContext = (nint)(delegate* unmanaged[Cdecl]<nint, void>)&StubRelease,
        Dispatch = (nint)dispatch,
    };

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte StubRetain(nint _) { Interlocked.Increment(ref _retainCount); return 1; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubRelease(nint _) { Interlocked.Increment(ref _releaseCount); }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubNoopPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrame* frame)
    {
        frame->Status = UnrealNativeCallStatus.InvocationFailure;
        frame->InvocationError = (byte)UnrealInvocationError.InvalidMemberPath;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubReadPropertyById(nint _, ulong target, ulong memberId, UnrealNativeCallFrame* frame)
    {
        Interlocked.Increment(ref _byIdCount);
        var res = (UnrealNativeValue*)frame->Results;
        res[0] = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = unchecked((ulong)_scalarValue) };
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubBlockingReadById(nint _, ulong target, ulong memberId, UnrealNativeCallFrame* frame)
    {
        _inFlightEntered?.Set();
        _allowInFlightExit?.Wait(TimeSpan.FromSeconds(5));
        var res = (UnrealNativeValue*)frame->Results;
        res[0] = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = unchecked((ulong)_scalarValue) };
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubWritePropertyById(nint _, ulong target, ulong memberId, UnrealNativeCallFrame* frame)
    {
        Interlocked.Increment(ref _byIdCount);
        var args = (UnrealNativeValue*)frame->Arguments;
        _scalarValue = unchecked((int)args[0].Payload0);
        frame->ResultCount = 0;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubInvokeById(nint _, ulong target, ulong memberId, UnrealNativeCallFrame* frame)
    {
        Interlocked.Increment(ref _byIdCount);
        var res = (UnrealNativeValue*)frame->Results;
        res[0] = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = 42 };
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubInvokeCorrelatedById(nint _, ulong correlationId, ulong target, ulong memberId, UnrealNativeCallFrame* frame)
    {
        Interlocked.Increment(ref _correlatedInvokeCount);
        _correlatedStringCalls++;
        const uint needed = 5000;
        if (frame->ByteCapacity < needed)
        {
            frame->RequiredResultCapacity = 1;
            frame->RequiredByteCapacity = needed;
            frame->Status = UnrealNativeCallStatus.BufferTooSmall;
            return;
        }
        new Span<byte>((void*)frame->ByteBuffer, (int)needed).Fill((byte)'C');
        var res = (UnrealNativeValue*)frame->Results;
        res[0] = new UnrealNativeValue
        {
            Kind = UnrealNativeValueKind.String,
            Flags = UnrealNativeValueFlags.ArenaBacked,
            Payload0 = 0,
            Payload1 = needed,
        };
        frame->ResultCount = 1;
        frame->ByteCount = needed;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubReleaseCorrelatedResult(nint _, ulong correlationId)
    {
        Interlocked.Increment(ref _correlatedReleaseCount);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte StubTryReadScalar(nint _, ulong target, ulong memberId, UnrealNativeValue* value)
    {
        _directReadCount++;
        if (_directReadHandled == 0)
        {
            return 0;
        }
        *value = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = unchecked((ulong)_scalarValue) };
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte StubTryWriteScalar(nint _, ulong target, ulong memberId, UnrealNativeValue* value)
    {
        _directWriteCount++;
        if (_directWriteHandled == 0)
        {
            return 0;
        }
        _scalarValue = unchecked((int)value->Payload0);
        return 1;
    }

    private sealed class DirectScalarMockTransport
        : IUnrealNativeInvocationTransport,
          IUnrealNativeCallFrameTransport,
          IUnrealNativeScalarPropertyTransport
    {
        public bool ReadHandled { get; set; }
        public bool WriteHandled { get; set; }
        public int Value { get; set; }
        public int DirectReadCount { get; private set; }
        public int DirectWriteCount { get; private set; }
        public int ByIdCount { get; private set; }

        public UnrealNativeCapabilities Capabilities =>
            UnrealNativeCapabilities.FixedScalars | UnrealNativeCapabilities.DirectScalarProperties;

        public bool SupportsDirectScalarProperties => true;

        public bool TryReadScalarPropertyById(
            UnrealObjectHandle target,
            ulong memberId,
            out UnrealNativeValue value)
        {
            DirectReadCount++;
            if (!ReadHandled)
            {
                value = default;
                return false;
            }
            value = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = unchecked((ulong)Value) };
            return true;
        }

        public bool TryWriteScalarPropertyById(
            UnrealObjectHandle target,
            ulong memberId,
            in UnrealNativeValue value)
        {
            DirectWriteCount++;
            if (!WriteHandled)
            {
                return false;
            }
            Value = unchecked((int)value.Payload0);
            return true;
        }

        public UnrealNativeCallOutcome ExecuteById(
            UnrealCallFrameOperation operation,
            UnrealObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValue> arguments,
            Span<UnrealNativeValue> results,
            Span<byte> byteBuffer,
            int inputByteCount)
        {
            ByIdCount++;
            if (operation == UnrealCallFrameOperation.ReadProperty)
            {
                results[0] = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = unchecked((ulong)Value) };
                return UnrealNativeCallOutcome.Succeeded(1, 0);
            }
            if (operation == UnrealCallFrameOperation.WriteProperty)
            {
                Value = unchecked((int)arguments[0].Payload0);
                return UnrealNativeCallOutcome.Succeeded(0, 0);
            }
            throw new NotSupportedException();
        }

        public UnrealInvocationResponse ReadProperty(UnrealObjectHandle target, string propertyPath) =>
            throw new NotSupportedException();

        public UnrealInvocationResponse WriteProperty(UnrealObjectHandle target, string propertyPath, UnrealInvocationValue value) =>
            throw new NotSupportedException();

        public UnrealInvocationResponse Invoke(UnrealObjectHandle target, string functionPath, IReadOnlyList<UnrealInvocationValue> arguments) =>
            throw new NotSupportedException();
    }

    private sealed class CorrelationTrackingTransport
        : IUnrealNativeInvocationTransport,
          IUnrealNativeCallFrameTransport,
          IUnrealNativeCallFrameScopeFactory
    {
        public int BeginScopeCount { get; private set; }
        public int DirectExecuteCount { get; private set; }
        public int ScopedExecuteCount { get; private set; }
        public int DisposeScopeCount { get; private set; }

        public UnrealNativeCapabilities Capabilities =>
            UnrealNativeCapabilities.FixedScalars |
            UnrealNativeCapabilities.Utf8Results |
            UnrealNativeCapabilities.CorrelatedResults;

        public UnrealNativeCallOutcome ExecuteById(
            UnrealCallFrameOperation operation,
            UnrealObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValue> arguments,
            Span<UnrealNativeValue> results,
            Span<byte> byteBuffer,
            int inputByteCount)
        {
            DirectExecuteCount++;
            results[0] = new UnrealNativeValue { Kind = UnrealNativeValueKind.Int32, Payload0 = 42 };
            return UnrealNativeCallOutcome.Succeeded(1, 0);
        }

        public IUnrealNativeCallFrameScope BeginCallFrameInvocation()
        {
            BeginScopeCount++;
            return new Scope(this);
        }

        public UnrealInvocationResponse ReadProperty(UnrealObjectHandle target, string propertyPath) =>
            throw new NotSupportedException();

        public UnrealInvocationResponse WriteProperty(UnrealObjectHandle target, string propertyPath, UnrealInvocationValue value) =>
            throw new NotSupportedException();

        public UnrealInvocationResponse Invoke(UnrealObjectHandle target, string functionPath, IReadOnlyList<UnrealInvocationValue> arguments) =>
            throw new NotSupportedException();

        private sealed class Scope(CorrelationTrackingTransport owner) : IUnrealNativeCallFrameScope
        {
            public UnrealNativeCapabilities Capabilities => owner.Capabilities;

            public UnrealNativeCallOutcome ExecuteById(
                UnrealCallFrameOperation operation,
                UnrealObjectHandle target,
                ulong memberId,
                ReadOnlySpan<UnrealNativeValue> arguments,
                Span<UnrealNativeValue> results,
                Span<byte> byteBuffer,
                int inputByteCount)
            {
                owner.ScopedExecuteCount++;
                const int needed = 5000;
                if (byteBuffer.Length < needed)
                {
                    return new UnrealNativeCallOutcome(
                        UnrealNativeCallStatus.BufferTooSmall,
                        UnrealInvocationError.None,
                        UnrealObjectHandleError.None,
                        0,
                        0,
                        1,
                        needed,
                        string.Empty);
                }
                byteBuffer[..needed].Fill((byte)'S');
                results[0] = new UnrealNativeValue
                {
                    Kind = UnrealNativeValueKind.String,
                    Flags = UnrealNativeValueFlags.ArenaBacked,
                    Payload0 = 0,
                    Payload1 = needed,
                };
                return UnrealNativeCallOutcome.Succeeded(1, needed);
            }

            public void Dispose() => owner.DisposeScopeCount++;
        }
    }
}
