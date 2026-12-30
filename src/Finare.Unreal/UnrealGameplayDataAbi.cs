using System.Runtime.InteropServices;

namespace Finare.Unreal;

public partial struct UnrealCommand
{
    public static UnrealCommand SetActorTransform(
        UnrealSharedObjectHandle target,
        UnrealTransform transform,
        bool sweep = false,
        bool teleportPhysics = false)
    {
        UnrealCommand command = FromTransform(
            UnrealCommandType.SetActorTransform,
            transform);
        command.Target = target;
        command.Flags = (ushort)((sweep ? 1 : 0) | (teleportPhysics ? 2 : 0));
        return command;
    }

    public static UnrealCommand SetActorVelocity(
        UnrealSharedObjectHandle target,
        UnrealVector velocity) => new()
    {
        Type = UnrealCommandType.SetActorVelocity,
        Target = target,
        Vector0X = velocity.X,
        Vector0Y = velocity.Y,
        Vector0Z = velocity.Z,
        RotationW = 1.0,
        Vector2X = 1.0,
        Vector2Y = 1.0,
        Vector2Z = 1.0,
    };

    public static UnrealCommand ApplyDamage(
        UnrealSharedObjectHandle target,
        double damage,
        UnrealSharedObjectHandle eventInstigator = default,
        UnrealSharedObjectHandle damageCauser = default,
        UnrealSharedObjectHandle damageTypeClass = default) => new()
    {
        Type = UnrealCommandType.ApplyDamage,
        Target = target,
        Argument0 = eventInstigator,
        Argument1 = damageCauser,
        Argument2 = damageTypeClass,
        Scalar0 = damage,
        RotationW = 1.0,
        Vector2X = 1.0,
        Vector2Y = 1.0,
        Vector2Z = 1.0,
    };

    public static UnrealCommand SpawnActor(
        UnrealSharedObjectHandle actorClass,
        UnrealTransform transform)
    {
        UnrealCommand command = FromTransform(UnrealCommandType.SpawnActor, transform);
        command.Argument0 = actorClass;
        return command;
    }

    public static UnrealCommand DestroyActor(UnrealSharedObjectHandle target) => new()
    {
        Type = UnrealCommandType.DestroyActor,
        Target = target,
        RotationW = 1.0,
        Vector2X = 1.0,
        Vector2Y = 1.0,
        Vector2Z = 1.0,
    };

    public static UnrealCommand SpawnEmitter(
        UnrealSharedObjectHandle particleSystem,
        UnrealTransform transform)
    {
        UnrealCommand command = FromTransform(UnrealCommandType.SpawnEmitter, transform);
        command.Argument0 = particleSystem;
        return command;
    }

    private static UnrealCommand FromTransform(
        UnrealCommandType type,
        UnrealTransform transform) => new()
    {
        Type = type,
        Vector0X = transform.Translation.X,
        Vector0Y = transform.Translation.Y,
        Vector0Z = transform.Translation.Z,
        RotationX = transform.Rotation.X,
        RotationY = transform.Rotation.Y,
        RotationZ = transform.Rotation.Z,
        RotationW = transform.Rotation.W,
        Vector2X = transform.Scale3D.X,
        Vector2Y = transform.Scale3D.Y,
        Vector2Z = transform.Scale3D.Z,
    };
}

public readonly partial struct UnrealGameplayEvent
{
    public bool IsSuccess => Status == UnrealCommandStatus.Success;

    public UnrealVector Vector => new(VectorX, VectorY, VectorZ);
}

public partial struct UnrealTraceRequest
{
    public static UnrealTraceRequest Line(
        UnrealVector start,
        UnrealVector end,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors = default) =>
        Create(
            UnrealTraceShape.Line,
            start,
            end,
            UnrealVector.Zero,
            UnrealQuaternion.Identity,
            collisionChannel,
            ignoreActors);

