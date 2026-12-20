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
		FFinareSharedSnapshotViewV4* OutView)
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
		FFinareGeneratedDataViewV1* OutView)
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
		FFinareSharedDataTelemetryV1* OutTelemetry,
		uint32 OutTelemetrySize)
	{
		if (Context == nullptr || OutTelemetry == nullptr ||
			OutTelemetrySize < sizeof(uint32) * 2)
		{
			return 0;
		}
		FFinareSharedDataTelemetryV1 Current;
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
		FFinareCommandBatchViewV4* OutView)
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
		FFinareGameplayEventViewV4* OutView)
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
		FFinareGeneratedDataViewV1* OutView)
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
		FFinareTraceRequestViewV4* OutView)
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
		FFinareTraceResultViewV4* OutView)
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
		FFinareOverlapRequestViewV1* OutView)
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
		FFinareOverlapResultViewV1* OutView)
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
		FFinareGameplayDataTelemetryV1* OutTelemetry,
		uint32 OutTelemetrySize)
	{
		if (Context == nullptr || OutTelemetry == nullptr ||
			OutTelemetrySize < sizeof(uint32) * 2)
		{
			return 0;
		}
		FFinareGameplayDataTelemetryV1 Current;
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
		const FFinareAsyncRequestV5* Request)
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
		FFinareAsyncCompletionViewV5* OutView)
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
		FFinareNativeEventCallbackV4 Callback,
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

const FFinareAsyncTransportV5*
UE::Finare::HostAbiV2::Internal::GetAsyncTransport()
{
	using namespace UE::Finare::NativeTransport::Private;
	constexpr uint64 Capabilities =
		static_cast<uint64>(EFinareAsyncCapabilitiesV5::Delay) |
		static_cast<uint64>(EFinareAsyncCapabilitiesV5::AsyncAssetLoad) |
		static_cast<uint64>(EFinareAsyncCapabilitiesV5::Cancellation) |
		static_cast<uint64>(EFinareAsyncCapabilitiesV5::Timeout) |
		static_cast<uint64>(EFinareAsyncCapabilitiesV5::GenerationOwnership) |
		static_cast<uint64>(EFinareAsyncCapabilitiesV5::WorldTeardown);
	static const FFinareAsyncTransportV5 Transport = {
		UE::Finare::AsyncService::AbiVersion,
		sizeof(FFinareAsyncTransportV5),
		sizeof(FFinareAsyncRequestV5),
		sizeof(FFinareAsyncCompletionV5),
		sizeof(FFinareAsyncCompletionViewV5),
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

const FFinareGameplayDataTransportV4*
UE::Finare::HostAbiV2::Internal::GetGameplayDataTransport()
{
	using namespace UE::Finare::NativeTransport::Private;
	constexpr uint64 Capabilities =
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::WorldPhaseScheduler) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::CommandBuffer) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::EventBuffer) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::BatchLineTrace) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::BatchSphereTrace) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::BatchBoxTrace) |
		static_cast<uint64>(
			EFinareGameplayDataCapabilitiesV4::SchemaGeneratedLayouts) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::CapacityTelemetry) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::BatchSphereOverlap) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::BatchBoxOverlap) |
		static_cast<uint64>(EFinareGameplayDataCapabilitiesV4::GeneratedEventChannels);
	static const FFinareGameplayDataTransportV4 Transport = {
		UE::Finare::GameplayData::AbiVersion,
		sizeof(FFinareGameplayDataTransportV4),
		sizeof(FFinareCommandV4),
		sizeof(FFinareGameplayEventV4),
		sizeof(FFinareTraceRequestV4),
		sizeof(FFinareTraceResultV4),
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
		sizeof(FFinareOverlapRequestV1),
		sizeof(FFinareOverlapResultV1),
		UE::Finare::GameplayData::MaximumOverlapCount,
		0,
		&BeginOverlapBatch,
		&ExecuteOverlapBatch,
		&CancelOverlapBatch,
		sizeof(FFinareGeneratedDataViewV1),
		UE::Finare::GameplayData::MaximumGeneratedEventCount,
		UE::Finare::GameplayData::MaximumGeneratedChannelBytes,
		&AcquireGeneratedEvents,
	};
	return &Transport;
}

const FFinareSharedDataTransportV4*
UE::Finare::HostAbiV2::Internal::GetSharedDataTransport()
{
	using namespace UE::Finare::NativeTransport::Private;
	constexpr uint64 Capabilities =
		static_cast<uint64>(EFinareSharedDataCapabilitiesV4::TransformSnapshot) |
		static_cast<uint64>(EFinareSharedDataCapabilitiesV4::DoubleBuffered) |
		static_cast<uint64>(EFinareSharedDataCapabilitiesV4::WorldScopedHandles) |
		static_cast<uint64>(EFinareSharedDataCapabilitiesV4::SchemaGeneratedLayouts) |
		static_cast<uint64>(EFinareSharedDataCapabilitiesV4::CapacityTelemetry) |
		static_cast<uint64>(
			EFinareSharedDataCapabilitiesV4::GeneratedSnapshotChannels);
	static const FFinareSharedDataTransportV4 Transport = {
		UE::Finare::SharedData::AbiVersion,
		sizeof(FFinareSharedDataTransportV4),
		sizeof(FFinareSharedSnapshotViewV4),
		sizeof(FFinareTransformSnapshotEntryV4),
		UE::Finare::SharedData::TransformSnapshotSchemaId,
		Capabilities,
		&RetainContext,
		&ReleaseContext,
		&AcquireTransformSnapshot,
		UE::Finare::DataPlaneSchema::CompatibilityId,
		UE::Finare::DataPlaneSchema::Revision,
		UE::Finare::SharedData::MaximumTransformSnapshotCount,
		&GetSharedDataTelemetry,
		sizeof(FFinareGeneratedDataViewV1),
		UE::Finare::SharedData::MaximumGeneratedSnapshotCount,
		UE::Finare::SharedData::MaximumGeneratedChannelBytes,
		&AcquireGeneratedSnapshot,
	};
	return &Transport;
}

