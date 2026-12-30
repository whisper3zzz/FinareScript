#pragma once

#include "CoreMinimal.h"
#include "Containers/Queue.h"
#include "HAL/CriticalSection.h"
#include "Templates/Function.h"
#include "UObject/StrongObjectPtr.h"
#include "FinareAsyncService.h"
#include "FinareGameplayDataPlane.h"
#include "FinareInvocationBridge.h"
#include "FinareNativeObjectTransport.h"
#include "FinareCallbackTransport.h"
#include "FinareNativeData.h"
struct FFinareCppCallbackEndpoint;
#include "FinareSharedDataPlane.h"

#include <atomic>
#include <type_traits>

using FFinareNativeRetainContext = uint8 (*)(void* Context);
using FFinareNativeReleaseContext = void (*)(void* Context);

struct FFinareNativeValue;

/** Borrowed, synchronous reverse-call frame for one reflected delegate broadcast. */
struct alignas(8) FFinareNativeEventFrame
{
	uint32 AbiVersion = 4;
	uint32 FrameSize = 0;
	uint64 SubscriptionId = 0;
	uint64 Source = 0;
	uint64 EventId = 0;
	const FFinareNativeValue* Arguments = nullptr;
	uint32 ArgumentCount = 0;
	uint32 Reserved = 0;
	const uint8* ByteBuffer = nullptr;
	uint32 ByteCount = 0;
	uint32 Reserved2 = 0;
};

using FFinareNativeEventCallback = void (*)(
	void* UserData,
	const FFinareNativeEventFrame* Frame);
using FFinareNativeSubscribeEvent = uint64 (*)(
	void* Context,
	uint64 Source,
	uint64 EventId,
	const uint8* EventPathData,
	int32 EventPathLength,
	FFinareNativeEventCallback Callback,
	void* UserData);
using FFinareNativeUnsubscribeEvent = uint8 (*)(
	void* Context,
	uint64 SubscriptionId);

enum class EFinareUObjectReferenceStatus : uint8;

/**
 * Ref-counted lifetime guard between a world host and managed transports.
 *
 * The world host owns the initial reference. Managed transports retain their
 * own reference through the ABI table. Detach prevents new bridge calls and
 * waits for any current call before the host destroys the bridge and registry.
 */
class FINARERUNTIME_API FFinareNativeBridgeContext final
{
public:
	static constexpr int32 MaximumPendingWorkerDispatchCount = 1024;
	static constexpr int32 MaximumCorrelatedResults = 64;
	static constexpr uint64 MaximumCorrelatedResultBytes = 64ull * 1024 * 1024;

	struct FPendingCallFrameResult
	{
		bool bValid = false;
		uint8 Operation = 0;
		uint64 Target = 0;
		uint64 MemberId = 0;
		uint64 RequestHash = 0;
		uint32 EncodedByteCount = 0;
		bool bInFlight = false;
		TArray<uint8> ParentResultCells;
		TArray<uint8> ParentArena;
		FFinareValue ReturnValue;
		TArray<FFinareValue> OutputValues;

		void Reset()
		{
			bValid = false;
			Operation = 0;
			Target = 0;
			MemberId = 0;
			RequestHash = 0;
			EncodedByteCount = 0;
			ParentResultCells.Reset();
			ParentArena.Reset();
			ReturnValue = {};
			OutputValues.Reset();
		}
	};

	explicit FFinareNativeBridgeContext(FFinareInvocationBridge& InBridge);
	FFinareNativeBridgeContext(FFinareInvocationBridge& InBridge, uint32 InConstructionThreadId);

	/** Process-wide diagnostics used by lifecycle soak gates. */
	static int32 GetLiveContextCount();
	static int32 GetAttachedContextCount();
	static int32 GetGlobalPendingWorkerDispatchCount();
	static uint64 GetGlobalRejectedWorkerDispatchCount();

	int32 GetEventSubscriptionCount();