    public static UnrealTraceRequest Sphere(
        UnrealVector start,
        UnrealVector end,
        double radius,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors = default) =>
        Create(
            UnrealTraceShape.Sphere,
            start,
            end,
            new UnrealVector(radius, 0.0, 0.0),
            UnrealQuaternion.Identity,
            collisionChannel,
            ignoreActors);

    public static UnrealTraceRequest Box(
        UnrealVector start,
        UnrealVector end,
        UnrealVector halfExtent,
        UnrealQuaternion rotation,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors = default) =>
        Create(
            UnrealTraceShape.Box,
            start,
            end,
            halfExtent,
            rotation,
            collisionChannel,
            ignoreActors);

    private static UnrealTraceRequest Create(
        UnrealTraceShape shape,
        UnrealVector start,
        UnrealVector end,
        UnrealVector extent,
        UnrealQuaternion rotation,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors)
    {
        if (ignoreActors.Length > 4)
        {
            throw new ArgumentOutOfRangeException(
                nameof(ignoreActors),
                "A batch trace request supports at most four ignored Actors.");
        }
        var request = new UnrealTraceRequest
        {
            Shape = shape,
            IgnoreActorCount = checked((byte)ignoreActors.Length),
            CollisionChannel = collisionChannel,
            StartX = start.X,
            StartY = start.Y,
            StartZ = start.Z,
            EndX = end.X,
            EndY = end.Y,
            EndZ = end.Z,
            ExtentX = extent.X,
            ExtentY = extent.Y,
            ExtentZ = extent.Z,
            RotationX = rotation.X,
            RotationY = rotation.Y,
            RotationZ = rotation.Z,
            RotationW = rotation.W,
        };
        if (ignoreActors.Length > 0) request.IgnoreActor0 = ignoreActors[0];
        if (ignoreActors.Length > 1) request.IgnoreActor1 = ignoreActors[1];
        if (ignoreActors.Length > 2) request.IgnoreActor2 = ignoreActors[2];
        if (ignoreActors.Length > 3) request.IgnoreActor3 = ignoreActors[3];
        return request;
    }
}

public readonly partial struct UnrealTraceResult
{
    public bool IsSuccess => Status == UnrealTraceStatus.Success;
    public bool BlockingHit => (Flags & UnrealTraceResultFlags.BlockingHit) != 0;
    public bool StartPenetrating =>
        (Flags & UnrealTraceResultFlags.StartPenetrating) != 0;
    public UnrealVector Location => new(LocationX, LocationY, LocationZ);
    public UnrealVector ImpactPoint => new(ImpactPointX, ImpactPointY, ImpactPointZ);
    public UnrealVector Normal => new(NormalX, NormalY, NormalZ);
    public UnrealVector ImpactNormal =>
        new(ImpactNormalX, ImpactNormalY, ImpactNormalZ);
}

public partial struct UnrealOverlapRequest
{
    public static UnrealOverlapRequest Sphere(
        UnrealVector center,
        double radius,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors = default) =>
        Create(
            UnrealTraceShape.Sphere,
            center,
            new UnrealVector(radius, 0.0, 0.0),
            UnrealQuaternion.Identity,
            collisionChannel,
            ignoreActors);

    public static UnrealOverlapRequest Box(
        UnrealVector center,
        UnrealVector halfExtent,
        UnrealQuaternion rotation,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors = default) =>
        Create(
            UnrealTraceShape.Box,
            center,
            halfExtent,
            rotation,
            collisionChannel,
            ignoreActors);

