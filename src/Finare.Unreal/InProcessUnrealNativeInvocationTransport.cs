using System.Buffers;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace Finare.Unreal;

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void UnrealNativeExecuteByIdV3(
    nint context,
    ulong target,
    ulong memberId,
    ref UnrealNativeCallFrameV3 frame);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate byte UnrealNativeRetainContextV1(nint context);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void UnrealNativeReleaseContextV1(nint context);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate void UnrealNativeEventCallbackV4(nint userData, nint frame);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate ulong UnrealNativeSubscribeEventV4(
    nint context,
    ulong source,
    ulong eventId,
    nint eventPathData,
    int eventPathLength,
    UnrealNativeEventCallbackV4 callback,
    nint userData);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
public delegate byte UnrealNativeUnsubscribeEventV4(
    nint context,
    ulong subscriptionId);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAcquireTransformSnapshotV4(
    nint context,
    out UnrealSharedSnapshotViewV4 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAcquireGeneratedDataV1(
    nint context,
    ulong schemaId,
    uint entrySize,
    out UnrealGeneratedDataViewV1 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeGetSharedDataTelemetryV1(
    nint context,
    out UnrealSharedDataTelemetryV1 telemetry,
    uint telemetrySize);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeBeginCommandBatchV4(
    nint context,
    uint capacity,
    out UnrealCommandBatchViewV4 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeCommitCommandBatchV4(
    nint context,
    ulong token,
    uint count);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAcquireGameplayEventsV4(
    nint context,
    out UnrealGameplayEventViewV4 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeBeginTraceBatchV4(
    nint context,
    uint capacity,
    out UnrealTraceRequestViewV4 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeExecuteTraceBatchV4(
    nint context,
    ulong token,
    uint count,
    out UnrealTraceResultViewV4 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate void UnrealNativeCancelTraceBatchV4(nint context, ulong token);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeBeginOverlapBatchV1(
    nint context,
    uint capacity,
    out UnrealOverlapRequestViewV1 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeExecuteOverlapBatchV1(
    nint context,
    ulong token,
    uint count,
    out UnrealOverlapResultViewV1 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate void UnrealNativeCancelOverlapBatchV1(nint context, ulong token);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeGetGameplayPhaseV4(
    nint context,
    out UnrealGameplayDataPhaseV4 phase,
    out ulong frameNumber);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeGetGameplayDataTelemetryV1(
    nint context,
    out UnrealGameplayDataTelemetryV1 telemetry,
    uint telemetrySize);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncSubmitV5(
    nint context,
    in UnrealAsyncRequestV5 request);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncPumpOwnerV5(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration,
    float deltaSeconds);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncCancelV5(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration,
    ulong requestId);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate byte UnrealNativeAsyncPollV5(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration,
    out UnrealAsyncCompletionViewV5 view);

[UnmanagedFunctionPointer(CallingConvention.Cdecl)]
internal delegate uint UnrealNativeAsyncCancelOwnerV5(
    nint context,
    ulong ownerInstanceId,
    uint ownerGeneration);

/// <summary>
/// Calls the unified Host ABI v2 function table exported by the UE plugin.
/// </summary>
public sealed partial class InProcessUnrealNativeInvocationTransport
    : IUnrealNativeInvocationTransport,
      IUnrealNativeCallFrameTransportV3,
      IUnrealNativeScalarInvocationTransportV3,
      IUnrealNativeFixedInvocationTransportV3,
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
    private static readonly UnrealNativeEventCallbackV4 EventCallback = ReceiveEvent;

    private readonly nint _context;
    private readonly nint _readPropertyByPath;
    private readonly nint _writePropertyByPath;
    private readonly nint _invokeByPath;
    private readonly nint _readPropertyByIdV3;
    private readonly nint _writePropertyByIdV3;
    private readonly nint _invokeByIdV3;
    private readonly nint _invokeInt32x2ByIdV3;
    private readonly nint _invokeFixedByIdV3;
    private readonly UnrealNativeCapabilitiesV3 _capabilitiesV3;
    private readonly UnrealNativeSubscribeEventV4? _subscribeEvent;
    private readonly UnrealNativeUnsubscribeEventV4? _unsubscribeEvent;
    private readonly UnrealNativeAcquireTransformSnapshotV4? _acquireTransformSnapshot;
    private readonly UnrealNativeAcquireGeneratedDataV1? _acquireGeneratedSnapshot;
    private readonly UnrealNativeGetSharedDataTelemetryV1? _getSharedDataTelemetry;
    private readonly UnrealNativeBeginCommandBatchV4? _beginCommandBatch;
    private readonly UnrealNativeCommitCommandBatchV4? _commitCommandBatch;
    private readonly UnrealNativeAcquireGameplayEventsV4? _acquireGameplayEvents;
    private readonly UnrealNativeAcquireGeneratedDataV1? _acquireGeneratedEvents;
    private readonly UnrealNativeBeginTraceBatchV4? _beginTraceBatch;
    private readonly UnrealNativeExecuteTraceBatchV4? _executeTraceBatch;
    private readonly UnrealNativeCancelTraceBatchV4? _cancelTraceBatch;
    private readonly UnrealNativeBeginOverlapBatchV1? _beginOverlapBatch;
    private readonly UnrealNativeExecuteOverlapBatchV1? _executeOverlapBatch;
    private readonly UnrealNativeCancelOverlapBatchV1? _cancelOverlapBatch;
    private readonly UnrealNativeGetGameplayPhaseV4? _getGameplayPhase;
    private readonly UnrealNativeGetGameplayDataTelemetryV1? _getGameplayDataTelemetry;
    private readonly UnrealNativeAsyncSubmitV5? _asyncSubmit;
    private readonly UnrealNativeAsyncPumpOwnerV5? _asyncPumpOwner;
    private readonly UnrealNativeAsyncCancelV5? _asyncCancel;
    private readonly UnrealNativeAsyncPollV5? _asyncPoll;
    private readonly UnrealNativeAsyncCancelOwnerV5? _asyncCancelOwner;
    private readonly UnrealAsyncCapabilitiesV5 _asyncCapabilities;
    private readonly UnrealNativeReleaseContextV1 _releaseContext;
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
    private int _profilerEnabled;
    private bool _disposed;
    private int _activeNativeInvocations;
    private bool _contextReleased;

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

        UnrealHostApiV2 hostApi = Marshal.PtrToStructure<UnrealHostApiV2>(hostApiPointer);
        if (hostApi.AbiVersion != UnrealHostAbiV2.Version)
        {
            throw new NotSupportedException(
                $"Native Unreal HostApi ABI {hostApi.AbiVersion} is not supported.");
        }
        if (hostApi.StructSize < UnrealHostAbiV2.HostApiSize)
        {
            throw new InvalidOperationException(
                $"Native Unreal HostApi table is {hostApi.StructSize} bytes; " +
                $"at least {UnrealHostAbiV2.HostApiSize} are required.");
        }
        if (hostApi.RetainContext == nint.Zero ||
            hostApi.ReleaseContext == nint.Zero ||
            hostApi.Dispatch == nint.Zero)
        {
            throw new InvalidOperationException(
                "The native Unreal HostApi v2 table is incomplete.");
        }

        UnrealDispatchApiV2 dispatch = Marshal.PtrToStructure<UnrealDispatchApiV2>(hostApi.Dispatch);
        if (dispatch.StructSize < UnrealHostAbiV2.DispatchApiSize ||
            dispatch.ValueSize != UnrealHostAbiV2.ValueSize ||
            dispatch.CallFrameSize != UnrealHostAbiV2.CallFrameSize)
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
        _capabilitiesV3 = (UnrealNativeCapabilitiesV3)dispatch.Capabilities;
        _readPropertyByIdV3 = dispatch.ReadPropertyById;
        _writePropertyByIdV3 = dispatch.WritePropertyById;
        _invokeByIdV3 = dispatch.InvokeById;
        _invokeInt32x2ByIdV3 = dispatch.InvokeInt32x2ById;
        _invokeFixedByIdV3 = dispatch.InvokeFixedById;
        LoadCorrelatedCalls(dispatch);
        LoadNativeData(dispatch);

        if (hostApi.Callbacks != nint.Zero)
        {
            UnrealCallbackApiV2 callbacks = Marshal.PtrToStructure<UnrealCallbackApiV2>(hostApi.Callbacks);
            if (callbacks.StructSize < UnrealHostAbiV2.CallbackApiSize ||
                callbacks.EventFrameSize != UnrealNativeEventAbiV4.FrameSize)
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
                    UnrealNativeSubscribeEventV4>(callbacks.SubscribeEvent);
                _unsubscribeEvent = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeUnsubscribeEventV4>(callbacks.UnsubscribeEvent);
            }
            LoadCallbacks(callbacks);
        }

        if (hostApi.Objects != nint.Zero)
        {
            UnrealObjectApiV2 objects = Marshal.PtrToStructure<UnrealObjectApiV2>(hostApi.Objects);
            if (objects.StructSize < UnrealHostAbiV2.ObjectApiSize ||
                objects.ValueSize != UnrealHostAbiV2.ValueSize)
            {
                throw new InvalidOperationException(
                    "The native Unreal ObjectApi v2 table has an incompatible layout.");
            }
            LoadNativeObjects(objects);
            LoadObjectReferences(objects);
        }

        if (hostApi.Services != nint.Zero)
        {
            UnrealServiceApiV2 services = Marshal.PtrToStructure<UnrealServiceApiV2>(hostApi.Services);
            if (services.StructSize < UnrealHostAbiV2.ServiceApiSize)
            {
                throw new InvalidOperationException(
                    "The native Unreal ServiceApi v2 table has an incompatible layout.");
            }

            if (services.SharedData != nint.Zero)
            {
                UnrealSharedDataTransportTableV4 sharedTable =
                    Marshal.PtrToStructure<UnrealSharedDataTransportTableV4>(services.SharedData);
                const UnrealSharedDataCapabilitiesV4 requiredCapabilities =
                    UnrealSharedDataCapabilitiesV4.TransformSnapshot |
                    UnrealSharedDataCapabilitiesV4.DoubleBuffered |
                    UnrealSharedDataCapabilitiesV4.WorldScopedHandles;
                if (sharedTable.AbiVersion != UnrealSharedDataAbiV4.Version ||
                    sharedTable.TableSize < UnrealSharedDataAbiV4.TransportTableSize ||
                    sharedTable.SnapshotViewSize != UnrealSharedDataAbiV4.SnapshotViewSize ||
                    sharedTable.TransformEntrySize != UnrealSharedDataAbiV4.TransformEntrySize ||
                    sharedTable.TransformSchemaId != UnrealSharedDataAbiV4.TransformSnapshotSchemaId ||
                    (sharedTable.Capabilities & requiredCapabilities) != requiredCapabilities ||
                    sharedTable.RetainContext != hostApi.RetainContext ||
                    sharedTable.ReleaseContext != hostApi.ReleaseContext ||
                    sharedTable.AcquireTransformSnapshot == nint.Zero)
                {
                    throw new InvalidOperationException(
                        "The optional native Shared Data ABI v4 table has an incompatible layout.");
                }
                _acquireTransformSnapshot = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAcquireTransformSnapshotV4>(sharedTable.AcquireTransformSnapshot);
                if (sharedTable.TableSize >= UnrealSharedDataAbiV4.ExtendedTransportTableSize)
                {
                    UnrealSharedDataTransportTableV4Extended extended =
                        Marshal.PtrToStructure<UnrealSharedDataTransportTableV4Extended>(services.SharedData);
                    const UnrealSharedDataCapabilitiesV4 generatedCapabilities =
                        UnrealSharedDataCapabilitiesV4.SchemaGeneratedLayouts |
                        UnrealSharedDataCapabilitiesV4.CapacityTelemetry;
                    if (extended.LayoutCompatibilityId != UnrealDataPlaneLayoutV1.CompatibilityId ||
                        extended.LayoutRevision < UnrealDataPlaneLayoutV1.Revision ||
                        extended.MaximumTransformSnapshotCount != UnrealSharedDataAbiV4.MaximumTransformSnapshotCount ||
                        (extended.Capabilities & generatedCapabilities) != generatedCapabilities ||
                        extended.GetTelemetry == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native Shared Data schema extension is incompatible.");
                    }
                    _getSharedDataTelemetry = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeGetSharedDataTelemetryV1>(extended.GetTelemetry);
                }
                if (sharedTable.TableSize >= UnrealSharedDataAbiV4.ChannelsExtendedTransportTableSize)
                {
                    UnrealSharedDataTransportTableV4ChannelsExtended extended =
                        Marshal.PtrToStructure<UnrealSharedDataTransportTableV4ChannelsExtended>(services.SharedData);
                    if ((extended.Capabilities & UnrealSharedDataCapabilitiesV4.GeneratedSnapshotChannels) == 0 ||
                        extended.GeneratedChannelViewSize != UnrealSharedDataAbiV4.GeneratedChannelViewSize ||
                        extended.MaximumGeneratedSnapshotCount != UnrealSharedDataAbiV4.MaximumGeneratedSnapshotCount ||
                        extended.MaximumGeneratedChannelBytes != UnrealSharedDataAbiV4.MaximumGeneratedChannelBytes ||
                        extended.AcquireGeneratedSnapshot == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native generated snapshot channel extension is incompatible.");
                    }
                    _acquireGeneratedSnapshot = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeAcquireGeneratedDataV1>(extended.AcquireGeneratedSnapshot);
                }
            }

            if (services.GameplayData != nint.Zero)
            {
                UnrealGameplayDataTransportTableV4 gameplayTable =
                    Marshal.PtrToStructure<UnrealGameplayDataTransportTableV4>(services.GameplayData);
                const UnrealGameplayDataCapabilitiesV4 requiredCapabilities =
                    UnrealGameplayDataCapabilitiesV4.WorldPhaseScheduler |
                    UnrealGameplayDataCapabilitiesV4.CommandBuffer |
                    UnrealGameplayDataCapabilitiesV4.EventBuffer |
                    UnrealGameplayDataCapabilitiesV4.BatchLineTrace |
                    UnrealGameplayDataCapabilitiesV4.BatchSphereTrace |
                    UnrealGameplayDataCapabilitiesV4.BatchBoxTrace;
                if (gameplayTable.AbiVersion != UnrealGameplayDataAbiV4.Version ||
                    gameplayTable.TableSize < UnrealGameplayDataAbiV4.TransportTableSize ||
                    gameplayTable.CommandEntrySize != UnrealGameplayDataAbiV4.CommandEntrySize ||
                    gameplayTable.EventEntrySize != UnrealGameplayDataAbiV4.EventEntrySize ||
                    gameplayTable.TraceRequestEntrySize != UnrealGameplayDataAbiV4.TraceRequestEntrySize ||
                    gameplayTable.TraceResultEntrySize != UnrealGameplayDataAbiV4.TraceResultEntrySize ||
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
                    UnrealNativeBeginCommandBatchV4>(gameplayTable.BeginCommandBatch);
                _commitCommandBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeCommitCommandBatchV4>(gameplayTable.CommitCommandBatch);
                _acquireGameplayEvents = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAcquireGameplayEventsV4>(gameplayTable.AcquireEvents);
                _beginTraceBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeBeginTraceBatchV4>(gameplayTable.BeginTraceBatch);
                _executeTraceBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeExecuteTraceBatchV4>(gameplayTable.ExecuteTraceBatch);
                _cancelTraceBatch = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeCancelTraceBatchV4>(gameplayTable.CancelTraceBatch);
                _getGameplayPhase = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeGetGameplayPhaseV4>(gameplayTable.GetPhase);
                if (gameplayTable.TableSize >= UnrealGameplayDataAbiV4.ExtendedTransportTableSize)
                {
                    UnrealGameplayDataTransportTableV4Extended extended =
                        Marshal.PtrToStructure<UnrealGameplayDataTransportTableV4Extended>(services.GameplayData);
                    const UnrealGameplayDataCapabilitiesV4 generatedCapabilities =
                        UnrealGameplayDataCapabilitiesV4.SchemaGeneratedLayouts |
                        UnrealGameplayDataCapabilitiesV4.CapacityTelemetry;
                    if (extended.LayoutCompatibilityId != UnrealDataPlaneLayoutV1.CompatibilityId ||
                        extended.LayoutRevision < UnrealDataPlaneLayoutV1.Revision ||
                        extended.MaximumCommandCount != UnrealGameplayDataAbiV4.MaximumCommandCount ||
                        extended.MaximumEventCount != UnrealGameplayDataAbiV4.MaximumEventCount ||
                        extended.MaximumTraceCount != UnrealGameplayDataAbiV4.MaximumTraceCount ||
                        (extended.Capabilities & generatedCapabilities) != generatedCapabilities ||
                        extended.GetTelemetry == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native Gameplay Data schema extension is incompatible.");
                    }
                    _getGameplayDataTelemetry = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeGetGameplayDataTelemetryV1>(extended.GetTelemetry);
                }
                if (gameplayTable.TableSize >= UnrealGameplayDataAbiV4.OverlapTransportTableSize)
                {
                    UnrealGameplayDataTransportTableV4OverlapExtended extended =
                        Marshal.PtrToStructure<UnrealGameplayDataTransportTableV4OverlapExtended>(services.GameplayData);
                    const UnrealGameplayDataCapabilitiesV4 overlapCapabilities =
                        UnrealGameplayDataCapabilitiesV4.BatchSphereOverlap |
                        UnrealGameplayDataCapabilitiesV4.BatchBoxOverlap;
                    if (extended.LayoutCompatibilityId != UnrealDataPlaneLayoutV1.CompatibilityId ||
                        extended.LayoutRevision < UnrealDataPlaneLayoutV1.Revision ||
                        extended.OverlapRequestEntrySize != UnrealGameplayDataAbiV4.OverlapRequestEntrySize ||
                        extended.OverlapResultEntrySize != UnrealGameplayDataAbiV4.OverlapResultEntrySize ||
                        extended.MaximumOverlapCount != UnrealGameplayDataAbiV4.MaximumOverlapCount ||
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
                        UnrealNativeBeginOverlapBatchV1>(extended.BeginOverlapBatch);
                    _executeOverlapBatch = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeExecuteOverlapBatchV1>(extended.ExecuteOverlapBatch);
                    _cancelOverlapBatch = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeCancelOverlapBatchV1>(extended.CancelOverlapBatch);
                }
                if (gameplayTable.TableSize >= UnrealGameplayDataAbiV4.ChannelsExtendedTransportTableSize)
                {
                    UnrealGameplayDataTransportTableV4ChannelsExtended extended =
                        Marshal.PtrToStructure<UnrealGameplayDataTransportTableV4ChannelsExtended>(services.GameplayData);
                    if ((extended.Capabilities & UnrealGameplayDataCapabilitiesV4.GeneratedEventChannels) == 0 ||
                        extended.GeneratedChannelViewSize != UnrealSharedDataAbiV4.GeneratedChannelViewSize ||
                        extended.MaximumGeneratedEventCount != UnrealGameplayDataAbiV4.MaximumGeneratedEventCount ||
                        extended.MaximumGeneratedChannelBytes != UnrealGameplayDataAbiV4.MaximumGeneratedChannelBytes ||
                        extended.AcquireGeneratedEvents == nint.Zero)
                    {
                        throw new InvalidOperationException(
                            "The native generated event channel extension is incompatible.");
                    }
                    _acquireGeneratedEvents = Marshal.GetDelegateForFunctionPointer<
                        UnrealNativeAcquireGeneratedDataV1>(extended.AcquireGeneratedEvents);
                }
            }

            if (services.Async != nint.Zero)
            {
                UnrealAsyncTransportTableV5 asyncTable =
                    Marshal.PtrToStructure<UnrealAsyncTransportTableV5>(services.Async);
                if (asyncTable.AbiVersion != UnrealAsyncServiceAbiV5.Version ||
                    asyncTable.TableSize < UnrealAsyncServiceAbiV5.TransportTableSize ||
                    asyncTable.RequestSize != UnrealAsyncServiceAbiV5.RequestSize ||
                    asyncTable.CompletionSize != UnrealAsyncServiceAbiV5.CompletionSize ||
                    asyncTable.CompletionViewSize != UnrealAsyncServiceAbiV5.CompletionViewSize ||
                    asyncTable.Reserved != 0 ||
                    (asyncTable.Capabilities & UnrealAsyncServiceAbiV5.RequiredCapabilities) !=
                        UnrealAsyncServiceAbiV5.RequiredCapabilities ||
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
                    UnrealNativeAsyncSubmitV5>(asyncTable.SubmitRequest);
                _asyncPumpOwner = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncPumpOwnerV5>(asyncTable.PumpOwner);
                _asyncCancel = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncCancelV5>(asyncTable.CancelRequest);
                _asyncPoll = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncPollV5>(asyncTable.PollCompletions);
                _asyncCancelOwner = Marshal.GetDelegateForFunctionPointer<
                    UnrealNativeAsyncCancelOwnerV5>(asyncTable.CancelOwner);
            }
        }

        UnrealNativeRetainContextV1 retainContext =
            Marshal.GetDelegateForFunctionPointer<UnrealNativeRetainContextV1>(hostApi.RetainContext);
        _releaseContext = Marshal.GetDelegateForFunctionPointer<UnrealNativeReleaseContextV1>(hostApi.ReleaseContext);
        if (retainContext(_context) == 0)
        {
            throw new InvalidOperationException(
                "The native Unreal world invocation context is detached.");
        }
    }

    public UnrealNativeCapabilitiesV3 Capabilities => _capabilitiesV3;

    public bool SupportsEvents => _subscribeEvent is not null && _unsubscribeEvent is not null;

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

    public UnrealInvocationResponse ReadProperty(
        UnrealObjectHandle target,
        string propertyPath) =>
        ExecuteByPathCallFrame(UnrealNativeOperationV3.ReadProperty, target, propertyPath, []);

    public UnrealInvocationResponse WriteProperty(
        UnrealObjectHandle target,
        string propertyPath,
        UnrealInvocationValue value) =>
        ExecuteByPathCallFrame(UnrealNativeOperationV3.WriteProperty, target, propertyPath, [value]);

    public UnrealInvocationResponse Invoke(
        UnrealObjectHandle target,
        string functionPath,
        IReadOnlyList<UnrealInvocationValue> arguments)
    {
        ArgumentNullException.ThrowIfNull(arguments);
        return ExecuteByPathCallFrame(UnrealNativeOperationV3.Invoke, target, functionPath, arguments);
    }

    private unsafe UnrealInvocationResponse ExecuteByPathCallFrame(
        UnrealNativeOperationV3 operation,
        UnrealObjectHandle target,
        string memberPath,
        IReadOnlyList<UnrealInvocationValue> arguments)
    {
        ArgumentNullException.ThrowIfNull(memberPath);
        nint pathFn = operation switch
        {
            UnrealNativeOperationV3.ReadProperty => _readPropertyByPath,
            UnrealNativeOperationV3.WriteProperty => _writePropertyByPath,
            UnrealNativeOperationV3.Invoke => _invokeByPath,
            _ => nint.Zero,
        };
        if (pathFn == nint.Zero)
        {
            throw new NotSupportedException("The native Unreal ByPath operation is unavailable.");
        }

        using (EnterNativeInvocation())
        {
            using var nativePath = new Utf8Buffer(memberPath);
            int byteCapacity = 4096;
            int expectedResultCount = operation == UnrealNativeOperationV3.ReadProperty ? 1 : 0;
            int resultCapacity = operation == UnrealNativeOperationV3.WriteProperty ? 0 : 1;
            var encodedArguments = arguments.Count == 0
                ? []
                : new UnrealNativeValueV3[arguments.Count];

            while (true)
            {
                byte[] rentedBytes = ArrayPool<byte>.Shared.Rent(byteCapacity);
                var results = resultCapacity == 0
                    ? []
                    : new UnrealNativeValueV3[resultCapacity];
                try
                {
                    int inputByteCount = 0;
                    bool encoded = true;
                    for (int index = 0; index < arguments.Count; ++index)
                    {
                        if (!TryEncodeInvocationValue(
                                arguments[index],
                                rentedBytes.AsSpan(0, byteCapacity),
                                ref inputByteCount,
                                out encodedArguments[index]))
                        {
                            encoded = false;
                            break;
                        }
                    }

                    if (!encoded)
                    {
                        if (byteCapacity < UnrealByteBuffer.MaximumCallBytes)
                        {
                            byteCapacity = checked((int)Math.Min((long)byteCapacity * 2, UnrealByteBuffer.MaximumCallBytes));
                            continue;
                        }
                        throw new ArgumentException("Arguments exceed the maximum call-frame byte arena capacity.");
                    }

                    fixed (UnrealNativeValueV3* argumentPointer = encodedArguments)
                    fixed (UnrealNativeValueV3* resultPointer = results)
                    fixed (byte* bytePointer = rentedBytes)
                    {
                        var frame = new UnrealNativeCallFrameV3
                        {
                            Arguments = (nint)argumentPointer,
                            ArgumentCount = checked((uint)encodedArguments.Length),
                            Results = (nint)resultPointer,
                            ResultCapacity = checked((uint)results.Length),
                            ResultCount = checked((uint)expectedResultCount),
                            ByteBuffer = (nint)bytePointer,
                            ByteCapacity = checked((uint)byteCapacity),
                            ByteCount = checked((uint)inputByteCount),
                            Status = UnrealNativeCallStatusV3.Uninitialized,
                        };
                        ((delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrameV3*, void>)pathFn)(
                            _context,
                            target.Value,
                            nativePath.Pointer,
                            nativePath.Length,
                            &frame);

                        if (!Enum.IsDefined(frame.Status) ||
                            frame.ResultCount > results.Length ||
                            frame.ByteCount > byteCapacity ||
                            frame.RequiredResultCapacity > int.MaxValue ||
                            frame.RequiredByteCapacity > int.MaxValue)
                        {
                            throw new InvalidOperationException(
                                "The native Unreal ABI v2 DispatchApi returned an invalid call frame.");
                        }

                        if (frame.Status == UnrealNativeCallStatusV3.BufferTooSmall)
                        {
                            int nextResultCapacity = Math.Max(resultCapacity, checked((int)frame.RequiredResultCapacity));
                            int nextByteCapacity = Math.Max(byteCapacity, checked((int)frame.RequiredByteCapacity));
                            if ((nextByteCapacity > byteCapacity || nextResultCapacity > resultCapacity) &&
                                nextByteCapacity <= UnrealByteBuffer.MaximumCallBytes &&
                                nextResultCapacity <= 64)
                            {
                                byteCapacity = nextByteCapacity;
                                resultCapacity = nextResultCapacity;
                                continue;
                            }
                            throw new InvalidOperationException(
                                "Native call-frame output exceeded maximum ABI v2 bounds.");
                        }

                        if (frame.Status == UnrealNativeCallStatusV3.TransportUnavailable)
                        {
                            return UnrealInvocationResponse.Failed(
                                UnrealInvocationError.TransportUnavailable,
                                "The Finare world invocation context has been detached.");
                        }

                        if (frame.Status == UnrealNativeCallStatusV3.InvocationFailure)
                        {
                            string message = frame.ErrorMessageLength > 0 &&
                                (ulong)frame.ErrorMessageOffset + frame.ErrorMessageLength <= frame.ByteCount
                                ? Encoding.UTF8.GetString(rentedBytes.AsSpan(
                                    checked((int)frame.ErrorMessageOffset),
                                    checked((int)frame.ErrorMessageLength)))
                                : ((UnrealInvocationError)frame.InvocationError).ToString();
                            return UnrealInvocationResponse.Failed(
                                (UnrealInvocationError)frame.InvocationError,
                                message,
                                (UnrealObjectHandleError)frame.HandleError);
                        }

                        if (frame.Status != UnrealNativeCallStatusV3.Success)
                        {
                            throw new InvalidOperationException(
                                $"Native Unreal ByPath dispatch failed with frame status {frame.Status}.");
                        }

                        if (frame.ResultCount == 0)
                        {
                            return UnrealInvocationResponse.Succeeded(UnrealInvocationValue.Void);
                        }

                        UnrealInvocationValue resultValue = DecodeInvocationValue(
                            results[0],
                            rentedBytes.AsSpan(0, checked((int)frame.ByteCount)),
                            inputByteCount);
                        return UnrealInvocationResponse.Succeeded(resultValue);
                    }
                }
                finally
                {
                    ArrayPool<byte>.Shared.Return(rentedBytes);
                }
            }
        }
    }

    private static bool TryEncodeInvocationValue(
        UnrealInvocationValue value,
        Span<byte> arena,
        ref int byteCursor,
        out UnrealNativeValueV3 cell)
    {
        cell = default;
        switch (value.Kind)
        {
            case UnrealInvocationValueKind.Void:
                return true;
            case UnrealInvocationValueKind.Boolean:
                cell.Kind = UnrealNativeValueKindV3.Boolean;
                cell.Payload0 = value.BooleanValue ? 1UL : 0UL;
                return true;
            case UnrealInvocationValueKind.Int8:
                cell.Kind = UnrealNativeValueKindV3.Int8;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.UInt8:
                cell.Kind = UnrealNativeValueKindV3.UInt8;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Int16:
                cell.Kind = UnrealNativeValueKindV3.Int16;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.UInt16:
                cell.Kind = UnrealNativeValueKindV3.UInt16;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Int32:
                cell.Kind = UnrealNativeValueKindV3.Int32;
                cell.Payload0 = unchecked((ulong)value.Int32Value);
                return true;
            case UnrealInvocationValueKind.UInt32:
                cell.Kind = UnrealNativeValueKindV3.UInt32;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Int64:
                cell.Kind = UnrealNativeValueKindV3.Int64;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.UInt64:
                cell.Kind = UnrealNativeValueKindV3.UInt64;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Float32:
                cell.Kind = UnrealNativeValueKindV3.Float32;
                cell.Payload0 = unchecked((ulong)(uint)BitConverter.SingleToInt32Bits((float)value.FloatingPointValue));
                return true;
            case UnrealInvocationValueKind.Float64:
                cell.Kind = UnrealNativeValueKindV3.Float64;
                cell.Payload0 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.FloatingPointValue));
                return true;
            case UnrealInvocationValueKind.Enum:
                cell.Kind = UnrealNativeValueKindV3.Enum;
                cell.TypeId = value.EnumTypeId;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.String:
            case UnrealInvocationValueKind.SoftObject:
            case UnrealInvocationValueKind.SoftClass:
            case UnrealInvocationValueKind.Name:
            case UnrealInvocationValueKind.Text:
            {
                string text = value.StringValue ?? string.Empty;
                int byteLength = Encoding.UTF8.GetByteCount(text);
                if (byteCursor > arena.Length || byteLength > arena.Length - byteCursor)
                {
                    return false;
                }
                if (byteLength > 0)
                {
                    Encoding.UTF8.GetBytes(text, arena.Slice(byteCursor, byteLength));
                }
                cell.Kind = value.Kind switch
                {
                    UnrealInvocationValueKind.Name => UnrealNativeValueKindV3.Name,
                    UnrealInvocationValueKind.Text => UnrealNativeValueKindV3.Text,
                    _ => UnrealNativeValueKindV3.String,
                };
                cell.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
                cell.Payload0 = (ulong)byteCursor;
                cell.Payload1 = (ulong)byteLength;
                byteCursor += byteLength;
                return true;
            }
            case UnrealInvocationValueKind.Object:
                cell.Kind = UnrealNativeValueKindV3.Object;
                cell.Payload0 = value.ObjectHandle.Value;
                return true;
            case UnrealInvocationValueKind.Class:
                cell.Kind = UnrealNativeValueKindV3.Class;
                cell.Payload0 = value.ObjectHandle.Value;
                return true;
            case UnrealInvocationValueKind.Vector:
                cell.Kind = UnrealNativeValueKindV3.Vector3;
                cell.Payload0 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.VectorValue.X));
                cell.Payload1 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.VectorValue.Y));
                cell.Payload2 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.VectorValue.Z));
                return true;
            case UnrealInvocationValueKind.Rotator:
                cell.Kind = UnrealNativeValueKindV3.Rotator3;
                cell.Payload0 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.RotatorValue.Pitch));
                cell.Payload1 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.RotatorValue.Yaw));
                cell.Payload2 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.RotatorValue.Roll));
                return true;
            case UnrealInvocationValueKind.Transform:
            {
                const int transformBytes = 10 * sizeof(double);
                if (byteCursor > arena.Length || transformBytes > arena.Length - byteCursor)
                {
                    return false;
                }
                Span<byte> dest = arena.Slice(byteCursor, transformBytes);
                double[] cells =
                [
                    value.TransformValue.Rotation.X,
                    value.TransformValue.Rotation.Y,
                    value.TransformValue.Rotation.Z,
                    value.TransformValue.Rotation.W,
                    value.TransformValue.Translation.X,
                    value.TransformValue.Translation.Y,
                    value.TransformValue.Translation.Z,
                    value.TransformValue.Scale3D.X,
                    value.TransformValue.Scale3D.Y,
                    value.TransformValue.Scale3D.Z,
                ];
                for (int i = 0; i < cells.Length; ++i)
                {
                    BinaryPrimitives.WriteInt64LittleEndian(
                        dest.Slice(i * sizeof(double), sizeof(double)),
                        BitConverter.DoubleToInt64Bits(cells[i]));
                }
                cell.Kind = UnrealNativeValueKindV3.Transform;
                cell.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
                cell.Payload0 = (ulong)byteCursor;
                cell.Payload1 = (ulong)transformBytes;
                byteCursor += transformBytes;
                return true;
            }
            case UnrealInvocationValueKind.Array:
            case UnrealInvocationValueKind.Set:
            case UnrealInvocationValueKind.Map:
            {
                if (value.ContainerPayload is not ReadOnlyMemory<byte> containerPayload ||
                    containerPayload.Length < UnrealNativeAbiV3.ValueSize)
                {
                    throw new ArgumentException("A collection value requires an owned V3 payload.");
                }
                ReadOnlySpan<byte> src = containerPayload.Span;
                int subArenaLength = src.Length - UnrealNativeAbiV3.ValueSize;
                if (byteCursor > arena.Length || subArenaLength > arena.Length - byteCursor)
                {
                    return false;
                }
                cell = MemoryMarshal.Read<UnrealNativeValueV3>(src[..UnrealNativeAbiV3.ValueSize]);
                if (subArenaLength > 0)
                {
                    Span<byte> destSubArena = arena.Slice(byteCursor, subArenaLength);
                    src[UnrealNativeAbiV3.ValueSize..].CopyTo(destSubArena);
                    RelocateContainerArena(ref cell, destSubArena, (long)byteCursor);
                    byteCursor += subArenaLength;
                }
                return true;
            }
            default:
                throw new NotSupportedException($"Unsupported invocation argument kind {value.Kind}.");
        }
    }

    private static UnrealInvocationValue DecodeInvocationValue(
        in UnrealNativeValueV3 cell,
        ReadOnlySpan<byte> arena,
        int entryByteCount)
    {
        switch (cell.Kind)
        {
            case UnrealNativeValueKindV3.Void:
                return UnrealInvocationValue.Void;
            case UnrealNativeValueKindV3.Boolean:
                return UnrealInvocationValue.FromBoolean(cell.Payload0 != 0);
            case UnrealNativeValueKindV3.Int8:
                return UnrealInvocationValue.FromInt8(checked((sbyte)(long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt8:
                return UnrealInvocationValue.FromUInt8(checked((byte)cell.Payload0));
            case UnrealNativeValueKindV3.Int16:
                return UnrealInvocationValue.FromInt16(checked((short)(long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt16:
                return UnrealInvocationValue.FromUInt16(checked((ushort)cell.Payload0));
            case UnrealNativeValueKindV3.Int32:
                return UnrealInvocationValue.FromInt32(checked((int)(long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt32:
                return UnrealInvocationValue.FromUInt32(checked((uint)cell.Payload0));
            case UnrealNativeValueKindV3.Int64:
                return UnrealInvocationValue.FromInt64(unchecked((long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt64:
                return UnrealInvocationValue.FromUInt64(cell.Payload0);
            case UnrealNativeValueKindV3.Float32:
                return UnrealInvocationValue.FromFloat32(
                    BitConverter.Int32BitsToSingle(unchecked((int)(uint)cell.Payload0)));
            case UnrealNativeValueKindV3.Float64:
                return UnrealInvocationValue.FromFloat64(
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload0)));
            case UnrealNativeValueKindV3.Enum:
                return UnrealInvocationValue.FromEnumTypeId(cell.TypeId, unchecked((long)cell.Payload0));
            case UnrealNativeValueKindV3.String:
                return UnrealInvocationValue.FromString(DecodeUtf8Slice(cell, arena));
            case UnrealNativeValueKindV3.Name:
                return UnrealInvocationValue.FromName(new UnrealName(DecodeUtf8Slice(cell, arena)));
            case UnrealNativeValueKindV3.Text:
                return UnrealInvocationValue.FromText(new UnrealText(DecodeUtf8Slice(cell, arena)));
            case UnrealNativeValueKindV3.Object:
                return UnrealInvocationValue.FromObjectHandle(
                    new UnrealObjectHandle(cell.Payload0),
                    isClass: false);
            case UnrealNativeValueKindV3.Class:
                return UnrealInvocationValue.FromObjectHandle(
                    new UnrealObjectHandle(cell.Payload0),
                    isClass: true);
            case UnrealNativeValueKindV3.Vector3:
                return UnrealInvocationValue.FromVector(new(
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload0)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload1)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload2))));
            case UnrealNativeValueKindV3.Rotator3:
                return UnrealInvocationValue.FromRotator(new(
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload0)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload1)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload2))));
            case UnrealNativeValueKindV3.Transform:
            {
                ReadOnlySpan<byte> slice = arena.Slice(checked((int)cell.Payload0), 10 * sizeof(double));
                static double At(ReadOnlySpan<byte> s, int idx) => BitConverter.Int64BitsToDouble(
                    BinaryPrimitives.ReadInt64LittleEndian(s.Slice(idx * sizeof(double), sizeof(double))));
                return UnrealInvocationValue.FromTransform(new(
                    new(At(slice, 0), At(slice, 1), At(slice, 2), At(slice, 3)),
                    new(At(slice, 4), At(slice, 5), At(slice, 6)),
                    new(At(slice, 7), At(slice, 8), At(slice, 9))));
            }
            case UnrealNativeValueKindV3.Array:
            case UnrealNativeValueKindV3.Set:
            case UnrealNativeValueKindV3.Map:
            {
                UnrealInvocationValueKind kind = cell.Kind switch
                {
                    UnrealNativeValueKindV3.Array => UnrealInvocationValueKind.Array,
                    UnrealNativeValueKindV3.Set => UnrealInvocationValueKind.Set,
                    _ => UnrealInvocationValueKind.Map,
                };
                int outputBytes = Math.Max(0, arena.Length - entryByteCount);
                byte[] payload = new byte[UnrealNativeAbiV3.ValueSize + outputBytes];
                UnrealNativeValueV3 rebasedRoot = cell;
                if (outputBytes > 0)
                {
                    Span<byte> destSubArena = payload.AsSpan(UnrealNativeAbiV3.ValueSize, outputBytes);
                    arena.Slice(entryByteCount, outputBytes).CopyTo(destSubArena);
                    RelocateContainerArena(ref rebasedRoot, destSubArena, -(long)entryByteCount);
                }
                MemoryMarshal.Write(payload.AsSpan(0, UnrealNativeAbiV3.ValueSize), in rebasedRoot);
                return UnrealInvocationValue.FromContainerPayload(kind, payload);
            }
            default:
                throw new InvalidOperationException(
                    $"The native Unreal transport returned unknown value kind {cell.Kind}.");
        }
    }

    private static string DecodeUtf8Slice(in UnrealNativeValueV3 cell, ReadOnlySpan<byte> arena)
    {
        int offset = checked((int)cell.Payload0);
        int length = checked((int)cell.Payload1);
        return length == 0
            ? string.Empty
            : Encoding.UTF8.GetString(arena.Slice(offset, length));
    }

    private static void RelocateContainerArena(
        ref UnrealNativeValueV3 root,
        Span<byte> subArena,
        long delta)
    {
        if (delta == 0)
        {
            return;
        }
        if ((root.Flags & UnrealNativeValueFlagsV3.ArenaBacked) != 0)
        {
            long descriptorOffsetInSubArena = delta > 0
                ? (long)root.Payload0
                : checked((long)root.Payload0 + delta);
            root.Payload0 = checked((ulong)((long)root.Payload0 + delta));
            int descriptorBytes = checked((int)root.Payload1);
            int entrySize = UnrealNativeAbiV3.ValueSize;
            int count = descriptorBytes / entrySize;
            Span<byte> descriptorSpan = subArena.Slice(
                checked((int)descriptorOffsetInSubArena),
                descriptorBytes);
            for (int index = 0; index < count; ++index)
            {
                Span<byte> childSlice = descriptorSpan.Slice(index * entrySize, entrySize);
                UnrealNativeValueV3 child = MemoryMarshal.Read<UnrealNativeValueV3>(childSlice);
                if (child.Kind is UnrealNativeValueKindV3.Struct or
                    UnrealNativeValueKindV3.Array or
                    UnrealNativeValueKindV3.Set or
                    UnrealNativeValueKindV3.Map)
                {
                    RelocateContainerArena(ref child, subArena, delta);
                    MemoryMarshal.Write(childSlice, in child);
                }
                else if ((child.Flags & UnrealNativeValueFlagsV3.ArenaBacked) != 0)
                {
                    child.Payload0 = checked((ulong)((long)child.Payload0 + delta));
                    MemoryMarshal.Write(childSlice, in child);
                }
            }
        }
    }

    public unsafe UnrealNativeCallOutcomeV3 ExecuteById(
        UnrealNativeOperationV3 operation,
        UnrealObjectHandle target,
        ulong memberId,
        ReadOnlySpan<UnrealNativeValueV3> arguments,
        Span<UnrealNativeValueV3> results,
        Span<byte> byteBuffer,
        int inputByteCount)
        => ExecuteByIdCore(operation, target, memberId, arguments, results, byteBuffer, inputByteCount, 0);

    private unsafe UnrealNativeCallOutcomeV3 ExecuteByIdCore(
        UnrealNativeOperationV3 operation, UnrealObjectHandle target, ulong memberId,
        ReadOnlySpan<UnrealNativeValueV3> arguments, Span<UnrealNativeValueV3> results,
        Span<byte> byteBuffer, int inputByteCount, ulong correlationId)
    {
        if (inputByteCount < 0 || inputByteCount > byteBuffer.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(inputByteCount));
        }
        nint executePointer = operation switch
        {
            UnrealNativeOperationV3.ReadProperty => _readPropertyByIdV3,
            UnrealNativeOperationV3.WriteProperty => _writePropertyByIdV3,
            UnrealNativeOperationV3.Invoke => _invokeByIdV3,
            UnrealNativeOperationV3.InvokeParent => _invokeByIdV3,
            _ => nint.Zero,
        };
        if (executePointer == nint.Zero)
        {
            throw new NotSupportedException(
                "The native Unreal transport does not expose the requested ABI v3 operation.");
        }
        var execute =
            (delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrameV3*, void>)
            executePointer;

        using (correlationId == 0 ? EnterNativeInvocation() : default)
        {
            fixed (UnrealNativeValueV3* argumentPointer = arguments)
            fixed (UnrealNativeValueV3* resultPointer = results)
            fixed (byte* bytePointer = byteBuffer)
            {
                var frame = new UnrealNativeCallFrameV3
                {
                    Arguments = (nint)argumentPointer,
                    ArgumentCount = checked((uint)arguments.Length),
                    Results = (nint)resultPointer,
                    ResultCapacity = checked((uint)results.Length),
                    ResultCount = checked((uint)results.Length),
                    Flags = operation == UnrealNativeOperationV3.InvokeParent
                        ? (uint)UnrealNativeCallFrameFlagsV3.BlueprintParent
                        : 0,
                    ByteBuffer = (nint)bytePointer,
                    ByteCapacity = checked((uint)byteBuffer.Length),
                    ByteCount = checked((uint)inputByteCount),
                    Status = UnrealNativeCallStatusV3.Uninitialized,
                };
                if (correlationId == 0) execute(_context, target.Value, memberId, &frame);
                else ((delegate* unmanaged[Cdecl]<nint, ulong, ulong, ulong, UnrealNativeCallFrameV3*, void>)
                    _invokeCorrelatedByIdV3)(_context, correlationId, target.Value, memberId, &frame);
                if (!Enum.IsDefined(frame.Status) ||
                    frame.ResultCount > results.Length ||
                    frame.ByteCount > byteBuffer.Length ||
                    frame.RequiredResultCapacity > int.MaxValue ||
                    frame.RequiredByteCapacity > int.MaxValue)
                {
                    throw new InvalidOperationException(
                        "The native Unreal ABI v3 transport returned an invalid frame.");
                }
                string message = string.Empty;
                if (frame.ErrorMessageLength > 0)
                {
                    ulong end = (ulong)frame.ErrorMessageOffset + frame.ErrorMessageLength;
                    if (end > frame.ByteCount || end > (ulong)byteBuffer.Length)
                    {
                        throw new InvalidOperationException(
                            "The native Unreal ABI v3 transport returned an invalid error slice.");
                    }
                    message = Encoding.UTF8.GetString(byteBuffer.Slice(
                        checked((int)frame.ErrorMessageOffset),
                        checked((int)frame.ErrorMessageLength)));
                }
                return new UnrealNativeCallOutcomeV3(
                    frame.Status,
                    (UnrealInvocationError)frame.InvocationError,
                    (UnrealObjectHandleError)frame.HandleError,
                    checked((int)frame.ResultCount),
                    checked((int)frame.ByteCount),
                    checked((int)frame.RequiredResultCapacity),
                    checked((int)frame.RequiredByteCapacity),
                    message);
            }
        }
    }

    bool IUnrealNativeScalarInvocationTransportV3.SupportsInt32x2Invocation =>
        _invokeInt32x2ByIdV3 != nint.Zero;

    unsafe UnrealNativeCallOutcomeV3
        IUnrealNativeScalarInvocationTransportV3.ExecuteInt32x2ById(
            UnrealObjectHandle target,
            ulong memberId,
            int argument0,
            int argument1,
            out int result)
    {
        if (_invokeInt32x2ByIdV3 == nint.Zero)
        {
            throw new NotSupportedException(
                "The native Unreal transport does not expose the int32x2 scalar lane.");
        }
        var execute =
            (delegate* unmanaged[Cdecl]<
                nint, ulong, ulong, int, int, int*, byte*, byte*, byte>)
            _invokeInt32x2ByIdV3;

        using (EnterNativeInvocation())
        {
            int returnValue = 0;
            byte invocationError = 0;
            byte handleError = 0;
            UnrealNativeCallStatusV3 status = (UnrealNativeCallStatusV3)execute(
                _context,
                target.Value,
                memberId,
                argument0,
                argument1,
                &returnValue,
                &invocationError,
                &handleError);
            if (!Enum.IsDefined(status))
            {
                throw new InvalidOperationException(
                    "The native Unreal scalar transport returned an invalid status.");
            }
            result = returnValue;
            return new UnrealNativeCallOutcomeV3(
                status,
                (UnrealInvocationError)invocationError,
                (UnrealObjectHandleError)handleError,
                status == UnrealNativeCallStatusV3.Success ? 1 : 0,
                0,
                0,
                0,
                string.Empty);
        }
    }

    bool IUnrealNativeFixedInvocationTransportV3.SupportsFixedInvocation =>
        _invokeFixedByIdV3 != nint.Zero;

    unsafe UnrealNativeCallOutcomeV3
        IUnrealNativeFixedInvocationTransportV3.ExecuteFixedById(
            UnrealObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValueV3> arguments,
            Span<UnrealNativeValueV3> results)
    {
        if (_invokeFixedByIdV3 == nint.Zero)
        {
            throw new NotSupportedException(
                "The native Unreal transport does not expose the fixed-value lane.");
        }
        if (arguments.Length > UnrealNativeAbiV3.MaximumFixedArgumentCount ||
            results.Length > 1)
        {
            throw new ArgumentOutOfRangeException(
                nameof(arguments),
                "Fixed invocation accepts at most four arguments and one result.");
        }
        var execute =
            (delegate* unmanaged[Cdecl]<
                nint, ulong, ulong, UnrealNativeValueV3*, uint,
                UnrealNativeValueV3*, byte*, byte*, byte>)
            _invokeFixedByIdV3;

        using (EnterNativeInvocation())
        {
            byte invocationError = 0;
            byte handleError = 0;
            fixed (UnrealNativeValueV3* argumentPointer = arguments)
            fixed (UnrealNativeValueV3* resultPointer = results)
            {
                UnrealNativeCallStatusV3 status = (UnrealNativeCallStatusV3)execute(
                    _context,
                    target.Value,
                    memberId,
                    argumentPointer,
                    checked((uint)arguments.Length),
                    resultPointer,
                    &invocationError,
                    &handleError);
                if (!Enum.IsDefined(status))
                {
                    throw new InvalidOperationException(
                        "The native Unreal fixed-value transport returned an invalid status.");
                }
                return new UnrealNativeCallOutcomeV3(
                    status,
                    (UnrealInvocationError)invocationError,
                    (UnrealObjectHandleError)handleError,
                    status == UnrealNativeCallStatusV3.Success ? results.Length : 0,
                    0,
                    0,
                    0,
                    string.Empty);
            }
        }
    }

    public void Dispose()
    {
        if (_nativeMemoryCallback) throw new InvalidOperationException("Cannot dispose the World transport during a native memory callback.");
        bool releaseContext;
        lock (_lifetimeGate)
        {
            if (_disposed)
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
            _disposed = true;
            releaseContext = _activeNativeInvocations == 0;
            if (releaseContext) _contextReleased = true;
        }
        if (releaseContext) _releaseContext(_context);
    }

    private NativeInvocationLease EnterNativeInvocation()
    {
        lock (_lifetimeGate)
        {
            ThrowIfDisposed();
            checked { _activeNativeInvocations++; }
            return new(this);
        }
    }

    private void ExitNativeInvocation()
    {
        bool releaseContext;
        lock (_lifetimeGate)
        {
            if (_activeNativeInvocations <= 0) throw new InvalidOperationException("Unbalanced native invocation lease.");
            --_activeNativeInvocations;
            releaseContext = _disposed && _activeNativeInvocations == 0 && !_contextReleased;
            if (releaseContext) _contextReleased = true;
        }
        if (releaseContext) _releaseContext(_context);
    }

    // Keep the constructor's native context reference until every synchronous call
    // has returned. Never hold a managed monitor while UE executes/queues a call:
    // its callback can reenter this transport on the game thread. Disposal disables
    // registrations immediately, but neither waits for nor frees an in-flight call.
    private readonly struct NativeInvocationLease(InProcessUnrealNativeInvocationTransport? owner) : IDisposable
    {
        public void Dispose() => owner?.ExitNativeInvocation();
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
