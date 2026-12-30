#pragma once

#include "CoreMinimal.h"
#include "FinareSharedDataPlane.h"

#include <type_traits>

class UWorld;

using FFinareBeginCommandBatch = uint8 (*)(
	void*, uint32, FFinareCommandBatchView*);
using FFinareCommitCommandBatch = uint8 (*)(void*, uint64, uint32);
using FFinareAcquireGameplayEvents = uint8 (*)(
	void*, FFinareGameplayEventView*);
using FFinareBeginTraceBatch = uint8 (*)(
	void*, uint32, FFinareTraceRequestView*);
using FFinareExecuteTraceBatch = uint8 (*)(
	void*, uint64, uint32, FFinareTraceResultView*);
using FFinareCancelTraceBatch = void (*)(void*, uint64);
using FFinareGetGameplayPhase = uint8 (*)(void*, uint8*, uint64*);
using FFinareGetGameplayDataTelemetry = uint8 (*)(
	void*, FFinareGameplayDataTelemetry*, uint32);
using FFinareBeginOverlapBatch = uint8 (*)(
	void*, uint32, FFinareOverlapRequestView*);
using FFinareExecuteOverlapBatch = uint8 (*)(
	void*, uint64, uint32, FFinareOverlapResultView*);
using FFinareCancelOverlapBatch = void (*)(void*, uint64);
using FFinareAcquireGeneratedEvents = uint8 (*)(
	void*, uint64, uint32, FFinareGeneratedDataView*);

struct alignas(8) FFinareGameplayDataTransport
{
	uint32 AbiVersion = UE::Finare::GameplayData::AbiVersion;
	uint32 TableSize = 0;
	uint32 CommandEntrySize = 0;
	uint32 EventEntrySize = 0;
	uint32 TraceRequestEntrySize = 0;
	uint32 TraceResultEntrySize = 0;
	uint64 Capabilities = 0;
	FFinareSharedRetainContext RetainContext = nullptr;
	FFinareSharedReleaseContext ReleaseContext = nullptr;
	FFinareBeginCommandBatch BeginCommandBatch = nullptr;
	FFinareCommitCommandBatch CommitCommandBatch = nullptr;
	FFinareAcquireGameplayEvents AcquireEvents = nullptr;
	FFinareBeginTraceBatch BeginTraceBatch = nullptr;
	FFinareExecuteTraceBatch ExecuteTraceBatch = nullptr;
	FFinareCancelTraceBatch CancelTraceBatch = nullptr;
	FFinareGetGameplayPhase GetPhase = nullptr;
	uint64 LayoutCompatibilityId = 0;
	uint32 LayoutRevision = 0;
	uint32 MaximumCommandCount = 0;
	uint32 MaximumEventCount = 0;
	uint32 MaximumTraceCount = 0;
	FFinareGetGameplayDataTelemetry GetTelemetry = nullptr;
	uint32 OverlapRequestEntrySize = 0;
	uint32 OverlapResultEntrySize = 0;
	uint32 MaximumOverlapCount = 0;
	uint32 Reserved = 0;
	FFinareBeginOverlapBatch BeginOverlapBatch = nullptr;
	FFinareExecuteOverlapBatch ExecuteOverlapBatch = nullptr;
	FFinareCancelOverlapBatch CancelOverlapBatch = nullptr;
	uint32 GeneratedChannelViewSize = 0;
	uint32 MaximumGeneratedEventCount = 0;
	uint64 MaximumGeneratedChannelBytes = 0;
	FFinareAcquireGeneratedEvents AcquireGeneratedEvents = nullptr;
};

class FINARERUNTIME_API FFinareGameplayDataPlane final
{
public:
	FFinareGameplayDataPlane(
		UWorld& InWorld,
		FFinareObjectRegistry& InObjectRegistry,
		uint64 InWorldHostId);
	~FFinareGameplayDataPlane();

	void BeginFrame();
	void EndFrame();
	void Shutdown();

	bool BeginCommandBatch(uint32 Capacity, FFinareCommandBatchView& OutView);
	bool CommitCommandBatch(uint64 BatchToken, uint32 CommandCount);
	bool AcquireEvents(FFinareGameplayEventView& OutView) const;
	bool QueueGeneratedEvents(
		uint64 SchemaId,
		uint32 EntrySize,
		const void* Entries,
		uint32 EntryCount);
	bool AcquireGeneratedEvents(
		uint64 SchemaId,
		uint32 EntrySize,
		FFinareGeneratedDataView& OutView) const;
	bool BeginTraceBatch(uint32 Capacity, FFinareTraceRequestView& OutView);
	bool ExecuteTraceBatch(
		uint64 BatchToken,
		uint32 RequestCount,
		FFinareTraceResultView& OutView);
	void CancelTraceBatch(uint64 BatchToken);
	bool BeginOverlapBatch(
		uint32 Capacity,
		FFinareOverlapRequestView& OutView);
	bool ExecuteOverlapBatch(
		uint64 BatchToken,
		uint32 RequestCount,
		FFinareOverlapResultView& OutView);
	void CancelOverlapBatch(uint64 BatchToken);

