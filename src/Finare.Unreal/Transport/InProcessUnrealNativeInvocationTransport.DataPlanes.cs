using System.Buffers;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace Finare.Unreal;

public sealed partial class InProcessUnrealNativeInvocationTransport
{
    public bool SupportsSharedData => _acquireTransformSnapshot is not null;

    public bool SupportsGameplayData =>
        _beginCommandBatch is not null &&
        _commitCommandBatch is not null &&
        _acquireGameplayEvents is not null &&
        _beginTraceBatch is not null &&
        _executeTraceBatch is not null &&
        _cancelTraceBatch is not null &&
        _getGameplayPhase is not null;

    public bool SupportsOverlapData =>
        _beginOverlapBatch is not null &&
        _executeOverlapBatch is not null &&
        _cancelOverlapBatch is not null;

    public bool SupportsGeneratedSnapshots => _acquireGeneratedSnapshot is not null;

    public bool SupportsGeneratedEvents => _acquireGeneratedEvents is not null;

    public UnrealAsyncCapabilitiesV5 AsyncCapabilities => _asyncCapabilities;

    void IUnrealGameplayTransportProfiler.SetProfilerEnabled(bool enabled) =>
        Volatile.Write(ref _profilerEnabled, enabled ? 1 : 0);

    UnrealGameplayTransportProfilerSnapshot
        IUnrealGameplayTransportProfiler.GetProfilerSnapshot() => new(
            Interlocked.Read(ref _profileCommandCount),
            Interlocked.Read(ref _profileCommandTicks),
            Interlocked.Read(ref _profileEventCount),
            Interlocked.Read(ref _profileEventTicks),
            Interlocked.Read(ref _profileTraceCount),
            Interlocked.Read(ref _profileTraceTicks),
            Interlocked.Read(ref _profileOverlapCount),
            Interlocked.Read(ref _profileOverlapTicks));

