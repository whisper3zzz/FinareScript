using System.Runtime.InteropServices;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealGameplayDataAbiTests
{
    [Fact]
    public void LayoutMatchesNativeGameplayDataContract()
    {
        Assert.Equal(
            UnrealGameplayDataAbi.CommandEntrySize,
            Marshal.SizeOf<UnrealCommand>());
        Assert.Equal(
            UnrealGameplayDataAbi.CommandBatchViewSize,
            Marshal.SizeOf<UnrealCommandBatchView>());
        Assert.Equal(
            UnrealGameplayDataAbi.EventEntrySize,
            Marshal.SizeOf<UnrealGameplayEvent>());
        Assert.Equal(
            UnrealGameplayDataAbi.EventViewSize,
            Marshal.SizeOf<UnrealGameplayEventView>());
        Assert.Equal(
            UnrealGameplayDataAbi.TraceRequestEntrySize,
            Marshal.SizeOf<UnrealTraceRequest>());
        Assert.Equal(
            UnrealGameplayDataAbi.TraceResultEntrySize,
            Marshal.SizeOf<UnrealTraceResult>());
        Assert.Equal(
            UnrealGameplayDataAbi.TraceRequestViewSize,
            Marshal.SizeOf<UnrealTraceRequestView>());
        Assert.Equal(
            UnrealGameplayDataAbi.TraceResultViewSize,
            Marshal.SizeOf<UnrealTraceResultView>());
        Assert.Equal(
            UnrealGameplayDataAbi.OverlapRequestEntrySize,
            Marshal.SizeOf<UnrealOverlapRequest>());
        Assert.Equal(
            UnrealGameplayDataAbi.OverlapResultEntrySize,
            Marshal.SizeOf<UnrealOverlapResult>());
        Assert.Equal(
            UnrealGameplayDataAbi.OverlapRequestViewSize,
            Marshal.SizeOf<UnrealOverlapRequestView>());
        Assert.Equal(
            UnrealGameplayDataAbi.OverlapResultViewSize,
            Marshal.SizeOf<UnrealOverlapResultView>());
        Assert.Equal(
            UnrealGameplayDataAbi.TransportTableSize,
            Marshal.SizeOf<UnrealGameplayDataTransportTable>());
        Assert.Equal(
            UnrealGameplayDataAbi.ExtendedTransportTableSize,
            Marshal.SizeOf<UnrealGameplayDataTransportTableExtended>());
        Assert.Equal(
            UnrealGameplayDataAbi.OverlapTransportTableSize,
            Marshal.SizeOf<UnrealGameplayDataTransportTableOverlapExtended>());
        Assert.Equal(
            UnrealGameplayDataAbi.ChannelsExtendedTransportTableSize,
            Marshal.SizeOf<UnrealGameplayDataTransportTableChannelsExtended>());
        Assert.Equal(
            UnrealGameplayDataAbi.BufferedGameplayEventEntrySize,
            Marshal.SizeOf<UnrealBufferedGameplayEvent>());
        Assert.Equal(
            UnrealGameplayDataAbi.TelemetrySize,
            Marshal.SizeOf<UnrealGameplayDataTelemetry>());
        Assert.Equal(
            56,
            Marshal.OffsetOf<UnrealGameplayDataTelemetry>(
                nameof(UnrealGameplayDataTelemetry.TotalCommittedCommandCount))
                .ToInt32());
        Assert.Equal(
            116,
            Marshal.OffsetOf<UnrealGameplayDataTelemetry>(
                nameof(UnrealGameplayDataTelemetry.Phase))
                .ToInt32());
        Assert.Equal(
            120,
            Marshal.OffsetOf<UnrealGameplayDataTelemetry>(
                nameof(UnrealGameplayDataTelemetry.OverlapOverflowCount))
                .ToInt32());
        Assert.Equal(
            144,
            Marshal.OffsetOf<UnrealGameplayDataTelemetry>(
                nameof(UnrealGameplayDataTelemetry.NativePreActorTickCount))
                .ToInt32());
        Assert.Equal(
            184,
            Marshal.OffsetOf<UnrealGameplayDataTelemetry>(
                nameof(UnrealGameplayDataTelemetry.NativePostActorTickNanoseconds))
                .ToInt32());
    }

    [Fact]
    public void WritesCommandsAndReleasesUncommittedReservation()
    {
        using var transport = new FixtureGameplayTransport(worldHostId: 41);
        var plane = new UnrealWorldDataPlane(transport, expectedWorldHostId: 41);
        var actor = new UnrealSharedObjectHandle(
            41,
            UnrealObjectHandle.Create(3, 7).Value);

        using (UnrealCommandBatch batch = plane.BeginCommands(2))
        {
            batch.Commands[0] = UnrealCommand.SetActorVelocity(
                actor,
                new UnrealVector(10.0, 20.0, 30.0));
            batch.Commands[1] = UnrealCommand.DestroyActor(actor);
            batch.Commit();
        }

        Assert.True(plane.SupportsGameplayData);
        Assert.Equal(UnrealGameplayDataPhase.ManagedTick, plane.GameplayPhase);
        Assert.Equal(9UL, plane.GameplayFrameNumber);
        Assert.Equal(2U, transport.LastCommittedCount);
        Assert.Equal(UnrealCommandType.SetActorVelocity, transport.Commands[0].Type);
        Assert.Equal(30.0, transport.Commands[0].Vector0Z);
        Assert.Equal(UnrealCommandType.DestroyActor, transport.Commands[1].Type);

        using (UnrealCommandBatch ignored = plane.BeginCommands(1))
        {
        }
        Assert.Equal(0U, transport.LastCommittedCount);
    }

    [Fact]
    public void ReadsEventsAndExecutesThreeShapeTraceBatch()
    {
        using var transport = new FixtureGameplayTransport(worldHostId: 73);
        var plane = new UnrealWorldDataPlane(transport, expectedWorldHostId: 73);

        UnrealGameplayEventSnapshot events = plane.AcquireEvents();
        Assert.Empty(events.Events.ToArray());
        Assert.Equal(5UL, events.DroppedEventCount);

        using UnrealTraceBatch batch = plane.BeginTraceBatch(3);
        batch.Requests[0] = UnrealTraceRequest.Line(
            UnrealVector.Zero,
            new UnrealVector(100.0, 0.0, 0.0),
            collisionChannel: 3);
        batch.Requests[1] = UnrealTraceRequest.Sphere(
            UnrealVector.Zero,
            new UnrealVector(100.0, 0.0, 0.0),
            radius: 25.0,
            collisionChannel: 3);
        batch.Requests[2] = UnrealTraceRequest.Box(
            UnrealVector.Zero,
            new UnrealVector(100.0, 0.0, 0.0),
            new UnrealVector(10.0, 20.0, 30.0),
            UnrealQuaternion.Identity,
            collisionChannel: 3);

        ReadOnlySpan<UnrealTraceResult> results = batch.Execute();

        Assert.Equal(3, results.Length);
        Assert.Equal(3U, transport.LastTraceCount);
        Assert.Equal(UnrealTraceShape.Line, transport.Requests[0].Shape);
        Assert.Equal(UnrealTraceShape.Sphere, transport.Requests[1].Shape);
        Assert.Equal(25.0, transport.Requests[1].ExtentX);
        Assert.Equal(UnrealTraceShape.Box, transport.Requests[2].Shape);
        Assert.Equal(30.0, transport.Requests[2].ExtentZ);
    }

    [Fact]
    public void ExecutesSchemaGeneratedSphereAndBoxOverlapBatch()
    {
        using var transport = new FixtureGameplayTransport(worldHostId: 97);
        var plane = new UnrealWorldDataPlane(transport, expectedWorldHostId: 97);

        Assert.True(plane.SupportsOverlapQueries);
        using UnrealOverlapBatch batch = plane.BeginOverlapBatch(2);
        batch.Requests[0] = UnrealOverlapRequest.Sphere(
            new UnrealVector(10.0, 20.0, 30.0),
            radius: 50.0,
            collisionChannel: 3);
        batch.Requests[1] = UnrealOverlapRequest.Box(
            new UnrealVector(40.0, 50.0, 60.0),
            new UnrealVector(7.0, 8.0, 9.0),
            UnrealQuaternion.Identity,
            collisionChannel: 3);

        ReadOnlySpan<UnrealOverlapResult> results = batch.Execute();

        Assert.Equal(2, results.Length);
        Assert.Equal(2U, transport.LastOverlapCount);
        Assert.Equal(UnrealTraceShape.Sphere, transport.OverlapRequests[0].Shape);
        Assert.Equal(50.0, transport.OverlapRequests[0].ExtentX);
        Assert.Equal(UnrealTraceShape.Box, transport.OverlapRequests[1].Shape);
        Assert.Equal(9.0, transport.OverlapRequests[1].ExtentZ);
    }

    [Fact]
    public void ValidatesSchemaGeneratedCapacityAndOrderingTelemetry()
    {
        using var transport = new FixtureGameplayTransport(worldHostId: 113);
        var plane = new UnrealWorldDataPlane(transport, expectedWorldHostId: 113);

        UnrealSharedDataTelemetry shared = plane.GetSharedDataTelemetry();
        UnrealGameplayDataTelemetry gameplay = plane.GetGameplayDataTelemetry();

        Assert.Equal(UnrealDataPlaneLayout.Revision, shared.SchemaRevision);
        Assert.Equal(UnrealDataPlaneLayout.CompatibilityId, shared.CompatibilityId);
        Assert.Equal(UnrealSharedDataAbi.MaximumTransformSnapshotCount,
            shared.MaximumEntryCount);
        Assert.Equal(2UL, gameplay.CommandOverflowCount);
        Assert.Equal(5UL, gameplay.EventOverflowCount);
        Assert.Equal(3UL, gameplay.TraceOverflowCount);
        Assert.Equal(4UL, gameplay.OverlapOverflowCount);
        Assert.Equal(17UL, gameplay.LastCommittedSequenceId);
        Assert.Equal(16UL, gameplay.LastExecutedSequenceId);
    }

    [Fact]
    public void ReadsGeneratedSnapshotAndBufferedEventsWithoutCopying()
    {
        using var transport = new FixtureGameplayTransport(worldHostId: 127);
        var plane = new UnrealWorldDataPlane(transport, expectedWorldHostId: 127);

        UnrealGeneratedDataSnapshot<UnrealFixedValueCollectionSnapshot> snapshot =
            plane.AcquireGeneratedSnapshot<UnrealFixedValueCollectionSnapshot>(
                UnrealSharedDataAbi.FixedValueCollectionSchemaId);
        UnrealGeneratedDataSnapshot<UnrealBufferedGameplayEvent> events =
            plane.AcquireGeneratedEvents<UnrealBufferedGameplayEvent>(
                UnrealGameplayDataAbi.BufferedGameplayEventSchemaId);

        Assert.True(plane.SupportsGeneratedSnapshots);
        Assert.True(plane.SupportsGeneratedEvents);
        Assert.Equal(21UL, snapshot.PublicationId);
        Assert.Equal(2, snapshot.Entries.Length);
        Assert.Equal(new UnrealVector(1.0, 2.0, 3.0), snapshot.Entries[0].Vector);
        Assert.Equal(4U, snapshot.Entries[0].ValueCount);
        Assert.Equal(31UL, events.PublicationId);
        Assert.Equal(2, events.Entries.Length);
        Assert.Equal(101UL, events.Entries[0].EventId);
        Assert.Equal(1.5, events.Entries[0].Weight);

        transport.SetFirstSnapshotSequence(99);
        Assert.Equal(99UL, snapshot.Entries[0].SequenceId);
        Assert.Throws<InvalidOperationException>(() => AcquireWrongRow(plane));

        static void AcquireWrongRow(UnrealWorldDataPlane dataPlane)
        {
            _ = dataPlane.AcquireGeneratedSnapshot<UnrealBufferedGameplayEvent>(
                UnrealSharedDataAbi.FixedValueCollectionSchemaId).PublicationId;
        }
    }

    private sealed unsafe class FixtureGameplayTransport :
        IUnrealSharedSnapshotTransport,
        IUnrealGameplayDataTransport,
        IUnrealOverlapDataTransport,
        IUnrealDataPlaneTelemetryTransport,
        IUnrealGeneratedDataTransport,
        IDisposable
    {
        private readonly ulong _worldHostId;
        private readonly nint _commands;
        private readonly nint _requests;
        private readonly nint _results;
        private readonly nint _overlapRequests;
        private readonly nint _overlapResults;
        private readonly nint _generatedSnapshots;
        private readonly nint _generatedEvents;
        private ulong _nextToken = 1;

        public FixtureGameplayTransport(ulong worldHostId)
        {
            _worldHostId = worldHostId;
            _commands = Allocate<UnrealCommand>(4);
            _requests = Allocate<UnrealTraceRequest>(4);
            _results = Allocate<UnrealTraceResult>(4);
            _overlapRequests = Allocate<UnrealOverlapRequest>(4);
            _overlapResults = Allocate<UnrealOverlapResult>(4);
            _generatedSnapshots = Allocate<UnrealFixedValueCollectionSnapshot>(2);
            _generatedEvents = Allocate<UnrealBufferedGameplayEvent>(2);
            ((UnrealFixedValueCollectionSnapshot*)_generatedSnapshots)[0] = new(
                1,
                new UnrealVector(1.0, 2.0, 3.0),
                new[] { 10, 20, 30, 40 },
                new[] { new KeyValuePair<int, int>(7, 70) });
            ((UnrealFixedValueCollectionSnapshot*)_generatedSnapshots)[1] = new(
                2,
                new UnrealVector(4.0, 5.0, 6.0),
                new[] { 50, 60 },
                ReadOnlySpan<KeyValuePair<int, int>>.Empty);
            var context = new UnrealSharedObjectHandle(
                worldHostId,
                UnrealObjectHandle.Create(2, 3).Value);
            ((UnrealBufferedGameplayEvent*)_generatedEvents)[0] =
                new(10, 101, 5, 1, 1.5, context);
            ((UnrealBufferedGameplayEvent*)_generatedEvents)[1] =
                new(11, 102, 6, 0, 2.5, context);
        }

        public bool SupportsSharedData => false;
        public bool SupportsGameplayData => true;
        public bool SupportsOverlapData => true;
        public bool SupportsGeneratedSnapshots => true;
        public bool SupportsGeneratedEvents => true;
        public uint LastCommittedCount { get; private set; }
        public uint LastTraceCount { get; private set; }
        public uint LastOverlapCount { get; private set; }
        public Span<UnrealCommand> Commands => new((void*)_commands, 4);
        public Span<UnrealTraceRequest> Requests => new((void*)_requests, 4);
        public Span<UnrealOverlapRequest> OverlapRequests =>
            new((void*)_overlapRequests, 4);

        public bool TryAcquireTransformSnapshot(out UnrealSharedSnapshotView view)
        {
            view = default;
            return false;
        }

        public bool TryAcquireGeneratedSnapshot(
            ulong schemaId,
            uint entrySize,
            out UnrealGeneratedDataView view)
        {
            view = new UnrealGeneratedDataView
            {
                AbiVersion = UnrealSharedDataAbi.Version,
                ViewSize = UnrealSharedDataAbi.GeneratedChannelViewSize,
                SchemaId = schemaId,
                WorldHostId = _worldHostId,
                PublicationId = 21,
                Entries = _generatedSnapshots,
                EntryCount = 2,
                EntryCapacity = 2,
                EntrySize = entrySize,
                Flags = UnrealGeneratedDataFlags.BorrowedUntilNextPublish |
                    UnrealGeneratedDataFlags.Snapshot,
            };
            return schemaId == UnrealSharedDataAbi.FixedValueCollectionSchemaId &&
                entrySize == UnrealSharedDataAbi.FixedValueCollectionEntrySize;
        }

        public bool TryAcquireGeneratedEvents(
            ulong schemaId,
            uint entrySize,
            out UnrealGeneratedDataView view)
        {
            view = new UnrealGeneratedDataView
            {
                AbiVersion = UnrealSharedDataAbi.Version,
                ViewSize = UnrealSharedDataAbi.GeneratedChannelViewSize,
                SchemaId = schemaId,
                WorldHostId = _worldHostId,
                PublicationId = 31,
                Entries = _generatedEvents,
                EntryCount = 2,
                EntryCapacity = 2,
                EntrySize = entrySize,
                Flags = UnrealGeneratedDataFlags.BorrowedUntilNextPublish |
                    UnrealGeneratedDataFlags.Events,
            };
            return schemaId == UnrealGameplayDataAbi.BufferedGameplayEventSchemaId &&
                entrySize == UnrealGameplayDataAbi.BufferedGameplayEventEntrySize;
        }

        public void SetFirstSnapshotSequence(ulong sequenceId)
        {
            ((ulong*)_generatedSnapshots)[0] = sequenceId;
        }

        public bool TryGetSharedDataTelemetry(
            out UnrealSharedDataTelemetry telemetry)
        {
            telemetry = new UnrealSharedDataTelemetry
            {
                SchemaRevision = UnrealDataPlaneLayout.Revision,
                StructSize = UnrealSharedDataAbi.TelemetrySize,
                CompatibilityId = UnrealDataPlaneLayout.CompatibilityId,
                WorldHostId = _worldHostId,
                PublicationGeneration = 9,
                TotalPublishedEntryCount = 1,
                PublishedEntryCount = 1,
                MaximumEntryCount =
                    UnrealSharedDataAbi.MaximumTransformSnapshotCount,
            };
            return true;
        }

        public bool TryGetGameplayDataTelemetry(
            out UnrealGameplayDataTelemetry telemetry)
        {
            telemetry = new UnrealGameplayDataTelemetry
            {
                SchemaRevision = UnrealDataPlaneLayout.Revision,
                StructSize = UnrealGameplayDataAbi.TelemetrySize,
                CompatibilityId = UnrealDataPlaneLayout.CompatibilityId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                CommandOverflowCount = 2,
                EventOverflowCount = 5,
                TraceOverflowCount = 3,
                OverlapOverflowCount = 4,
                LastCommittedSequenceId = 17,
                LastExecutedSequenceId = 16,
                MaximumCommandCount = UnrealGameplayDataAbi.MaximumCommandCount,
                MaximumEventCount = UnrealGameplayDataAbi.MaximumEventCount,
                MaximumTraceCount = UnrealGameplayDataAbi.MaximumTraceCount,
                MaximumOverlapCount = UnrealGameplayDataAbi.MaximumOverlapCount,
                Phase = (uint)UnrealGameplayDataPhase.ManagedTick,
            };
            return true;
        }

        public bool BeginCommandBatch(uint capacity, out UnrealCommandBatchView view)
        {
            ulong token = _nextToken++;
            view = new UnrealCommandBatchView
            {
                AbiVersion = UnrealGameplayDataAbi.Version,
                ViewSize = UnrealGameplayDataAbi.CommandBatchViewSize,
                SchemaId = UnrealGameplayDataAbi.CommandSchemaId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                BatchToken = token,
                FirstSequenceId = token * 10,
                Commands = _commands,
                CommandCapacity = capacity,
                CommandEntrySize = UnrealGameplayDataAbi.CommandEntrySize,
            };
            return capacity <= 4;
        }

        public bool CommitCommandBatch(ulong token, uint count)
        {
            LastCommittedCount = count;
            return token != 0 && count <= 4;
        }

        public bool AcquireEvents(out UnrealGameplayEventView view)
        {
            view = new UnrealGameplayEventView
            {
                AbiVersion = UnrealGameplayDataAbi.Version,
                ViewSize = UnrealGameplayDataAbi.EventViewSize,
                SchemaId = UnrealGameplayDataAbi.EventSchemaId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                Events = nint.Zero,
                EventCount = 0,
                EventCapacity = 0,
                EventEntrySize = UnrealGameplayDataAbi.EventEntrySize,
                DroppedEventCount = 5,
            };
            return true;
        }

        public bool BeginTraceBatch(uint capacity, out UnrealTraceRequestView view)
        {
            ulong token = _nextToken++;
            view = new UnrealTraceRequestView
            {
                AbiVersion = UnrealGameplayDataAbi.Version,
                ViewSize = UnrealGameplayDataAbi.TraceRequestViewSize,
                SchemaId = UnrealGameplayDataAbi.TraceRequestSchemaId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                BatchToken = token,
                Requests = _requests,
                RequestCapacity = capacity,
                RequestEntrySize = UnrealGameplayDataAbi.TraceRequestEntrySize,
            };
            return capacity <= 4;
        }

        public bool ExecuteTraceBatch(
            ulong token,
            uint count,
            out UnrealTraceResultView view)
        {
            LastTraceCount = count;
            view = new UnrealTraceResultView
            {
                AbiVersion = UnrealGameplayDataAbi.Version,
                ViewSize = UnrealGameplayDataAbi.TraceResultViewSize,
                SchemaId = UnrealGameplayDataAbi.TraceResultSchemaId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                BatchToken = token,
                Results = _results,
                ResultCount = count,
                ResultCapacity = count,
                ResultEntrySize = UnrealGameplayDataAbi.TraceResultEntrySize,
            };
            return token != 0 && count <= 4;
        }

        public void CancelTraceBatch(ulong token)
        {
        }

        public bool BeginOverlapBatch(
            uint capacity,
            out UnrealOverlapRequestView view)
        {
            ulong token = _nextToken++;
            view = new UnrealOverlapRequestView
            {
                AbiVersion = UnrealGameplayDataAbi.Version,
                ViewSize = UnrealGameplayDataAbi.OverlapRequestViewSize,
                SchemaId = UnrealGameplayDataAbi.OverlapRequestSchemaId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                BatchToken = token,
                Requests = _overlapRequests,
                RequestCapacity = capacity,
                RequestEntrySize = UnrealGameplayDataAbi.OverlapRequestEntrySize,
            };
            return capacity <= 4;
        }

        public bool ExecuteOverlapBatch(
            ulong token,
            uint count,
            out UnrealOverlapResultView view)
        {
            LastOverlapCount = count;
            view = new UnrealOverlapResultView
            {
                AbiVersion = UnrealGameplayDataAbi.Version,
                ViewSize = UnrealGameplayDataAbi.OverlapResultViewSize,
                SchemaId = UnrealGameplayDataAbi.OverlapResultSchemaId,
                WorldHostId = _worldHostId,
                FrameNumber = 9,
                BatchToken = token,
                Results = _overlapResults,
                ResultCount = count,
                ResultCapacity = count,
                ResultEntrySize = UnrealGameplayDataAbi.OverlapResultEntrySize,
            };
            return token != 0 && count <= 4;
        }

        public void CancelOverlapBatch(ulong token)
        {
        }

        public bool GetPhase(
            out UnrealGameplayDataPhase phase,
            out ulong frameNumber)
        {
            phase = UnrealGameplayDataPhase.ManagedTick;
            frameNumber = 9;
            return true;
        }

        public void Dispose()
        {
            NativeMemory.AlignedFree((void*)_commands);
            NativeMemory.AlignedFree((void*)_requests);
            NativeMemory.AlignedFree((void*)_results);
            NativeMemory.AlignedFree((void*)_overlapRequests);
            NativeMemory.AlignedFree((void*)_overlapResults);
            NativeMemory.AlignedFree((void*)_generatedSnapshots);
            NativeMemory.AlignedFree((void*)_generatedEvents);
        }

        private static nint Allocate<T>(nuint count) where T : unmanaged
        {
            void* memory = NativeMemory.AlignedAlloc(
                checked((nuint)sizeof(T) * count),
                8);
            if (memory == null)
            {
                throw new OutOfMemoryException();
            }
            NativeMemory.Clear(memory, checked((nuint)sizeof(T) * count));
            return (nint)memory;
        }
    }
}
