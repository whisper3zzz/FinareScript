#pragma once

#include "CoreMinimal.h"

#include <type_traits>

class FFinareNativeBridgeContext;
class FFinareObjectRegistry;
class UWorld;

namespace UE::Finare::AsyncService
{
	inline constexpr uint32 AbiVersion = 5;
	inline constexpr uint32 MaximumInFlightRequestCount = 4096;
	inline constexpr uint32 MaximumGlobalInFlightRequestCount = 65536;
	inline constexpr uint32 MaximumOwnedResourceCount = 4096;
	inline constexpr uint32 MaximumGlobalOwnedResourceCount = 16384;
	inline constexpr uint32 MaximumPayloadByteCount = 1024 * 1024;
}

enum class EFinareAsyncOperation : uint8
{
	Delay = 1,
	LoadObject = 2,
	LoadClass = 3,
};

enum class EFinareAsyncCompletionStatus : uint8
{
	Succeeded = 1,
	Canceled = 2,
	TimedOut = 3,
	GenerationEnded = 4,
	WorldTornDown = 5,
	Failed = 6,
};

enum class EFinareAsyncCapabilities : uint64
{
	None = 0,
	Delay = 1ull << 0,
	AsyncAssetLoad = 1ull << 1,
	Cancellation = 1ull << 2,
	Timeout = 1ull << 3,
	GenerationOwnership = 1ull << 4,
	WorldTeardown = 1ull << 5,
};

/** Caller-owned request borrowed only for SubmitRequest. */
struct alignas(8) FFinareAsyncRequest
{
	uint32 AbiVersion = UE::Finare::AsyncService::AbiVersion;
	uint32 StructSize = sizeof(FFinareAsyncRequest);
	uint64 RequestId = 0;
	uint64 OwnerInstanceId = 0;
	uint32 OwnerGeneration = 0;
	EFinareAsyncOperation Operation = EFinareAsyncOperation::Delay;
	uint8 Reserved8 = 0;
	uint16 Flags = 0;
	float DurationSeconds = 0.0f;
	float TimeoutSeconds = 0.0f;
	const uint8* PayloadData = nullptr;
	uint32 PayloadLength = 0;
	uint32 Reserved32 = 0;
};

/** Fixed completion row owned by the native World service. */
struct alignas(8) FFinareAsyncCompletion
{
	uint64 RequestId = 0;
	uint64 OwnerInstanceId = 0;
	uint32 OwnerGeneration = 0;
	EFinareAsyncOperation Operation = EFinareAsyncOperation::Delay;
	EFinareAsyncCompletionStatus Status =
		EFinareAsyncCompletionStatus::Failed;
	uint8 HandleError = 0;
	uint8 Reserved8 = 0;
	uint64 ResultHandle = 0;
	uint32 ErrorCode = 0;
	uint32 Reserved32 = 0;
};

/** Borrowed completion view valid until the next service operation. */
struct alignas(8) FFinareAsyncCompletionView
{
	uint32 AbiVersion = UE::Finare::AsyncService::AbiVersion;
	uint32 StructSize = sizeof(FFinareAsyncCompletionView);
	uint64 WorldHostId = 0;
	const FFinareAsyncCompletion* Completions = nullptr;
	uint32 Count = 0;
	uint32 Reserved = 0;
	uint64 Sequence = 0;
};

using FFinareAsyncSubmit = uint8 (*)(
	void* Context,
	const FFinareAsyncRequest* Request);
using FFinareAsyncPumpOwner = uint8 (*)(
	void* Context,
	uint64 OwnerInstanceId,
	uint32 OwnerGeneration,
	float DeltaSeconds);
using FFinareAsyncCancel = uint8 (*)(
	void* Context,
	uint64 OwnerInstanceId,
	uint32 OwnerGeneration,
	uint64 RequestId);
using FFinareAsyncPoll = uint8 (*)(
	void* Context,
	uint64 OwnerInstanceId,
	uint32 OwnerGeneration,
	FFinareAsyncCompletionView* OutView);