	void AttachSharedDataPlane(FFinareSharedDataPlane* InSharedDataPlane);
	void AttachGameplayDataPlane(FFinareGameplayDataPlane* InGameplayDataPlane);
	void AttachAsyncService(FFinareAsyncService* InAsyncService);
	bool TryRetain();
	void Release();
	void Detach();
	bool Execute(TUniqueFunction<void(FFinareInvocationBridge&)>&& Operation);
	bool ExecuteGameThreadFast(
		TUniqueFunction<void(FFinareInvocationBridge&)>&& Operation);
	template <typename CallbackType>
	bool ExecuteOwnerThreadFast(CallbackType&& Callback)
	{
		if (Finare_IsNativeMemoryBorrowed())
		{
			return false;
		}
		if (IsOnOwnerThread())
		{
			if (FFinareInvocationBridge* ActiveBridge = FastBridge.load(std::memory_order_acquire))
			{
				Callback(*ActiveBridge);
				return true;
			}
			return false;
		}
		return Execute(Forward<CallbackType>(Callback));
	}
	FFinareInvocationBridge* TryGetOwnerThreadBridgeFast() const
	{
		if (Finare_IsNativeMemoryBorrowed() || !IsOnOwnerThread())
		{
			return nullptr;
		}
		return FastBridge.load(std::memory_order_acquire);
	}
	bool ExecuteCallFrame(
		TUniqueFunction<void(
			FFinareInvocationBridge&,
			FPendingCallFrameResult&)>&& Operation,
		uint64 CorrelationId = 0);
	template <typename Callable>
	bool ExecuteCallFrameFast(Callable&& Operation, uint64 CorrelationId = 0)
	{
		if (Finare_IsNativeMemoryBorrowed())
		{
			return false;
		}
		if (IsOnOwnerThread())
		{
			FFinareInvocationBridge* Current = FastBridge.load(std::memory_order_acquire);
			if (Current == nullptr)
			{
				return false;
			}
			const bool bNoPending = CorrelationId == 0
				? !bHasPendingCallFrameResult.load(std::memory_order_acquire)
				: CorrelatedResultCount.load(std::memory_order_acquire) == 0;
			if (bNoPending)
			{
				FPendingCallFrameResult LocalPending;
				Operation(*Current, LocalPending);
				if (!LocalPending.bValid)
				{
					return true;
				}
				return CommitPendingCallFrameResult(MoveTemp(LocalPending), CorrelationId);
			}
		}
		return ExecuteCallFrame(Forward<Callable>(Operation), CorrelationId);
	}
	void ReleaseCorrelatedResult(uint64 CorrelationId);

	bool HasPendingCallFrameResult(uint64 CorrelationId) const
	{
		if (CorrelationId == 0)
		{
			return bHasPendingCallFrameResult.load(std::memory_order_acquire);
		}
		if (CorrelatedResultCount.load(std::memory_order_acquire) == 0)
		{
			return false;
		}
		if (!IsOnOwnerThread())
		{
			return true;
		}
		if (const TSharedPtr<FPendingCallFrameResult>* Pending = CorrelatedResults.Find(CorrelationId))
		{
			return Pending->IsValid() && (*Pending)->bValid;
		}
		return false;
	}

	int32 GetCorrelatedResultCount() const
	{
		check(IsInGameThread());
		return CorrelatedResults.Num();
	}

