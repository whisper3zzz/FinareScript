#include "Transport/FinareNativeTransportInternal.h"

namespace UE::Finare::NativeTransport::Private
{
	uint8 RetainContext(void* Context)
	{
		return Context != nullptr &&
		       static_cast<FFinareNativeBridgeContext*>(Context)->TryRetain()
			       ? 1
			       : 0;
	}

	void ReleaseContext(void* Context)
	{
		if (Context != nullptr)
		{
			static_cast<FFinareNativeBridgeContext*>(Context)->Release();
		}
	}

	uint8 AcquireTransformSnapshot(
		void* Context,
		FFinareSharedSnapshotView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->AcquireTransformSnapshot(*OutView)
			       ? 1
			       : 0;
	}

	uint8 AcquireGeneratedSnapshot(
		void* Context,
		uint64 SchemaId,
		uint32 EntrySize,
		FFinareGeneratedDataView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->AcquireGeneratedSnapshot(SchemaId, EntrySize, *OutView)
			       ? 1
			       : 0;
	}

	uint8 GetSharedDataTelemetry(
		void* Context,
		FFinareSharedDataTelemetry* OutTelemetry,
		uint32 OutTelemetrySize)
	{
		if (Context == nullptr || OutTelemetry == nullptr ||
			OutTelemetrySize < sizeof(uint32) * 2)
		{
			return 0;
		}
		FFinareSharedDataTelemetry Current;
		if (!static_cast<FFinareNativeBridgeContext*>(Context)
			->GetSharedDataTelemetry(Current))
		{
			return 0;
		}
		FMemory::Memcpy(
			OutTelemetry,
			&Current,
			FMath::Min<uint32>(OutTelemetrySize, sizeof(Current)));
		return 1;
	}