using FFinareAsyncCancelOwner = uint32 (*)(
	void* Context,
	uint64 OwnerInstanceId,
	uint32 OwnerGeneration);

/** Append-only async/latent service function table. */
struct alignas(8) FFinareAsyncTransport
{
	uint32 AbiVersion = UE::Finare::AsyncService::AbiVersion;
	uint32 TableSize = sizeof(FFinareAsyncTransport);
	uint32 RequestSize = sizeof(FFinareAsyncRequest);
	uint32 CompletionSize = sizeof(FFinareAsyncCompletion);
	uint32 CompletionViewSize = sizeof(FFinareAsyncCompletionView);
	uint32 Reserved = 0;
	uint64 Capabilities = 0;
	uint8 (*RetainContext)(void* Context) = nullptr;
	void (*ReleaseContext)(void* Context) = nullptr;
	FFinareAsyncSubmit SubmitRequest = nullptr;
	FFinareAsyncPumpOwner PumpOwner = nullptr;
	FFinareAsyncCancel CancelRequest = nullptr;
	FFinareAsyncPoll PollCompletions = nullptr;
	FFinareAsyncCancelOwner CancelOwner = nullptr;
};

/** Game-thread World-owned implementation behind the ABI table. */
class FINARERUNTIME_API FFinareAsyncService final
{
public:
	FFinareAsyncService(
		UWorld& InWorld,
		FFinareObjectRegistry& InRegistry,
		uint64 InWorldHostId);
	~FFinareAsyncService();

	bool Submit(const FFinareAsyncRequest& Request);
	bool PumpOwner(uint64 OwnerInstanceId, uint32 OwnerGeneration, float DeltaSeconds);
	bool Cancel(
		uint64 OwnerInstanceId,
		uint32 OwnerGeneration,
		uint64 RequestId);
	bool Poll(
		uint64 OwnerInstanceId,
		uint32 OwnerGeneration,
		FFinareAsyncCompletionView& OutView);
	uint32 CancelOwner(uint64 OwnerInstanceId, uint32 OwnerGeneration);
	void Shutdown();
	int32 NumPending() const;
	int32 NumCompleted() const;
	int32 NumOwnedResources() const;

	/** Process-wide diagnostics used by World/PIE lifecycle soak gates. */
	static int32 GetLiveServiceCount();
	static int32 GetGlobalPendingRequestCount();
	static int32 GetGlobalQueuedCompletionCount();
	static int32 GetGlobalOwnedResourceCount();
	static uint64 GetGlobalCapacityRejectionCount();
	static uint64 GetGlobalPayloadRejectionCount();

private:
	struct FImpl;
	TUniquePtr<FImpl> Impl;
};

static_assert(std::is_standard_layout_v<FFinareAsyncRequest>);
static_assert(std::is_trivially_copyable_v<FFinareAsyncRequest>);
static_assert(sizeof(FFinareAsyncRequest) == 56);
static_assert(STRUCT_OFFSET(FFinareAsyncRequest, PayloadData) == 40);
static_assert(std::is_standard_layout_v<FFinareAsyncCompletion>);
static_assert(std::is_trivially_copyable_v<FFinareAsyncCompletion>);
static_assert(sizeof(FFinareAsyncCompletion) == 40);
static_assert(STRUCT_OFFSET(FFinareAsyncCompletion, ResultHandle) == 24);
static_assert(std::is_standard_layout_v<FFinareAsyncCompletionView>);
static_assert(std::is_trivially_copyable_v<FFinareAsyncCompletionView>);
static_assert(sizeof(FFinareAsyncCompletionView) == 40);
static_assert(STRUCT_OFFSET(FFinareAsyncCompletionView, Completions) == 16);
static_assert(std::is_standard_layout_v<FFinareAsyncTransport>);
static_assert(std::is_trivially_copyable_v<FFinareAsyncTransport>);
static_assert(sizeof(FFinareAsyncTransport) == 88);
static_assert(STRUCT_OFFSET(FFinareAsyncTransport, Capabilities) == 24);

namespace UE::Finare::HostAbi::Internal
{
	const FFinareAsyncTransport* GetAsyncTransport();
}