    private static UnrealOverlapRequest Create(
        UnrealTraceShape shape,
        UnrealVector center,
        UnrealVector extent,
        UnrealQuaternion rotation,
        uint collisionChannel,
        ReadOnlySpan<UnrealSharedObjectHandle> ignoreActors)
    {
        if (ignoreActors.Length > 4)
        {
            throw new ArgumentOutOfRangeException(
                nameof(ignoreActors),
                "A batch overlap request supports at most four ignored Actors.");
        }
        var request = new UnrealOverlapRequest
        {
            Shape = shape,
            IgnoreActorCount = checked((byte)ignoreActors.Length),
            CollisionChannel = collisionChannel,
            CenterX = center.X,
            CenterY = center.Y,
            CenterZ = center.Z,
            ExtentX = extent.X,
            ExtentY = extent.Y,
            ExtentZ = extent.Z,
            RotationX = rotation.X,
            RotationY = rotation.Y,
            RotationZ = rotation.Z,
            RotationW = rotation.W,
        };
        if (ignoreActors.Length > 0) request.IgnoreActor0 = ignoreActors[0];
        if (ignoreActors.Length > 1) request.IgnoreActor1 = ignoreActors[1];
        if (ignoreActors.Length > 2) request.IgnoreActor2 = ignoreActors[2];
        if (ignoreActors.Length > 3) request.IgnoreActor3 = ignoreActors[3];
        return request;
    }
}