	EFinareGameplayDataPhase GetPhase() const;
	uint64 GetFrameNumber() const;
	bool GetTelemetry(FFinareGameplayDataTelemetry& OutTelemetry) const;

private:
	struct FCommandReservation
	{
		uint64 Token = 0;
		uint64 FirstSequenceId = 0;
		uint32 Offset = 0;
		uint32 Capacity = 0;
		uint32 Count = 0;
		bool bCommitted = false;
	};

	struct FGeneratedEventChannel
	{
		uint32 EntrySize = 0;
		uint64 PublicationId = 0;
		uint64 DroppedEntryCount = 0;
		int32 ActiveBufferIndex = 0;
		TArray<uint8> Buffers[2];
		uint32 EntryCounts[2] = {0, 0};
		TArray<uint8> PendingBytes;
		uint32 PendingEntryCount = 0;
	};

	bool IsManagedPhase() const;
	void PublishPendingEvents();
	void PublishPendingGeneratedEvents();
	void ExecuteCommittedCommands();
	FFinareGameplayEvent ExecuteCommand(FFinareCommand& Command);
	void QueueEvent(
		const FFinareGameplayEvent& Event,
		FFinareObjectHandle OwnedArgument = {});
	EFinareCommandStatus ResolveObject(
		const FFinareSharedObjectHandle& Handle,
		UClass* ExpectedClass,
		UObject*& OutObject,
		bool bAllowNull = false) const;
	FFinareSharedObjectHandle RegisterEventObject(
		UObject* Object,
		FFinareObjectHandle& OutOwnedHandle);
	FFinareTraceResult ExecuteTrace(
		const FFinareTraceRequest& Request);
	FFinareOverlapResult ExecuteOverlap(
		const FFinareOverlapRequest& Request);

	TWeakObjectPtr<UWorld> World;
	FFinareObjectRegistry* ObjectRegistry = nullptr;
	uint64 WorldHostId = 0;
	uint64 FrameNumber = 0;
	uint64 NextBatchToken = 1;
	uint64 NextSequenceId = 1;
	uint64 CommandOverflowCount = 0;
	uint64 TraceOverflowCount = 0;
	uint64 OverlapOverflowCount = 0;
	uint64 TotalCommittedCommandCount = 0;
	uint64 TotalExecutedCommandCount = 0;
	uint64 TotalExecutedTraceCount = 0;
	uint64 TotalExecutedOverlapCount = 0;
	uint64 LastCommittedSequenceId = 0;
	uint64 LastExecutedSequenceId = 0;
	uint64 LastPublishedEventFrame = 0;
	uint64 NativePreActorTickCount = 0;
	uint64 NativePreActorTickNanoseconds = 0;
	uint64 ManagedTickCount = 0;
	uint64 ManagedTickNanoseconds = 0;
	uint64 NativePostActorTickCount = 0;
	uint64 NativePostActorTickNanoseconds = 0;
	uint64 ManagedTickStartedCycles = 0;
	EFinareGameplayDataPhase Phase =
		EFinareGameplayDataPhase::Idle;

	TArray<FFinareCommand> Commands;
	TArray<FCommandReservation> CommandReservations;
	TMap<uint64, int32> ReservationIndices;
	uint64 ActiveCommandBatchToken = 0;

	TArray<FFinareGameplayEvent> EventBuffers[2];
	TArray<FFinareObjectHandle> EventOwnedHandles[2];
	int32 ActiveEventBufferIndex = 0;
	TArray<FFinareGameplayEvent> PendingEvents;
	TArray<FFinareObjectHandle> PendingEventOwnedHandles;
	uint64 DroppedEventCount = 0;
	TMap<uint64, FGeneratedEventChannel> GeneratedEventChannels;

	TArray<FFinareTraceRequest> TraceRequests;
	TArray<FFinareTraceResult> TraceResults;
	TArray<FFinareObjectHandle> TraceOwnedHandles;
	uint64 ActiveTraceBatchToken = 0;
	TArray<FFinareOverlapRequest> OverlapRequests;
	TArray<FFinareOverlapResult> OverlapResults;
	TArray<FFinareObjectHandle> OverlapOwnedHandles;
	uint64 ActiveOverlapBatchToken = 0;
	bool bShutdown = false;
};

static_assert(sizeof(FFinareGameplayDataTransport) == 200);

namespace UE::Finare::HostAbi::Internal
{
	const FFinareGameplayDataTransport* GetGameplayDataTransport();
}
