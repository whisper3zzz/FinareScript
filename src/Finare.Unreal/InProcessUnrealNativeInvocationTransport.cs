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