public readonly partial struct UnrealOverlapResult
{
    public bool IsSuccess => Status == UnrealTraceStatus.Success;

    public bool HasOverlap =>
        (Flags & UnrealOverlapResultFlags.HasOverlap) != 0;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
internal struct UnrealGameplayDataTransportTable
{
    public uint AbiVersion;
    public uint TableSize;
    public uint CommandEntrySize;
    public uint EventEntrySize;
    public uint TraceRequestEntrySize;
    public uint TraceResultEntrySize;
    public UnrealGameplayDataCapabilities Capabilities;
    public nint RetainContext;
    public nint ReleaseContext;
    public nint BeginCommandBatch;
    public nint CommitCommandBatch;
    public nint AcquireEvents;
    public nint BeginTraceBatch;
    public nint ExecuteTraceBatch;
    public nint CancelTraceBatch;
    public nint GetPhase;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
internal struct UnrealGameplayDataTransportTableExtended
{
    public uint AbiVersion;
    public uint TableSize;
    public uint CommandEntrySize;
    public uint EventEntrySize;
    public uint TraceRequestEntrySize;
    public uint TraceResultEntrySize;
    public UnrealGameplayDataCapabilities Capabilities;
    public nint RetainContext;
    public nint ReleaseContext;
    public nint BeginCommandBatch;
    public nint CommitCommandBatch;
    public nint AcquireEvents;
    public nint BeginTraceBatch;
    public nint ExecuteTraceBatch;
    public nint CancelTraceBatch;
    public nint GetPhase;
    public ulong LayoutCompatibilityId;
    public uint LayoutRevision;
    public uint MaximumCommandCount;
    public uint MaximumEventCount;
    public uint MaximumTraceCount;
    public nint GetTelemetry;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
internal struct UnrealGameplayDataTransportTableOverlapExtended
{
    public uint AbiVersion;
    public uint TableSize;
    public uint CommandEntrySize;
    public uint EventEntrySize;
    public uint TraceRequestEntrySize;
    public uint TraceResultEntrySize;
    public UnrealGameplayDataCapabilities Capabilities;
    public nint RetainContext;
    public nint ReleaseContext;
    public nint BeginCommandBatch;
    public nint CommitCommandBatch;
    public nint AcquireEvents;
    public nint BeginTraceBatch;
    public nint ExecuteTraceBatch;
    public nint CancelTraceBatch;
    public nint GetPhase;
    public ulong LayoutCompatibilityId;
    public uint LayoutRevision;
    public uint MaximumCommandCount;
    public uint MaximumEventCount;
    public uint MaximumTraceCount;
    public nint GetTelemetry;
    public uint OverlapRequestEntrySize;
    public uint OverlapResultEntrySize;
    public uint MaximumOverlapCount;
    public uint Reserved;
    public nint BeginOverlapBatch;
    public nint ExecuteOverlapBatch;
    public nint CancelOverlapBatch;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
internal struct UnrealGameplayDataTransportTableChannelsExtended
{
    public uint AbiVersion;
    public uint TableSize;
    public uint CommandEntrySize;
    public uint EventEntrySize;
    public uint TraceRequestEntrySize;
    public uint TraceResultEntrySize;
    public UnrealGameplayDataCapabilities Capabilities;
    public nint RetainContext;
    public nint ReleaseContext;
    public nint BeginCommandBatch;
    public nint CommitCommandBatch;
    public nint AcquireEvents;
    public nint BeginTraceBatch;
    public nint ExecuteTraceBatch;
    public nint CancelTraceBatch;
    public nint GetPhase;
    public ulong LayoutCompatibilityId;
    public uint LayoutRevision;
    public uint MaximumCommandCount;
    public uint MaximumEventCount;
    public uint MaximumTraceCount;
    public nint GetTelemetry;
    public uint OverlapRequestEntrySize;
    public uint OverlapResultEntrySize;
    public uint MaximumOverlapCount;
    public uint Reserved;
    public nint BeginOverlapBatch;
    public nint ExecuteOverlapBatch;
    public nint CancelOverlapBatch;
    public uint GeneratedChannelViewSize;
    public uint MaximumGeneratedEventCount;
    public ulong MaximumGeneratedChannelBytes;
    public nint AcquireGeneratedEvents;
}

public static partial class UnrealGameplayDataAbi
{
    public const int TransportTableSize = 104;
    public const int ExtendedTransportTableSize = 136;
    public const int OverlapTransportTableSize = 176;
    public const int ChannelsExtendedTransportTableSize = 200;
}

internal interface IUnrealGameplayDataTransport
{
    bool SupportsGameplayData { get; }
    bool BeginCommandBatch(uint capacity, out UnrealCommandBatchView view);
    bool CommitCommandBatch(ulong token, uint count);
    bool AcquireEvents(out UnrealGameplayEventView view);
    bool BeginTraceBatch(uint capacity, out UnrealTraceRequestView view);
    bool ExecuteTraceBatch(
        ulong token,
        uint count,
        out UnrealTraceResultView view);
    void CancelTraceBatch(ulong token);
    bool GetPhase(out UnrealGameplayDataPhase phase, out ulong frameNumber);
}

internal interface IUnrealOverlapDataTransport
{
    bool SupportsOverlapData { get; }
    bool BeginOverlapBatch(uint capacity, out UnrealOverlapRequestView view);
    bool ExecuteOverlapBatch(
        ulong token,
        uint count,
        out UnrealOverlapResultView view);
    void CancelOverlapBatch(ulong token);
}

public ref struct UnrealCommandBatch
{
    private readonly IUnrealGameplayDataTransport _transport;
    private readonly ulong _token;
    private bool _committed;

    internal unsafe UnrealCommandBatch(
        IUnrealGameplayDataTransport transport,
        UnrealCommandBatchView view)
    {
        _transport = transport;
        _token = view.BatchToken;
        WorldHostId = view.WorldHostId;
        FrameNumber = view.FrameNumber;
        FirstSequenceId = view.FirstSequenceId;
        Commands = new Span<UnrealCommand>(
            (void*)view.Commands,
            checked((int)view.CommandCapacity));
        _committed = false;
    }

    public ulong WorldHostId { get; }
    public ulong FrameNumber { get; }
    public ulong FirstSequenceId { get; }
    public Span<UnrealCommand> Commands { get; }

    public void Commit(int commandCount = -1)
    {
        if (_committed)
        {
            throw new InvalidOperationException("The command batch is already committed.");
        }
        int count = commandCount < 0 ? Commands.Length : commandCount;
        if ((uint)count > (uint)Commands.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(commandCount));
        }
        if (!_transport.CommitCommandBatch(_token, checked((uint)count)))
        {
            throw new InvalidOperationException(
                "The native World rejected the command batch commit.");
        }
        _committed = true;
    }

    public void Dispose()
    {
        if (!_committed)
        {
            _transport.CommitCommandBatch(_token, 0);
            _committed = true;
        }
    }
}

public readonly ref struct UnrealGameplayEventSnapshot
{
    private readonly ReadOnlySpan<UnrealGameplayEvent> _events;

    internal UnrealGameplayEventSnapshot(
        ulong worldHostId,
        ulong frameNumber,
        ulong droppedEventCount,
        ReadOnlySpan<UnrealGameplayEvent> events)
    {
        WorldHostId = worldHostId;
        FrameNumber = frameNumber;
        DroppedEventCount = droppedEventCount;
        _events = events;
    }

    public ulong WorldHostId { get; }
    public ulong FrameNumber { get; }
    public ulong DroppedEventCount { get; }
    public ReadOnlySpan<UnrealGameplayEvent> Events => _events;
}

public ref struct UnrealTraceBatch
{
    private readonly IUnrealGameplayDataTransport _transport;
    private readonly ulong _token;
    private bool _finished;

    internal unsafe UnrealTraceBatch(
        IUnrealGameplayDataTransport transport,
        UnrealTraceRequestView view)
    {
        _transport = transport;
        _token = view.BatchToken;
        WorldHostId = view.WorldHostId;
        FrameNumber = view.FrameNumber;
        Requests = new Span<UnrealTraceRequest>(
            (void*)view.Requests,
            checked((int)view.RequestCapacity));
        _finished = false;
    }

    public ulong WorldHostId { get; }
    public ulong FrameNumber { get; }
    public Span<UnrealTraceRequest> Requests { get; }

    public unsafe ReadOnlySpan<UnrealTraceResult> Execute(int requestCount = -1)
    {
        if (_finished)
        {
            throw new InvalidOperationException("The trace batch is already completed.");
        }
        int count = requestCount < 0 ? Requests.Length : requestCount;
        if ((uint)count > (uint)Requests.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(requestCount));
        }
        if (!_transport.ExecuteTraceBatch(
                _token,
                checked((uint)count),
                out UnrealTraceResultView view))
        {
            throw new InvalidOperationException(
                "The native World rejected the trace batch execution.");
        }
        UnrealWorldDataPlane.ValidateTraceResultView(view, WorldHostId, _token);
        _finished = true;
        return new ReadOnlySpan<UnrealTraceResult>(
            (void*)view.Results,
            checked((int)view.ResultCount));
    }

    public void Dispose()
    {
        if (!_finished)
        {
            _transport.CancelTraceBatch(_token);
            _finished = true;
        }
    }
}

public ref struct UnrealOverlapBatch
{
    private readonly IUnrealOverlapDataTransport _transport;
    private readonly ulong _token;
    private bool _finished;

    internal unsafe UnrealOverlapBatch(
        IUnrealOverlapDataTransport transport,
        UnrealOverlapRequestView view)
    {
        _transport = transport;
        _token = view.BatchToken;
        WorldHostId = view.WorldHostId;
        FrameNumber = view.FrameNumber;
        Requests = new Span<UnrealOverlapRequest>(
            (void*)view.Requests,
            checked((int)view.RequestCapacity));
        _finished = false;
    }

    public ulong WorldHostId { get; }
    public ulong FrameNumber { get; }
    public Span<UnrealOverlapRequest> Requests { get; }

    public unsafe ReadOnlySpan<UnrealOverlapResult> Execute(int requestCount = -1)
    {
        if (_finished)
        {
            throw new InvalidOperationException("The overlap batch is already completed.");
        }
        int count = requestCount < 0 ? Requests.Length : requestCount;
        if ((uint)count > (uint)Requests.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(requestCount));
        }
        if (!_transport.ExecuteOverlapBatch(
                _token,
                checked((uint)count),
                out UnrealOverlapResultView view))
        {
            throw new InvalidOperationException(
                "The native World rejected the overlap batch execution.");
        }
        UnrealWorldDataPlane.ValidateOverlapResultView(view, WorldHostId, _token);
        _finished = true;
        return new ReadOnlySpan<UnrealOverlapResult>(
            (void*)view.Results,
            checked((int)view.ResultCount));
    }

    public void Dispose()
    {
        if (!_finished)
        {
            _transport.CancelOverlapBatch(_token);
            _finished = true;
        }
    }
}