	/** Executes worker-originated bridge calls without blocking the Game Thread. */
	void PumpGameThreadCalls();
	/** Rejects and releases worker calls before World teardown. */
	void SuspendWorkerDispatch();
	bool SubscribeEvent(
		FFinareObjectHandle Source,
		uint64 EventId,
		const FString& EventPath,
		FFinareNativeEventCallback Callback,
		void* UserData,
		uint64& OutSubscriptionId);
	bool UnsubscribeEvent(uint64 SubscriptionId);
	bool AcquireTransformSnapshot(FFinareSharedSnapshotView& OutView);
	bool AcquireGeneratedSnapshot(
		uint64 SchemaId,
		uint32 EntrySize,
		FFinareGeneratedDataView& OutView);
	bool GetSharedDataTelemetry(FFinareSharedDataTelemetry& OutTelemetry);
	bool ExecuteGameplayData(
		TFunctionRef<bool(FFinareGameplayDataPlane&)> Operation);
	bool ExecuteAsyncService(
		TFunctionRef<bool(FFinareAsyncService&)> Operation);
	/** Native objects are game-thread-only, including explicit disposal. */
	bool ExecuteNativeObjects(TFunctionRef<void(FFinareNativeObjectRegistry&)> Operation);
	bool OpenUObjectReferenceScope(uint64& OutScope, FFinareObjectHandleResult& OutResult);
	EFinareUObjectReferenceStatus CloseUObjectReferenceScope(
		uint64 Scope, FFinareObjectHandleResult& OutResult);
	EFinareUObjectReferenceStatus RetainUObjectReference(
		uint64 Scope, uint64 Handle, FFinareObjectHandleResult& OutResult);
	EFinareUObjectReferenceStatus ReleaseUObjectReference(
		uint64 Scope, uint64 Handle, FFinareObjectHandleResult& OutResult);
	EFinareCallbackStatus OpenCallbackScope(uint64& OutScope);

	int32 GetCallbackCount() const
	{
		check(IsInGameThread());
		return CallbackProxies.Num();
	}

	EFinareCallbackStatus CloseCallbackScope(uint64 Scope);
	EFinareCallbackStatus RegisterCallback(uint64 Scope, const FString& Signature,
	                                       FFinareCallback Callback, void* UserData, uint64& OutToken);
	EFinareCallbackStatus ReleaseCallback(uint64 Scope, uint64 Token);
	TWeakPtr<FFinareCppCallbackEndpoint> ResolveCppCallback(uint64 Scope, uint64 Token, uint64 Signature) const;

private:
	struct FPendingGameThreadCall;
	~FFinareNativeBridgeContext();
	bool IsOnOwnerThread() const;
	bool CommitPendingCallFrameResult(FPendingCallFrameResult&& LocalPending, uint64 CorrelationId);

	std::atomic<uint32> ReferenceCount{1};
	uint32 ConstructionThreadId = 0;
	FCriticalSection BridgeLock;
	FFinareInvocationBridge* Bridge = nullptr;
	std::atomic<FFinareInvocationBridge*> FastBridge{nullptr};
	FFinareSharedDataPlane* SharedDataPlane = nullptr;
	FFinareGameplayDataPlane* GameplayDataPlane = nullptr;
	FFinareAsyncService* AsyncService = nullptr;
	TUniquePtr<FFinareNativeObjectRegistry> NativeObjects;
	FPendingCallFrameResult PendingCallFrameResult;
	std::atomic<bool> bHasPendingCallFrameResult{false};
	TMap<uint64, TSharedPtr<FPendingCallFrameResult>> CorrelatedResults;
	std::atomic<int32> CorrelatedResultCount{0};
	uint64 CorrelatedResultBytes = 0;
	TQueue<TSharedPtr<FPendingGameThreadCall>, EQueueMode::Mpsc> PendingGameThreadCalls;
	std::atomic<bool> bAcceptWorkerDispatch{true};
	uint64 NextEventSubscriptionId = 1;
	TMap<uint64, TStrongObjectPtr<UObject>> EventSubscriptions;
	TSet<uint64> CallbackScopes;
	TMap<uint64, TSharedPtr<FFinareCppCallbackEndpoint>> CppCallbacks;
	TMap<uint64, TStrongObjectPtr<UObject>> CallbackProxies;
};

enum class EFinareUObjectReferenceStatus : uint8
{
	Success = 0,
	Unavailable = 1,
	WrongThread = 2,
	InvalidScope = 3,
	InvalidHandle = 4,
	StaleHandle = 5,
	WorldMismatch = 6,
};

using FFinareOpenUObjectReferenceScope = EFinareUObjectReferenceStatus (*)(
	void* Context, uint64* OutScope);
using FFinareCloseUObjectReferenceScope = EFinareUObjectReferenceStatus (*)(
	void* Context, uint64 Scope);