    bool IUnrealSharedSnapshotTransport.TryAcquireTransformSnapshot(
        out UnrealSharedSnapshotViewV4 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            if (_acquireTransformSnapshot is null)
            {
                view = default;
                return false;
            }
            return _acquireTransformSnapshot(_context, out view) != 0;
        }
    }

    bool IUnrealGeneratedDataTransport.TryAcquireGeneratedSnapshot(
        ulong schemaId,
        uint entrySize,
        out UnrealGeneratedDataViewV1 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            return _acquireGeneratedSnapshot is not null &&
                _acquireGeneratedSnapshot(_context, schemaId, entrySize, out view) != 0;
        }
    }

    bool IUnrealGeneratedDataTransport.TryAcquireGeneratedEvents(
        ulong schemaId,
        uint entrySize,
        out UnrealGeneratedDataViewV1 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            long profilerStart = BeginProfilerSample();
            bool succeeded = _acquireGeneratedEvents is not null &&
                _acquireGeneratedEvents(_context, schemaId, entrySize, out view) != 0;
            if (succeeded && view.EntryCount > 0)
            {
                CompleteProfilerSample(
                    profilerStart,
                    view.EntryCount,
                    ref _profileEventCount,
                    ref _profileEventTicks);
            }
            return succeeded;
        }
    }

    bool IUnrealDataPlaneTelemetryTransport.TryGetSharedDataTelemetry(
        out UnrealSharedDataTelemetryV1 telemetry)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            telemetry = default;
            return _getSharedDataTelemetry is not null &&
                _getSharedDataTelemetry(
                    _context,
                    out telemetry,
                    UnrealSharedDataAbiV4.TelemetrySize) != 0;
        }
    }

    bool IUnrealDataPlaneTelemetryTransport.TryGetGameplayDataTelemetry(
        out UnrealGameplayDataTelemetryV1 telemetry)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            telemetry = default;
            return _getGameplayDataTelemetry is not null &&
                _getGameplayDataTelemetry(
                    _context,
                    out telemetry,
                    UnrealGameplayDataAbiV4.TelemetrySize) != 0;
        }
    }

    bool IUnrealGameplayDataTransport.BeginCommandBatch(
        uint capacity,
        out UnrealCommandBatchViewV4 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            return _beginCommandBatch is not null &&
                _beginCommandBatch(_context, capacity, out view) != 0;
        }
    }

    bool IUnrealGameplayDataTransport.CommitCommandBatch(ulong token, uint count)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            long profilerStart = BeginProfilerSample();
            bool succeeded = _commitCommandBatch is not null &&
                _commitCommandBatch(_context, token, count) != 0;
            if (succeeded)
            {
                CompleteProfilerSample(
                    profilerStart,
                    count,
                    ref _profileCommandCount,
                    ref _profileCommandTicks);
            }
            return succeeded;
        }
    }

    bool IUnrealGameplayDataTransport.AcquireEvents(out UnrealGameplayEventViewV4 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            long profilerStart = BeginProfilerSample();
            bool succeeded = _acquireGameplayEvents is not null &&
                _acquireGameplayEvents(_context, out view) != 0;
            if (succeeded && view.EventCount > 0)
            {
                CompleteProfilerSample(
                    profilerStart,
                    view.EventCount,
                    ref _profileEventCount,
                    ref _profileEventTicks);
            }
            return succeeded;
        }
    }

    bool IUnrealGameplayDataTransport.BeginTraceBatch(
        uint capacity,
        out UnrealTraceRequestViewV4 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            return _beginTraceBatch is not null &&
                _beginTraceBatch(_context, capacity, out view) != 0;
        }
    }

    bool IUnrealGameplayDataTransport.ExecuteTraceBatch(
        ulong token,
        uint count,
        out UnrealTraceResultViewV4 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            long profilerStart = BeginProfilerSample();
            bool succeeded = _executeTraceBatch is not null &&
                _executeTraceBatch(_context, token, count, out view) != 0;
            if (succeeded)
            {
                CompleteProfilerSample(
                    profilerStart,
                    count,
                    ref _profileTraceCount,
                    ref _profileTraceTicks);
            }
            return succeeded;
        }
    }

    void IUnrealGameplayDataTransport.CancelTraceBatch(ulong token)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            _cancelTraceBatch?.Invoke(_context, token);
        }
    }

    bool IUnrealGameplayDataTransport.GetPhase(
        out UnrealGameplayDataPhaseV4 phase,
        out ulong frameNumber)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            phase = default;
            frameNumber = 0;
            return _getGameplayPhase is not null &&
                _getGameplayPhase(_context, out phase, out frameNumber) != 0;
        }
    }

    bool IUnrealOverlapDataTransport.BeginOverlapBatch(
        uint capacity,
        out UnrealOverlapRequestViewV1 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            return _beginOverlapBatch is not null &&
                _beginOverlapBatch(_context, capacity, out view) != 0;
        }
    }

    bool IUnrealOverlapDataTransport.ExecuteOverlapBatch(
        ulong token,
        uint count,
        out UnrealOverlapResultViewV1 view)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            view = default;
            long profilerStart = BeginProfilerSample();
            bool succeeded = _executeOverlapBatch is not null &&
                _executeOverlapBatch(_context, token, count, out view) != 0;
            if (succeeded)
            {
                CompleteProfilerSample(
                    profilerStart,
                    count,
                    ref _profileOverlapCount,
                    ref _profileOverlapTicks);
            }
            return succeeded;
        }
    }

    void IUnrealOverlapDataTransport.CancelOverlapBatch(ulong token)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            _cancelOverlapBatch?.Invoke(_context, token);
        }
    }

    bool IUnrealAsyncServiceTransport.Submit(
        ulong ownerInstanceId,
        uint ownerGeneration,
        ulong requestId,
        UnrealAsyncOperationV5 operation,
        float durationSeconds,
        float timeoutSeconds,
        string payload)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            if (_asyncSubmit is null)
            {
                return false;
            }
            using var payloadBuffer = new Utf8Buffer(payload);
            var request = new UnrealAsyncRequestV5
            {
                AbiVersion = UnrealAsyncServiceAbiV5.Version,
                StructSize = UnrealAsyncServiceAbiV5.RequestSize,
                RequestId = requestId,
                OwnerInstanceId = ownerInstanceId,
                OwnerGeneration = ownerGeneration,
                Operation = operation,
                DurationSeconds = durationSeconds,
                TimeoutSeconds = timeoutSeconds,
                PayloadData = payloadBuffer.Pointer,
                PayloadLength = checked((uint)payloadBuffer.Length),
            };
            return _asyncSubmit(_context, in request) != 0;
        }
    }

    bool IUnrealAsyncServiceTransport.PumpOwner(
        ulong ownerInstanceId,
        uint ownerGeneration,
        float deltaSeconds)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            return _asyncPumpOwner is not null &&
                _asyncPumpOwner(
                    _context,
                    ownerInstanceId,
                    ownerGeneration,
                    deltaSeconds) != 0;
        }
    }

    bool IUnrealAsyncServiceTransport.Cancel(
        ulong ownerInstanceId,
        uint ownerGeneration,
        ulong requestId)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            return _asyncCancel is not null &&
                _asyncCancel(
                    _context,
                    ownerInstanceId,
                    ownerGeneration,
                    requestId) != 0;
        }
    }

    bool IUnrealAsyncServiceTransport.Poll(
        ulong ownerInstanceId,
        uint ownerGeneration,
        out ulong worldHostId,
        out UnrealAsyncCompletionV5[] completions)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            worldHostId = 0;
            completions = [];
            if (_asyncPoll is null ||
                _asyncPoll(
                    _context,
                    ownerInstanceId,
                    ownerGeneration,
                    out UnrealAsyncCompletionViewV5 view) == 0)
            {
                return false;
            }
            if (view.AbiVersion != UnrealAsyncServiceAbiV5.Version ||
                view.StructSize < UnrealAsyncServiceAbiV5.CompletionViewSize ||
                view.WorldHostId == 0 || view.Reserved != 0 ||
                view.Count > int.MaxValue ||
                (view.Count > 0 && view.Completions == nint.Zero))
            {
                throw new InvalidOperationException(
                    "The native Unreal async service returned an invalid completion view.");
            }
            worldHostId = view.WorldHostId;
            completions = new UnrealAsyncCompletionV5[checked((int)view.Count)];
            for (int index = 0; index < completions.Length; index++)
            {
                completions[index] = Marshal.PtrToStructure<UnrealAsyncCompletionV5>(
                    view.Completions + index * UnrealAsyncServiceAbiV5.CompletionSize);
            }
            return true;
        }
    }

    uint IUnrealAsyncServiceTransport.CancelOwner(
        ulong ownerInstanceId,
        uint ownerGeneration)
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            return _asyncCancelOwner?.Invoke(
                _context,
                ownerInstanceId,
                ownerGeneration) ?? 0;
        }
    }

    public IUnrealEventSubscription Subscribe(
        UnrealObjectHandle source,
        UnrealEventDescriptor descriptor,
        Delegate handler)
        => SubscribeCore(source, descriptor, handler, owner: null);

    IUnrealEventSubscription IUnrealOwnedEventBridge.Subscribe(
        UnrealObjectHandle source,
        UnrealEventDescriptor descriptor,
        Delegate handler,
        UnrealObjectScript owner)
        => SubscribeCore(source, descriptor, handler, owner);

    private IUnrealEventSubscription SubscribeCore(
        UnrealObjectHandle source,
        UnrealEventDescriptor descriptor,
        Delegate handler,
        UnrealObjectScript? owner)
    {
        ArgumentNullException.ThrowIfNull(descriptor);
        ArgumentNullException.ThrowIfNull(handler);
        if (!source.IsWellFormed)
        {
            throw new ArgumentException(
                "A reflected event subscription requires a live source handle.",
                nameof(source));
        }
        if (descriptor.EventId == 0 ||
            descriptor.EventId != UnrealMemberId.FromPath(descriptor.EventPath))
        {
            throw new ArgumentException(
                "The reflected event descriptor has an invalid stable identity.",
                nameof(descriptor));
        }
        ValidateEventHandler(descriptor, handler);

        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            if (_subscribeEvent is null || _unsubscribeEvent is null)
            {
                throw new NotSupportedException(
                    "The native Unreal transport does not advertise reflected event ABI v4.");
            }

            var box = new EventCallbackBox(this, descriptor, handler, owner);
            GCHandle callbackHandle = GCHandle.Alloc(box);
            try
            {
                using var path = new Utf8Buffer(descriptor.EventPath);
                ulong subscriptionId = _subscribeEvent(
                    _context,
                    source.Value,
                    descriptor.EventId,
                    path.Pointer,
                    path.Length,
                    EventCallback,
                    GCHandle.ToIntPtr(callbackHandle));
                if (subscriptionId == 0)
                {
                    throw new InvalidOperationException(
                        $"Native Unreal event subscription failed for '{descriptor.EventPath}'.");
                }

                var subscription = new NativeEventSubscription(
                    this,
                    subscriptionId,
                    box,
                    callbackHandle);
                _eventSubscriptions.Add(subscription);
                return subscription;
            }
            catch
            {
                if (callbackHandle.IsAllocated)
                {
                    callbackHandle.Free();
                }
                throw;
            }
        }
    }


    private long BeginProfilerSample() =>
        Volatile.Read(ref _profilerEnabled) != 0 ? Stopwatch.GetTimestamp() : 0;

    private void CompleteProfilerSample(
        long started,
        long amount,
        ref long count,
        ref long stopwatchTicks)
    {
        if (started == 0 || amount <= 0)
        {
            return;
        }
        Interlocked.Add(ref count, amount);
        Interlocked.Add(
            ref stopwatchTicks,
            Math.Max(0, Stopwatch.GetTimestamp() - started));
    }

    private void ThrowIfDisposed()
    {
        if (_nativeMemoryCallback)
            throw new InvalidOperationException("UE reentry is forbidden while a native Span callback is active.");
        ObjectDisposedException.ThrowIf(_disposed, this);
    }

    private void Unsubscribe(NativeEventSubscription subscription)
    {
        lock (_lifetimeGate)
        {
            if (!subscription.IsActive || !_eventSubscriptions.Remove(subscription))
            {
                return;
            }
            if (!_disposed && _unsubscribeEvent is not null)
            {
                _unsubscribeEvent(_context, subscription.SubscriptionId);
            }
            subscription.Detach();
        }
    }

    private static void ValidateEventHandler(
        UnrealEventDescriptor descriptor,
        Delegate handler)
    {
        System.Reflection.MethodInfo invoke = handler.GetType().GetMethod("Invoke") ??
            throw new ArgumentException("The event handler is not a delegate.", nameof(handler));
        System.Reflection.ParameterInfo[] parameters = invoke.GetParameters();
        if (invoke.ReturnType != descriptor.ReturnType ||
            parameters.Length != descriptor.Parameters.Count)
        {
            throw new ArgumentException(
                "The event handler does not match the reflected delegate signature.",
                nameof(handler));
        }
        for (int index = 0; index < parameters.Length; index++)
        {
            Type expected = descriptor.Parameters[index].Type;
            Type actual = parameters[index].ParameterType;
            if (actual.IsByRef)
            {
                actual = actual.GetElementType()!;
            }
            if (actual != expected)
            {
                throw new ArgumentException(
                    $"Event handler parameter {index} does not match '{descriptor.Parameters[index].Name}'.",
                    nameof(handler));
            }
        }
    }

    private static unsafe void ReceiveEvent(nint userData, nint framePointer)
    {
        if (userData == nint.Zero || framePointer == nint.Zero)
        {
            return;
        }
        EventCallbackBox? box = null;
        long profilerStart = 0;
        try
        {
            box = GCHandle.FromIntPtr(userData).Target as EventCallbackBox;
            if (box is null)
            {
                return;
            }
            profilerStart = box.Owner.BeginProfilerSample();
            UnrealNativeEventFrameV4 frame =
                Marshal.PtrToStructure<UnrealNativeEventFrameV4>(framePointer);
            if (frame.AbiVersion != UnrealNativeEventAbiV4.Version ||
                frame.FrameSize < UnrealNativeEventAbiV4.FrameSize ||
                frame.Reserved != 0 || frame.Reserved2 != 0 ||
                frame.SubscriptionId == 0 || frame.Source == 0 ||
                frame.EventId != box.Descriptor.EventId ||
                frame.ArgumentCount != box.Descriptor.Parameters.Count ||
                (frame.ArgumentCount > 0 && frame.Arguments == nint.Zero) ||
                (frame.ByteCount > 0 && frame.ByteBuffer == nint.Zero) ||
                frame.ArgumentCount > int.MaxValue || frame.ByteCount > int.MaxValue)
            {
                throw new InvalidOperationException(
                    "The native Unreal event ABI v4 callback returned an invalid frame.");
            }

            var values = new ReadOnlySpan<UnrealNativeValueV3>(
                (void*)frame.Arguments,
                checked((int)frame.ArgumentCount));
            var arena = new ReadOnlySpan<byte>(
                (void*)frame.ByteBuffer,
                checked((int)frame.ByteCount));
            object?[] arguments = new object?[values.Length];
            for (int index = 0; index < values.Length; index++)
            {
                if (!UnrealNativeValueCodecV3.TryDecodeObject(
                        box.Descriptor.Parameters[index].Type,
                        values[index],
                        arena,
                        arena.Length,
                        out arguments[index]))
                {
                    throw new InvalidOperationException(
                        $"Native Unreal event parameter '{box.Descriptor.Parameters[index].Name}' could not be decoded.");
                }
            }
            UnrealObjectScript? objectScript = box.OwnerScript ??
                box.Handler.Target as UnrealObjectScript;
            bool beganGeneratedCall = false;
            try
            {
                if (objectScript is not null)
                {
                    objectScript.BeginGeneratedFunctionCall();
                    beganGeneratedCall = true;
                }
                box.Handler.DynamicInvoke(arguments);
            }
            catch (Exception exception)
            {
                RecordDispatchException(box, exception);
            }
            finally
            {
                if (beganGeneratedCall)
                {
                    try
                    {
                        objectScript!.EndGeneratedFunctionCall();
                    }
                    catch (Exception exception)
                    {
                        RecordDispatchException(box, exception);
                    }
                }
            }
        }
        catch (Exception exception)
        {
            if (box is not null)
            {
                RecordDispatchException(box, exception);
            }
        }
        finally
        {
            if (box is not null)
            {
                box.Owner.CompleteProfilerSample(
                    profilerStart,
                    1,
                    ref box.Owner._profileEventCount,
                    ref box.Owner._profileEventTicks);
            }
        }
    }

    private static void RecordDispatchException(EventCallbackBox box, Exception exception)
    {
        Exception normalized = exception is System.Reflection.TargetInvocationException invocation &&
            invocation.InnerException is not null
                ? invocation.InnerException
                : exception;
        Volatile.Write(ref box.LastDispatchException, normalized);
    }

    private sealed class EventCallbackBox(
        InProcessUnrealNativeInvocationTransport owner,
        UnrealEventDescriptor descriptor,
        Delegate handler,
        UnrealObjectScript? ownerScript)
    {
        public InProcessUnrealNativeInvocationTransport Owner { get; } = owner;

        public UnrealEventDescriptor Descriptor { get; } = descriptor;

        public Delegate Handler { get; } = handler;

        public UnrealObjectScript? OwnerScript { get; } = ownerScript;

        public Exception? LastDispatchException;
    }

    private sealed class NativeEventSubscription(
        InProcessUnrealNativeInvocationTransport owner,
        ulong subscriptionId,
        EventCallbackBox box,
        GCHandle callbackHandle) : IUnrealEventSubscription
    {
        private InProcessUnrealNativeInvocationTransport? _owner = owner;
        private GCHandle _callbackHandle = callbackHandle;

        public ulong SubscriptionId { get; } = subscriptionId;

        public bool IsActive => _owner is not null;

        public Exception? LastDispatchException =>
            Volatile.Read(ref box.LastDispatchException);

        public void Dispose() => _owner?.Unsubscribe(this);

        public void Detach()
        {
            _owner = null;
            if (_callbackHandle.IsAllocated)
            {
                _callbackHandle.Free();
            }
        }
    }

}