	uint8 BeginCommandBatch(
		void* Context,
		uint32 Capacity,
		FFinareCommandBatchView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.BeginCommandBatch(Capacity, *OutView);
		       })
			       ? 1
			       : 0;
	}

	uint8 CommitCommandBatch(void* Context, uint64 BatchToken, uint32 CommandCount)
	{
		if (Context == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.CommitCommandBatch(BatchToken, CommandCount);
		       })
			       ? 1
			       : 0;
	}

	uint8 AcquireGameplayEvents(
		void* Context,
		FFinareGameplayEventView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.AcquireEvents(*OutView);
		       })
			       ? 1
			       : 0;
	}

	uint8 AcquireGeneratedEvents(
		void* Context,
		uint64 SchemaId,
		uint32 EntrySize,
		FFinareGeneratedDataView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.AcquireGeneratedEvents(SchemaId, EntrySize, *OutView);
		       })
			       ? 1
			       : 0;
	}

	uint8 BeginTraceBatch(
		void* Context,
		uint32 Capacity,
		FFinareTraceRequestView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.BeginTraceBatch(Capacity, *OutView);
		       })
			       ? 1
			       : 0;
	}

	uint8 ExecuteTraceBatch(
		void* Context,
		uint64 BatchToken,
		uint32 RequestCount,
		FFinareTraceResultView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.ExecuteTraceBatch(BatchToken, RequestCount, *OutView);
		       })
			       ? 1
			       : 0;
	}

	void CancelTraceBatch(void* Context, uint64 BatchToken)
	{
		if (Context == nullptr)
		{
			return;
		}
		static_cast<FFinareNativeBridgeContext*>(Context)
			->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
			{
				DataPlane.CancelTraceBatch(BatchToken);
				return true;
			});
	}

	uint8 BeginOverlapBatch(
		void* Context,
		uint32 Capacity,
		FFinareOverlapRequestView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.BeginOverlapBatch(Capacity, *OutView);
		       })
			       ? 1
			       : 0;
	}

	uint8 ExecuteOverlapBatch(
		void* Context,
		uint64 BatchToken,
		uint32 RequestCount,
		FFinareOverlapResultView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       return DataPlane.ExecuteOverlapBatch(
				       BatchToken,
				       RequestCount,
				       *OutView);
		       })
			       ? 1
			       : 0;
	}

	void CancelOverlapBatch(void* Context, uint64 BatchToken)
	{
		if (Context == nullptr)
		{
			return;
		}
		static_cast<FFinareNativeBridgeContext*>(Context)
			->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
			{
				DataPlane.CancelOverlapBatch(BatchToken);
				return true;
			});
	}

	uint8 GetGameplayPhase(void* Context, uint8* OutPhase, uint64* OutFrameNumber)
	{
		if (Context == nullptr || OutPhase == nullptr || OutFrameNumber == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
		       {
			       *OutPhase = static_cast<uint8>(DataPlane.GetPhase());
			       *OutFrameNumber = DataPlane.GetFrameNumber();
			       return true;
		       })
			       ? 1
			       : 0;
	}

	uint8 GetGameplayDataTelemetry(
		void* Context,
		FFinareGameplayDataTelemetry* OutTelemetry,
		uint32 OutTelemetrySize)
	{
		if (Context == nullptr || OutTelemetry == nullptr ||
			OutTelemetrySize < sizeof(uint32) * 2)
		{
			return 0;
		}
		FFinareGameplayDataTelemetry Current;
		const bool bRead = static_cast<FFinareNativeBridgeContext*>(Context)
			->ExecuteGameplayData([&](FFinareGameplayDataPlane& DataPlane)
			{
				return DataPlane.GetTelemetry(Current);
			});
		if (!bRead)
		{
			return 0;
		}
		FMemory::Memcpy(
			OutTelemetry,
			&Current,
			FMath::Min<uint32>(OutTelemetrySize, sizeof(Current)));
		return 1;
	}

	uint8 SubmitAsyncRequest(
		void* Context,
		const FFinareAsyncRequest* Request)
	{
		if (Context == nullptr || Request == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteAsyncService([&](FFinareAsyncService& Service)
		       {
			       return Service.Submit(*Request);
		       })
			       ? 1
			       : 0;
	}

	uint8 PumpAsyncOwner(
		void* Context,
		uint64 OwnerInstanceId,
		uint32 OwnerGeneration,
		float DeltaSeconds)
	{
		if (Context == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteAsyncService([&](FFinareAsyncService& Service)
		       {
			       return Service.PumpOwner(
				       OwnerInstanceId,
				       OwnerGeneration,
				       DeltaSeconds);
		       })
			       ? 1
			       : 0;
	}

	uint8 CancelAsyncRequest(
		void* Context,
		uint64 OwnerInstanceId,
		uint32 OwnerGeneration,
		uint64 RequestId)
	{
		if (Context == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteAsyncService([&](FFinareAsyncService& Service)
		       {
			       return Service.Cancel(OwnerInstanceId, OwnerGeneration, RequestId);
		       })
			       ? 1
			       : 0;
	}

	uint8 PollAsyncCompletions(
		void* Context,
		uint64 OwnerInstanceId,
		uint32 OwnerGeneration,
		FFinareAsyncCompletionView* OutView)
	{
		if (Context == nullptr || OutView == nullptr)
		{
			return 0;
		}
		return static_cast<FFinareNativeBridgeContext*>(Context)
		       ->ExecuteAsyncService([&](FFinareAsyncService& Service)
		       {
			       return Service.Poll(OwnerInstanceId, OwnerGeneration, *OutView);
		       })
			       ? 1
			       : 0;
	}

	uint32 CancelAsyncOwner(
		void* Context,
		uint64 OwnerInstanceId,
		uint32 OwnerGeneration)
	{
		uint32 Canceled = 0;
		if (Context != nullptr)
		{
			static_cast<FFinareNativeBridgeContext*>(Context)
				->ExecuteAsyncService([&](FFinareAsyncService& Service)
				{
					Canceled = Service.CancelOwner(OwnerInstanceId, OwnerGeneration);
					return true;
				});
		}
		return Canceled;
	}
}

namespace UE::Finare::NativeTransport::Private
{
	uint64 SubscribeEvent(
		void* Context,
		uint64 Source,
		uint64 EventId,
		const uint8* EventPathData,
		int32 EventPathLength,
		FFinareNativeEventCallback Callback,
		void* UserData)
	{
		FString EventPath;
		if (Context == nullptr || Source == 0 || EventId == 0 || Callback == nullptr ||
			!TryDecodeUtf8(EventPathData, EventPathLength, EventPath) ||
			EventPath.IsEmpty() ||
			FinareMemberId(TCHAR_TO_UTF8(*EventPath)) != EventId)
		{
			return 0;
		}
		uint64 SubscriptionId = 0;
		return static_cast<FFinareNativeBridgeContext*>(Context)->SubscribeEvent(
			       {Source},
			       EventId,
			       EventPath,
			       Callback,
			       UserData,
			       SubscriptionId)
			       ? SubscriptionId
			       : 0;
	}

	uint8 UnsubscribeEvent(void* Context, uint64 SubscriptionId)
	{
		return Context != nullptr && SubscriptionId != 0 &&
		       static_cast<FFinareNativeBridgeContext*>(Context)->UnsubscribeEvent(
			       SubscriptionId)
			       ? 1
			       : 0;
	}
}

const FFinareAsyncTransport*
UE::Finare::HostAbi::Internal::GetAsyncTransport()
{
	using namespace UE::Finare::NativeTransport::Private;
	constexpr uint64 Capabilities =
		static_cast<uint64>(EFinareAsyncCapabilities::Delay) |
		static_cast<uint64>(EFinareAsyncCapabilities::AsyncAssetLoad) |
		static_cast<uint64>(EFinareAsyncCapabilities::Cancellation) |
		static_cast<uint64>(EFinareAsyncCapabilities::Timeout) |
		static_cast<uint64>(EFinareAsyncCapabilities::GenerationOwnership) |
		static_cast<uint64>(EFinareAsyncCapabilities::WorldTeardown);
	static const FFinareAsyncTransport Transport = {
		UE::Finare::AsyncService::AbiVersion,
		sizeof(FFinareAsyncTransport),
		sizeof(FFinareAsyncRequest),
		sizeof(FFinareAsyncCompletion),
		sizeof(FFinareAsyncCompletionView),
		0,
		Capabilities,
		&RetainContext,
		&ReleaseContext,
		&SubmitAsyncRequest,
		&PumpAsyncOwner,
		&CancelAsyncRequest,
		&PollAsyncCompletions,
		&CancelAsyncOwner,
	};
	return &Transport;
}

const FFinareGameplayDataTransport*
UE::Finare::HostAbi::Internal::GetGameplayDataTransport()
{
	using namespace UE::Finare::NativeTransport::Private;
	constexpr uint64 Capabilities =
		static_cast<uint64>(EFinareGameplayDataCapabilities::WorldPhaseScheduler) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::CommandBuffer) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::EventBuffer) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::BatchLineTrace) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::BatchSphereTrace) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::BatchBoxTrace) |
		static_cast<uint64>(
			EFinareGameplayDataCapabilities::SchemaGeneratedLayouts) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::CapacityTelemetry) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::BatchSphereOverlap) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::BatchBoxOverlap) |
		static_cast<uint64>(EFinareGameplayDataCapabilities::GeneratedEventChannels);
	static const FFinareGameplayDataTransport Transport = {
		UE::Finare::GameplayData::AbiVersion,
		sizeof(FFinareGameplayDataTransport),
		sizeof(FFinareCommand),
		sizeof(FFinareGameplayEvent),
		sizeof(FFinareTraceRequest),
		sizeof(FFinareTraceResult),
		Capabilities,
		&RetainContext,
		&ReleaseContext,
		&BeginCommandBatch,
		&CommitCommandBatch,
		&AcquireGameplayEvents,
		&BeginTraceBatch,
		&ExecuteTraceBatch,
		&CancelTraceBatch,
		&GetGameplayPhase,
		UE::Finare::DataPlaneSchema::CompatibilityId,
		UE::Finare::DataPlaneSchema::Revision,
		UE::Finare::GameplayData::MaximumCommandCount,
		UE::Finare::GameplayData::MaximumEventCount,
		UE::Finare::GameplayData::MaximumTraceCount,
		&GetGameplayDataTelemetry,
		sizeof(FFinareOverlapRequest),
		sizeof(FFinareOverlapResult),
		UE::Finare::GameplayData::MaximumOverlapCount,
		0,
		&BeginOverlapBatch,
		&ExecuteOverlapBatch,
		&CancelOverlapBatch,
		sizeof(FFinareGeneratedDataView),
		UE::Finare::GameplayData::MaximumGeneratedEventCount,
		UE::Finare::GameplayData::MaximumGeneratedChannelBytes,
		&AcquireGeneratedEvents,
	};
	return &Transport;
}