using FFinareRetainUObjectReference = EFinareUObjectReferenceStatus (*)(
	void* Context, uint64 Scope, uint64 Handle);
using FFinareReleaseUObjectReference = EFinareUObjectReferenceStatus (*)(
	void* Context, uint64 Scope, uint64 Handle);

/**
 * ABI v3 value kinds. The numeric values are part of the native/managed wire
 * contract and must only be extended by appending new entries.
 */
enum class EFinareNativeValueKind : uint8
{
	Void = 0,
	Boolean = 1,
	Int8 = 2,
	UInt8 = 3,
	Int16 = 4,
	UInt16 = 5,
	Int32 = 6,
	UInt32 = 7,
	Int64 = 8,
	UInt64 = 9,
	Float32 = 10,
	Float64 = 11,
	Enum = 12,
	Name = 13,
	String = 14,
	Text = 15,
	Object = 16,
	Class = 17,
	Vector3 = 18,
	Rotator3 = 19,
	Transform = 20,
	Struct = 21,
	Array = 22,
	Set = 23,
	Map = 24,
	ByteBuffer = 25,
	// Valid only on the separate native-object transport, never a UObject cell.
	NativeObject = 26,
	Callback = 27,
};

enum class EFinareNativeValueFlags : uint8
{
	None = 0,
	Null = 1 << 0,
	ArenaBacked = 1 << 1,
};

/** Overall disposition of one synchronous ABI v3 call frame. */
enum class EFinareNativeCallStatus : uint8
{
	Uninitialized = 0,
	Success = 1,
	InvocationFailure = 2,
	BufferTooSmall = 3,
	InvalidFrame = 4,
	TransportUnavailable = 5,
};

enum class EFinareNativeCapabilities : uint64
{
	None = 0,
	FixedScalars = 1ull << 0,
	Enums = 1ull << 1,
	ObjectHandles = 1ull << 2,
	VectorAndRotator = 1ull << 3,
	Transform = 1ull << 4,
	Utf8Text = 1ull << 5, // Arena-backed UTF-8 arguments and property writes.
	Containers = 1ull << 6, // Arena-backed container inputs.
	OutputAndReference = 1ull << 7,
	Utf8Results = 1ull << 8, // Preflight-safe UTF-8 reads and return values.
	ContainerResults = 1ull << 9, // Preflight-safe container reads and returns.
	Structs = 1ull << 10, // Generated field-addressable UScriptStruct values.
	ByteBuffers = 1ull << 11,
	CallbackArguments = 1ull << 12,
	CorrelatedResults = 1ull << 13,
	BlueprintParentCalls = 1ull << 14,
	DirectScalarProperties = 1ull << 15,
};

enum class EFinareNativeCallFrameFlags : uint32
{
	None = 0,
	BlueprintParent = 1u << 0,
};

/**
 * Fixed-size ABI v3 value cell.
 *
 * Scalars, object handles, FVector, and FRotator fit inline. Variable-size
 * values reference the caller-owned byte arena by offset and length; no
 * allocator ownership crosses the ABI boundary.
 */
struct alignas(8) FFinareNativeValue
{
	EFinareNativeValueKind Kind = EFinareNativeValueKind::Void;
	EFinareNativeValueFlags Flags = EFinareNativeValueFlags::None;
	uint16 Reserved16 = 0;
	uint32 Auxiliary = 0;
	uint64 TypeId = 0;
	uint64 Payload0 = 0;
	uint64 Payload1 = 0;
	uint64 Payload2 = 0;
	uint64 Payload3 = 0;
};

/**
 * Caller-owned synchronous ABI v3 request/response frame.
 *
 * Arguments, results, and the byte arena remain borrowed for the duration of
 * a call. BufferTooSmall reports required capacities and produces no partial
 * result. Flags are zero for ordinary operations and BlueprintParent for the
 * correlated parent operation; every reserved field must remain zero.
 */
