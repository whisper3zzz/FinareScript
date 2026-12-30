using System.Buffers;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace Finare.Unreal;

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void UnrealNativeExecuteById(
    nint context,
    ulong target,
    ulong memberId,
    ref UnrealNativeCallFrame frame);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate byte UnrealNativeRetainContext(nint context);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void UnrealNativeReleaseContext(nint context);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void UnrealNativeEventCallback(nint userData, nint frame);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate ulong UnrealNativeSubscribeEvent(
    nint context,
    ulong source,
    ulong eventId,
    nint eventPathData,
    int eventPathLength,
    UnrealNativeEventCallback callback,
    nint userData);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate byte UnrealNativeUnsubscribeEvent(
    nint context,
    ulong subscriptionId);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAcquireTransformSnapshot(
    nint context,
    out UnrealSharedSnapshotView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAcquireGeneratedData(
    nint context,
    ulong schemaId,
    uint entrySize,
    out UnrealGeneratedDataView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeGetSharedDataTelemetry(
    nint context,
    out UnrealSharedDataTelemetry telemetry,
    uint telemetrySize);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeBeginCommandBatch(
    nint context,
    uint capacity,
    out UnrealCommandBatchView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeCommitCommandBatch(
    nint context,
    ulong token,
    uint count);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAcquireGameplayEvents(
    nint context,
    out UnrealGameplayEventView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeBeginTraceBatch(
    nint context,
    uint capacity,
    out UnrealTraceRequestView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeExecuteTraceBatch(
    nint context,
    ulong token,
    uint count,
    out UnrealTraceResultView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate void UnrealNativeCancelTraceBatch(nint context, ulong token);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeBeginOverlapBatch(
    nint context,
    uint capacity,
    out UnrealOverlapRequestView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeExecuteOverlapBatch(
    nint context,
    ulong token,
    uint count,
    out UnrealOverlapResultView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate void UnrealNativeCancelOverlapBatch(nint context, ulong token);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeGetGameplayPhase(
    nint context,
    out UnrealGameplayDataPhase phase,
    out ulong frameNumber);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeGetGameplayDataTelemetry(
    nint context,
    out UnrealGameplayDataTelemetry telemetry,
    uint telemetrySize);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncSubmit(
    nint context,
    in UnrealAsyncRequest request);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncPumpOwner(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration,
    float deltaSeconds);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncCancel(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration,
    ulong requestId);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncPoll(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration,
    out UnrealAsyncCompletionView view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate uint UnrealNativeAsyncCancelOwner(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration);

/// <summary>
/// Calls the unified Host ABI v2 function table exported by the UE plugin.
/// </summary>
public sealed partial class InProcessUnrealNativeInvocationTransport
    : IUnrealNativeInvocationTransport,
      IUnrealNativeCallFrameTransport,
      IUnrealNativeScalarInvocationTransport,
      IUnrealNativeScalarPropertyTransport,
      IUnrealNativeFixedInvocationTransport,
      IUnrealNativeEventTransport,
      IUnrealSharedSnapshotTransport,
      IUnrealGameplayDataTransport,
      IUnrealOverlapDataTransport,
      IUnrealDataPlaneTelemetryTransport,
      IUnrealGeneratedDataTransport,
      IUnrealGameplayTransportProfiler,
      IUnrealAsyncServiceTransport,
      IUnrealOwnedEventBridge,
      IDisposable
{
    private static readonly UnrealNativeEventCallback EventCallback = ReceiveEvent;

    private readonly nint _context;
    private readonly nint _readPropertyByPath;
    private readonly nint _writePropertyByPath;
    private readonly nint _invokeByPath;
    private readonly nint _readPropertyById;
    private readonly nint _writePropertyById;
    private readonly nint _invokeById;
    private readonly nint _invokeInt32x2ById;
    private readonly nint _invokeFixedById;
    private readonly nint _tryReadScalarPropertyById;
    private readonly nint _tryWriteScalarPropertyById;
    private readonly UnrealNativeCapabilities _capabilities;
    private readonly UnrealNativeSubscribeEvent? _subscribeEvent;
    private readonly UnrealNativeUnsubscribeEvent? _unsubscribeEvent;
    private readonly UnrealNativeAcquireTransformSnapshot? _acquireTransformSnapshot;
    private readonly UnrealNativeAcquireGeneratedData? _acquireGeneratedSnapshot;
    private readonly UnrealNativeGetSharedDataTelemetry? _getSharedDataTelemetry;
    private readonly UnrealNativeBeginCommandBatch? _beginCommandBatch;
    private readonly UnrealNativeCommitCommandBatch? _commitCommandBatch;
    private readonly UnrealNativeAcquireGameplayEvents? _acquireGameplayEvents;
    private readonly UnrealNativeAcquireGeneratedData? _acquireGeneratedEvents;
    private readonly UnrealNativeBeginTraceBatch? _beginTraceBatch;
    private readonly UnrealNativeExecuteTraceBatch? _executeTraceBatch;
    private readonly UnrealNativeCancelTraceBatch? _cancelTraceBatch;
    private readonly UnrealNativeBeginOverlapBatch? _beginOverlapBatch;
    private readonly UnrealNativeExecuteOverlapBatch? _executeOverlapBatch;
    private readonly UnrealNativeCancelOverlapBatch? _cancelOverlapBatch;
    private readonly UnrealNativeGetGameplayPhase? _getGameplayPhase;
    private readonly UnrealNativeGetGameplayDataTelemetry? _getGameplayDataTelemetry;
    private readonly UnrealNativeAsyncSubmit? _asyncSubmit;
    private readonly UnrealNativeAsyncPumpOwner? _asyncPumpOwner;
    private readonly UnrealNativeAsyncCancel? _asyncCancel;
    private readonly UnrealNativeAsyncPoll? _asyncPoll;
    private readonly UnrealNativeAsyncCancelOwner? _asyncCancelOwner;
    private readonly UnrealAsyncCapabilities _asyncCapabilities;
    private readonly UnrealNativeReleaseContext _releaseContext;
    private readonly object _lifetimeGate = new();
    private readonly HashSet<NativeEventSubscription> _eventSubscriptions = [];
    private long _profileCommandCount;
    private long _profileCommandTicks;
    private long _profileEventCount;
    private long _profileEventTicks;
    private long _profileTraceCount;
    private long _profileTraceTicks;
    private long _profileOverlapCount;
    private long _profileOverlapTicks;
    private const int LifetimeDisposedFlag = 1 << 30;
    private const int LifetimeActiveMask = LifetimeDisposedFlag - 1;
    private int _profilerEnabled;
    private int _lifetimeState;
    private int _contextReleasedFlag;

    private bool IsDisposed => (Volatile.Read(ref _lifetimeState) & LifetimeDisposedFlag) != 0;

    public InProcessUnrealNativeInvocationTransport(nint context, nint hostApiPointer)
    {
        if (context == nint.Zero)
        {
            throw new ArgumentException(
                "A live native invocation context is required.",
                nameof(context));
        }
        if (hostApiPointer == nint.Zero)
        {
            throw new ArgumentException(
                "A native HostApi v2 function table is required.",
                nameof(hostApiPointer));
        }

        UnrealHostApi hostApi = Marshal.PtrToStructure<UnrealHostApi>(hostApiPointer);
        if (hostApi.AbiVersion != UnrealHostAbi.Version)
        {
            throw new NotSupportedException(
                $"Native Unreal HostApi ABI {hostApi.AbiVersion} is not supported.");
        }
        if (hostApi.StructSize < UnrealHostAbi.HostApiSize)
        {
            throw new InvalidOperationException(
                $"Native Unreal HostApi table is {hostApi.StructSize} bytes; " +
                $"at least {UnrealHostAbi.HostApiSize} are required.");
        }
        if (hostApi.RetainContext == nint.Zero ||
            hostApi.ReleaseContext == nint.Zero ||
            hostApi.Dispatch == nint.Zero)
        {
            throw new InvalidOperationException(
                "The native Unreal HostApi v2 table is incomplete.");
        }

        const int LegacyDispatchApiSize = 120;
        uint dispatchStructSize = unchecked((uint)Marshal.ReadInt32(hostApi.Dispatch));
        if (dispatchStructSize < LegacyDispatchApiSize)
        {
            throw new InvalidOperationException(
                "The native Unreal DispatchApi v2 table has an incompatible layout.");
        }
        UnrealDispatchApi dispatch = default;
        int copyBytes = Math.Min(checked((int)dispatchStructSize), UnrealHostAbi.DispatchApiSize);
        unsafe
        {
            new ReadOnlySpan<byte>((void*)hostApi.Dispatch, copyBytes)
                .CopyTo(new Span<byte>(&dispatch, UnrealHostAbi.DispatchApiSize));
        }
        if (dispatch.ValueSize != UnrealHostAbi.ValueSize ||
            dispatch.CallFrameSize != UnrealHostAbi.CallFrameSize)
        {
            throw new InvalidOperationException(
                "The native Unreal DispatchApi v2 table has an incompatible layout.");
        }
        if (dispatch.ReadPropertyByPath == nint.Zero ||
            dispatch.WritePropertyByPath == nint.Zero ||
            dispatch.InvokeByPath == nint.Zero ||
            dispatch.ReadPropertyById == nint.Zero ||
            dispatch.WritePropertyById == nint.Zero ||
            dispatch.InvokeById == nint.Zero)
        {
            throw new InvalidOperationException(
                "The native Unreal DispatchApi v2 entry points are incomplete.");
        }

        _context = context;
        _readPropertyByPath = dispatch.ReadPropertyByPath;
        _writePropertyByPath = dispatch.WritePropertyByPath;
        _invokeByPath = dispatch.InvokeByPath;
        _capabilities = (UnrealNativeCapabilities)dispatch.Capabilities;
        _readPropertyById = dispatch.ReadPropertyById;
        _writePropertyById = dispatch.WritePropertyById;
        _invokeById = dispatch.InvokeById;
        _invokeInt32x2ById = dispatch.InvokeInt32x2ById;
        _invokeFixedById = dispatch.InvokeFixedById;
        if (dispatch.StructSize >= UnrealHostAbi.DispatchApiSize &&
            (dispatch.Capabilities & UnrealNativeCapabilities.DirectScalarProperties) != 0)
        {
            if (dispatch.TryReadScalarPropertyById != nint.Zero)
            {
                _tryReadScalarPropertyById = dispatch.TryReadScalarPropertyById;
            }
            if (dispatch.TryWriteScalarPropertyById != nint.Zero)
            {
                _tryWriteScalarPropertyById = dispatch.TryWriteScalarPropertyById;
            }
        }
        LoadCorrelatedCalls(dispatch);
        LoadNativeData(dispatch);

        if (hostApi.Callbacks != nint.Zero)
        {
            UnrealCallbackApi callbacks = Marshal.PtrToStructure<UnrealCallbackApi>(hostApi.Callbacks);
            if (callbacks.StructSize < UnrealHostAbi.CallbackApiSize ||
                callbacks.EventFrameSize != UnrealNativeEventAbi.FrameSize)
            {
                throw new InvalidOperationException(
                    "The native Unreal CallbackApi v2 table has an incompatible layout.");
            }
            if (callbacks.SubscribeEvent != nint.Zero || callbacks.UnsubscribeEvent != nint.Zero)
            {
                if (callbacks.SubscribeEvent == nint.Zero || callbacks.UnsubscribeEvent == nint.Zero)
                {
                    throw new InvalidOperationException(
                        "The native Unreal CallbackApi v2 event endpoints are incomplete.");
                }
                _subscribeEvent = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeSubscribeEvent>(callbacks.SubscribeEvent);
                _unsubscribeEvent = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeUnsubscribeEvent>(callbacks.UnsubscribeEvent);
            }
            LoadCallbacks(callbacks);
        }

        if (hostApi.Objects != nint.Zero)
        {
            UnrealObjectApi objects = Marshal.PtrToStructure<UnrealObjectApi>(hostApi.Objects);
            if (objects.StructSize < UnrealHostAbi.ObjectApiSize ||
                objects.ValueSize != UnrealHostAbi.ValueSize)
            {
                throw new InvalidOperationException(
                    "The native Unreal ObjectApi v2 table has an incompatible layout.");
            }
            LoadNativeObjects(objects);
            LoadObjectReferences(objects);
        }

        if (hostApi.Services != nint.Zero)
        {
            UnrealServiceApi services = Marshal.PtrToStructure<UnrealServiceApi>(hostApi.Services);
            if (services.StructSize < UnrealHostAbi.ServiceApiSize)
            {
                throw new InvalidOperationException(
                    "The native Unreal ServiceApi v2 table has an incompatible layout.");
            }

            if (services.SharedData != nint.Zero)
            {
                UnrealSharedDataTransportTable sharedTable =
                    Marshal.PtrToStructure<UnrealSharedDataTransportTable>(services.SharedData);
                const UnrealSharedDataCapabilities requiredCapabilities =
                    UnrealSharedDataCapabilities.TransformSnapshot |
                    UnrealSharedDataCapabilities.DoubleBuffered |
                    UnrealSharedDataCapabilities.WorldScopedHandles;
                if (sharedTable.AbiVersion != UnrealSharedDataAbi.Version ||
                    sharedTable.TableSize < UnrealSharedDataAbi.TransportTableSize ||
                    sharedTable.SnapshotViewSize != UnrealSharedDataAbi.SnapshotViewSize ||
                    sharedTable.TransformEntrySize != UnrealSharedDataAbi.TransformEntrySize ||
                    sharedTable.TransformSchemaId != UnrealSharedDataAbi.TransformSnapshotSchemaId ||
                    (sharedTable.Capabilities & requiredCapabilities) != requiredCapabilities ||
                    sharedTable.RetainContext != hostApi.RetainContext ||
                    sharedTable.ReleaseContext != hostApi.ReleaseContext ||
                    sharedTable.AcquireTransformSnapshot == nint.Zero)
                {
                    throw new InvalidOperationException(
                        "The optional native Shared Data ABI v4 table has an incompatible layout.");
                }
                _acquireTransformSnapshot = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAcquireTransformSnapshot>(sharedTable.AcquireTransformSnapshot);
                if (sharedTable.TableSize >= UnrealSharedDataAbi.ExtendedTransportTableSize)
                {
                    UnrealSharedDataTransportTableExtended extended =
                        Marshal.PtrToStructure<UnrealSharedDataTransportTableExtended>(services.SharedData);
                    const UnrealSharedDataCapabilities generatedCapabilities =
                        UnrealSharedDataCapabilities.SchemaGeneratedLayouts |
                        UnrealSharedDataCapabilities.CapacityTelemetry;
                    if (extended.LayoutCompatibilityId != UnrealDataPlaneLayout.CompatibilityId ||
                        extended.LayoutRevision < UnrealDataPlaneLayout.Revision ||
                        extended.MaximumTransformSnapshotCount != UnrealSharedDataAbi.MaximumTransformSnapshotCount ||
                        (extended.Capabilities & generatedCapabilities) != generatedCapabilities ||
                        extended.GetTelemetry == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native Shared Data schema extension is incompatible.");
                    }
                    _getSharedDataTelemetry = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeGetSharedDataTelemetry>(extended.GetTelemetry);
                }
                if (sharedTable.TableSize >= UnrealSharedDataAbi.ChannelsExtendedTransportTableSize)
                {
                    UnrealSharedDataTransportTableChannelsExtended extended =
                        Marshal.PtrToStructure<UnrealSharedDataTransportTableChannelsExtended>(services.SharedData);
                    if ((extended.Capabilities & UnrealSharedDataCapabilities.GeneratedSnapshotChannels) == 0 ||
                        extended.GeneratedChannelViewSize != UnrealSharedDataAbi.GeneratedChannelViewSize ||
                        extended.MaximumGeneratedSnapshotCount != UnrealSharedDataAbi.MaximumGeneratedSnapshotCount ||
                        extended.MaximumGeneratedChannelBytes != UnrealSharedDataAbi.MaximumGeneratedChannelBytes ||
                        extended.AcquireGeneratedSnapshot == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native generated snapshot channel extension is incompatible.");
                    }
                    _acquireGeneratedSnapshot = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeAcquireGeneratedData>(extended.AcquireGeneratedSnapshot);
                }
            }

            if (services.GameplayData != nint.Zero)
            {
                UnrealGameplayDataTransportTable gameplayTable =
                    Marshal.PtrToStructure<UnrealGameplayDataTransportTable>(services.GameplayData);
                const UnrealGameplayDataCapabilities requiredCapabilities =
                    UnrealGameplayDataCapabilities.WorldPhaseScheduler |
                    UnrealGameplayDataCapabilities.CommandBuffer |
                    UnrealGameplayDataCapabilities.EventBuffer |
                    UnrealGameplayDataCapabilities.BatchLineTrace |
                    UnrealGameplayDataCapabilities.BatchSphereTrace |
                    UnrealGameplayDataCapabilities.BatchBoxTrace;
                if (gameplayTable.AbiVersion != UnrealGameplayDataAbi.Version ||
                    gameplayTable.TableSize < UnrealGameplayDataAbi.TransportTableSize ||
                    gameplayTable.CommandEntrySize != UnrealGameplayDataAbi.CommandEntrySize ||
                    gameplayTable.EventEntrySize != UnrealGameplayDataAbi.EventEntrySize ||
                    gameplayTable.TraceRequestEntrySize != UnrealGameplayDataAbi.TraceRequestEntrySize ||
                    gameplayTable.TraceResultEntrySize != UnrealGameplayDataAbi.TraceResultEntrySize ||
                    (gameplayTable.Capabilities & requiredCapabilities) != requiredCapabilities ||
                    gameplayTable.RetainContext != hostApi.RetainContext ||
                    gameplayTable.ReleaseContext != hostApi.ReleaseContext ||
                    gameplayTable.BeginCommandBatch == nint.Zero ||
                    gameplayTable.CommitCommandBatch == nint.Zero ||
                    gameplayTable.AcquireEvents == nint.Zero ||
                    gameplayTable.BeginTraceBatch == nint.Zero ||
                    gameplayTable.ExecuteTraceBatch == nint.Zero ||
                    gameplayTable.CancelTraceBatch == nint.Zero ||
                    gameplayTable.GetPhase == nint.Zero)
                {
                    throw new InvalidOperationException(
                        "The optional native Gameplay Data ABI v4 table has an incompatible layout.");
                }
                _beginCommandBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeBeginCommandBatch>(gameplayTable.BeginCommandBatch);
                _commitCommandBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeCommitCommandBatch>(gameplayTable.CommitCommandBatch);
                _acquireGameplayEvents = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAcquireGameplayEvents>(gameplayTable.AcquireEvents);
                _beginTraceBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeBeginTraceBatch>(gameplayTable.BeginTraceBatch);
                _executeTraceBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeExecuteTraceBatch>(gameplayTable.ExecuteTraceBatch);
                _cancelTraceBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeCancelTraceBatch>(gameplayTable.CancelTraceBatch);
                _getGameplayPhase = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeGetGameplayPhase>(gameplayTable.GetPhase);
                if (gameplayTable.TableSize >= UnrealGameplayDataAbi.ExtendedTransportTableSize)
                {
                    UnrealGameplayDataTransportTableExtended extended =
                        Marshal.PtrToStructure<UnrealGameplayDataTransportTableExtended>(services.GameplayData);
                    const UnrealGameplayDataCapabilities generatedCapabilities =
                        UnrealGameplayDataCapabilities.SchemaGeneratedLayouts |
                        UnrealGameplayDataCapabilities.CapacityTelemetry;
                    if (extended.LayoutCompatibilityId != UnrealDataPlaneLayout.CompatibilityId ||
                        extended.LayoutRevision < UnrealDataPlaneLayout.Revision ||
                        extended.MaximumCommandCount != UnrealGameplayDataAbi.MaximumCommandCount ||
                        extended.MaximumEventCount != UnrealGameplayDataAbi.MaximumEventCount ||
                        extended.MaximumTraceCount != UnrealGameplayDataAbi.MaximumTraceCount ||
                        (extended.Capabilities & generatedCapabilities) != generatedCapabilities ||
                        extended.GetTelemetry == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native Gameplay Data schema extension is incompatible.");
                    }
                    _getGameplayDataTelemetry = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeGetGameplayDataTelemetry>(extended.GetTelemetry);
                }
                if (gameplayTable.TableSize >= UnrealGameplayDataAbi.OverlapTransportTableSize)
                {
                    UnrealGameplayDataTransportTableOverlapExtended extended =
                        Marshal.PtrToStructure<UnrealGameplayDataTransportTableOverlapExtended>(services.GameplayData);
                    const UnrealGameplayDataCapabilities overlapCapabilities =
                        UnrealGameplayDataCapabilities.BatchSphereOverlap |
                        UnrealGameplayDataCapabilities.BatchBoxOverlap;
                    if (extended.LayoutCompatibilityId != UnrealDataPlaneLayout.CompatibilityId ||
                        extended.LayoutRevision < UnrealDataPlaneLayout.Revision ||
                        extended.OverlapRequestEntrySize != UnrealGameplayDataAbi.OverlapRequestEntrySize ||
                        extended.OverlapResultEntrySize != UnrealGameplayDataAbi.OverlapResultEntrySize ||
                        extended.MaximumOverlapCount != UnrealGameplayDataAbi.MaximumOverlapCount ||
                        extended.Reserved != 0 ||
                        (extended.Capabilities & overlapCapabilities) != overlapCapabilities ||
                        extended.BeginOverlapBatch == nint.Zero ||
                        extended.ExecuteOverlapBatch == nint.Zero ||
                        extended.CancelOverlapBatch == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native Batch Overlap schema extension is incompatible.");
                    }
                    _beginOverlapBatch = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeBeginOverlapBatch>(extended.BeginOverlapBatch);
                    _executeOverlapBatch = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeExecuteOverlapBatch>(extended.ExecuteOverlapBatch);
                    _cancelOverlapBatch = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeCancelOverlapBatch>(extended.CancelOverlapBatch);
                }
                if (gameplayTable.TableSize >= UnrealGameplayDataAbi.ChannelsExtendedTransportTableSize)
                {
                    UnrealGameplayDataTransportTableChannelsExtended extended =
                        Marshal.PtrToStructure<UnrealGameplayDataTransportTableChannelsExtended>(services.GameplayData);
                    if ((extended.Capabilities & UnrealGameplayDataCapabilities.GeneratedEventChannels) == 0 ||
                        extended.GeneratedChannelViewSize != UnrealSharedDataAbi.GeneratedChannelViewSize ||
                        extended.MaximumGeneratedEventCount != UnrealGameplayDataAbi.MaximumGeneratedEventCount ||
                        extended.MaximumGeneratedChannelBytes != UnrealGameplayDataAbi.MaximumGeneratedChannelBytes ||
                        extended.AcquireGeneratedEvents == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native generated event channel extension is incompatible.");
                    }
                    _acquireGeneratedEvents = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeAcquireGeneratedData>(extended.AcquireGeneratedEvents);
                }
            }

            if (services.Async != nint.Zero)
            {
                UnrealAsyncTransportTable asyncTable =
                    Marshal.PtrToStructure<UnrealAsyncTransportTable>(services.Async);
                if (asyncTable.AbiVersion != UnrealAsyncServiceAbi.Version ||
                    asyncTable.TableSize < UnrealAsyncServiceAbi.TransportTableSize ||
                    asyncTable.RequestSize != UnrealAsyncServiceAbi.RequestSize ||
                    asyncTable.CompletionSize != UnrealAsyncServiceAbi.CompletionSize ||
                    asyncTable.CompletionViewSize != UnrealAsyncServiceAbi.CompletionViewSize ||
                    asyncTable.Reserved != 0 ||
                    (asyncTable.Capabilities & UnrealAsyncServiceAbi.RequiredCapabilities) !=
                        UnrealAsyncServiceAbi.RequiredCapabilities ||
                    asyncTable.RetainContext != hostApi.RetainContext ||
                    asyncTable.ReleaseContext != hostApi.ReleaseContext ||
                    asyncTable.SubmitRequest == nint.Zero ||
                    asyncTable.PumpOwner == nint.Zero ||
                    asyncTable.CancelRequest == nint.Zero ||
                    asyncTable.PollCompletions == nint.Zero ||
                    asyncTable.CancelOwner == nint.Zero)
                {
                    throw new InvalidOperationException(
                        "The optional native Unreal async service ABI v5 table has an incompatible layout.");
                }
                _asyncCapabilities = asyncTable.Capabilities;
                _asyncSubmit = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncSubmit>(asyncTable.SubmitRequest);
                _asyncPumpOwner = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncPumpOwner>(asyncTable.PumpOwner);
                _asyncCancel = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncCancel>(asyncTable.CancelRequest);
                _asyncPoll = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncPoll>(asyncTable.PollCompletions);
                _asyncCancelOwner = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncCancelOwner>(asyncTable.CancelOwner);
            }
        }

        UnrealNativeRetainContext retainContext =
            Marshal.GetDelegateForFunctionPointer<UnrealNativeRetainContext>(hostApi.RetainContext);
        _releaseContext = Marshal.GetDelegateForFunctionPointer<UnrealNativeReleaseContext>(hostApi.ReleaseContext);
        if (retainContext(_context) == 0)
        {
            throw new InvalidOperationException(
                "The native Unreal world invocation context is detached.");
        }
    }

    public UnrealNativeCapabilities Capabilities => _capabilities;

    public bool SupportsEvents => _subscribeEvent is not null && _unsubscribeEvent is not null;

    public void Dispose()
    {
        if (_nativeMemoryCallback) throw new InvalidOperationException("Cannot dispose the World transport during a native memory callback.");
        if (IsDisposed)
        {
            return;
        }
        bool releaseContext = false;
        lock (_lifetimeGate)
        {
            if (IsDisposed)
            {
                return;
            }
            CloseCallbackScopes();
            CloseNativeObjectScopes();
            CloseObjectReferenceScopes();
            if (_unsubscribeEvent is not null)
            {
                foreach (NativeEventSubscription subscription in _eventSubscriptions.ToArray())
                {
                    _unsubscribeEvent(_context, subscription.SubscriptionId);
                    subscription.Detach();
                }
                _eventSubscriptions.Clear();
            }
            int previousState = Interlocked.Or(ref _lifetimeState, LifetimeDisposedFlag);
            if ((previousState & LifetimeActiveMask) == 0 &&
                Interlocked.Exchange(ref _contextReleasedFlag, 1) == 0)
            {
                releaseContext = true;
            }
        }
        if (releaseContext) _releaseContext(_context);
    }

    private NativeInvocationLease EnterNativeInvocation()
    {
        if (_nativeMemoryCallback)
        {
            throw new InvalidOperationException(
                "UE reentry is forbidden while a native Span callback is active.");
        }
        while (true)
        {
            int current = Volatile.Read(ref _lifetimeState);
            ObjectDisposedException.ThrowIf((current & LifetimeDisposedFlag) != 0, this);
            if ((current & LifetimeActiveMask) == LifetimeActiveMask)
            {
                throw new OverflowException("Active native invocation count overflowed.");
            }
            if (Interlocked.CompareExchange(ref _lifetimeState, current + 1, current) == current)
            {
                return new(this);
            }
        }
    }

    private void ExitNativeInvocation()
    {
        int updated = Interlocked.Decrement(ref _lifetimeState);
        if ((updated & LifetimeActiveMask) == LifetimeActiveMask)
        {
            Interlocked.Increment(ref _lifetimeState);
            throw new InvalidOperationException("Unbalanced native invocation lease.");
        }
        if (updated == LifetimeDisposedFlag &&
            Interlocked.Exchange(ref _contextReleasedFlag, 1) == 0)
        {
            _releaseContext(_context);
        }
    }

    // Keep the constructor's native context reference until every synchronous call
    // has returned. Never hold a managed monitor while UE executes/queues a call:
    // its callback can reenter this transport on the game thread. Disposal disables
    // registrations immediately, but neither waits for nor frees an in-flight call.
    internal readonly struct NativeInvocationLease(InProcessUnrealNativeInvocationTransport? owner) : IDisposable
    {
        public void Dispose() => owner?.ExitNativeInvocation();
    }


    private sealed class Utf8Buffer : IDisposable
    {
        public Utf8Buffer(string value)
        {
            ArgumentNullException.ThrowIfNull(value);
            byte[] bytes = Encoding.UTF8.GetBytes(value);
            Length = bytes.Length;
            Pointer = Marshal.AllocHGlobal(Math.Max(1, Length));
            if (Length > 0)
            {
                Marshal.Copy(bytes, 0, Pointer, Length);
            }
        }

        public nint Pointer { get; private set; }

        public int Length { get; }

        public void Dispose()
        {
            if (Pointer != nint.Zero)
            {
                Marshal.FreeHGlobal(Pointer);
                Pointer = nint.Zero;
            }
        }
    }

}