const FFinareSharedDataTransport*
UE::Finare::HostAbi::Internal::GetSharedDataTransport()
{
	using namespace UE::Finare::NativeTransport::Private;
	constexpr uint64 Capabilities =
		static_cast<uint64>(EFinareSharedDataCapabilities::TransformSnapshot) |
		static_cast<uint64>(EFinareSharedDataCapabilities::DoubleBuffered) |
		static_cast<uint64>(EFinareSharedDataCapabilities::WorldScopedHandles) |
		static_cast<uint64>(EFinareSharedDataCapabilities::SchemaGeneratedLayouts) |
		static_cast<uint64>(EFinareSharedDataCapabilities::CapacityTelemetry) |
		static_cast<uint64>(
			EFinareSharedDataCapabilities::GeneratedSnapshotChannels);
	static const FFinareSharedDataTransport Transport = {
		UE::Finare::SharedData::AbiVersion,
		sizeof(FFinareSharedDataTransport),
		sizeof(FFinareSharedSnapshotView),
		sizeof(FFinareTransformSnapshotEntry),
		UE::Finare::SharedData::TransformSnapshotSchemaId,
		Capabilities,
		&RetainContext,
		&ReleaseContext,
		&AcquireTransformSnapshot,
		UE::Finare::DataPlaneSchema::CompatibilityId,
		UE::Finare::DataPlaneSchema::Revision,
		UE::Finare::SharedData::MaximumTransformSnapshotCount,
		&GetSharedDataTelemetry,
		sizeof(FFinareGeneratedDataView),
		UE::Finare::SharedData::MaximumGeneratedSnapshotCount,
		UE::Finare::SharedData::MaximumGeneratedChannelBytes,
		&AcquireGeneratedSnapshot,
	};
	return &Transport;
}