struct alignas(8) FFinareNativeCallFrame
{
	const FFinareNativeValue* Arguments = nullptr;
	uint32 ArgumentCount = 0;
	uint32 Flags = 0;
	FFinareNativeValue* Results = nullptr;
	uint32 ResultCapacity = 0;
	// In/out: expected result descriptors on entry, produced cells on success.
	uint32 ResultCount = 0;
	uint8* ByteBuffer = nullptr;
	uint32 ByteCapacity = 0;
	// In/out arena cursor: input bytes occupied on entry, total bytes used on success.
	uint32 ByteCount = 0;
	uint32 RequiredResultCapacity = 0;
	uint32 RequiredByteCapacity = 0;
	uint8 InvocationError = 0;
	uint8 HandleError = 0;
	EFinareNativeCallStatus Status =
		EFinareNativeCallStatus::Uninitialized;
	uint8 Reserved8 = 0;
	uint32 ErrorMessageOffset = 0;
	uint32 ErrorMessageLength = 0;
	uint32 Reserved32 = 0;
};

using FFinareNativeExecuteById = void (*)(
	void* Context,
	uint64 Target,
	uint64 MemberId,
	FFinareNativeCallFrame* Frame);

using FFinareNativeInvokeCorrelatedById = void (*)(
	void* Context, uint64 CorrelationId, uint64 Target, uint64 MemberId,
	FFinareNativeCallFrame* Frame);
using FFinareNativeReleaseCorrelatedResult = void (*)(void* Context, uint64 CorrelationId);

/** Allocation-free scalar lane for generated int32(int32, int32) members. */
using FFinareNativeInvokeInt32x2ById = uint8 (*)(
	void* Context,
	uint64 Target,
	uint64 MemberId,
	int32 Argument0,
	int32 Argument1,
	int32* OutReturnValue,
	uint8* OutInvocationError,
	uint8* OutHandleError);

/** Allocation-free lane for 0-4 fixed int/float/bool/object/vector values. */
using FFinareNativeInvokeFixedById = uint8 (*)(
	void* Context,
	uint64 Target,
	uint64 MemberId,
	const FFinareNativeValue* Arguments,
	uint32 ArgumentCount,
	FFinareNativeValue* OutReturnValue,
	uint8* OutInvocationError,
	uint8* OutHandleError);

struct FFinareObjectApi;

namespace UE::Finare::HostAbi::Internal
{
	void PopulateUObjectApi(FFinareObjectApi& OutApi);
}

static_assert(std::is_standard_layout_v<FFinareNativeValue>);
static_assert(std::is_trivially_copyable_v<FFinareNativeValue>);
static_assert(sizeof(FFinareNativeValue) == 48);
static_assert(alignof(FFinareNativeValue) == 8);
static_assert(STRUCT_OFFSET(FFinareNativeValue, TypeId) == 8);
static_assert(STRUCT_OFFSET(FFinareNativeValue, Payload0) == 16);
static_assert(std::is_standard_layout_v<FFinareNativeCallFrame>);
static_assert(std::is_trivially_copyable_v<FFinareNativeCallFrame>);
static_assert(sizeof(FFinareNativeCallFrame) == 72);
static_assert(alignof(FFinareNativeCallFrame) == 8);
static_assert(STRUCT_OFFSET(FFinareNativeCallFrame, Results) == 16);
static_assert(STRUCT_OFFSET(FFinareNativeCallFrame, ByteBuffer) == 32);
static_assert(STRUCT_OFFSET(FFinareNativeCallFrame, Status) == 58);
static_assert(STRUCT_OFFSET(FFinareNativeCallFrame, ErrorMessageOffset) == 60);
static_assert(std::is_standard_layout_v<FFinareNativeEventFrame>);
static_assert(std::is_trivially_copyable_v<FFinareNativeEventFrame>);
static_assert(sizeof(FFinareNativeEventFrame) == 64);
static_assert(alignof(FFinareNativeEventFrame) == 8);
static_assert(STRUCT_OFFSET(FFinareNativeEventFrame, Arguments) == 32);
static_assert(STRUCT_OFFSET(FFinareNativeEventFrame, ByteBuffer) == 48);
