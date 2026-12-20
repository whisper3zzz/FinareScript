#pragma once

#include "CoreMinimal.h"
#include "FinareNativeTransport.h"

#include <type_traits>

#if PLATFORM_WINDOWS
#define FINARE_ABI_CALL __cdecl
#else
#define FINARE_ABI_CALL
#endif

struct FFinareHostApiV2;

using FFinareValueV2 = FFinareNativeValueV3;
using FFinareCallFrameV2 = FFinareNativeCallFrameV3;

namespace UE::Finare::HostAbiV2
{
	inline constexpr uint32 AbiVersion = 2;
}

enum class EFinareHostCapabilitiesV2 : uint64
{
	None = 0,
	Dispatch = 1ull << 0,
	Objects = 1ull << 1,
	Callbacks = 1ull << 2,
	Services = 1ull << 3,
	ManagedEntry = 1ull << 4,
};

ENUM_CLASS_FLAGS(EFinareHostCapabilitiesV2);

enum class EFinareNativeObjectCapabilitiesV2 : uint64
{
	None = 0,
	ObjectArguments = 1ull << 0,
	TextLane = 1ull << 1,
	MemoryBorrow = 1ull << 2,
};

ENUM_CLASS_FLAGS(EFinareNativeObjectCapabilitiesV2);

using FFinareExecuteByPathV2 = void (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	const uint8* PathData,
	int32 PathLength,
	FFinareCallFrameV2* Frame);

using FFinareExecuteNativeDataV2 = void (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	const uint8* PathData,
	int32 PathLength,
	uint8 Operation,
	FFinareCallFrameV2* Frame);

using FFinareBorrowNativeDataV2 = uint8 (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	const uint8* PathData,
	int32 PathLength,
	uint8 Kind,
	uint32 Size,
	uint8 bWrite,
	FFinareMemoryCallback Callback,
	void* UserData,
	uint8* ErrorBuffer,
	int32 ErrorCapacity);

using FFinareOpenNativeObjectScopeV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64* OutScope);

using FFinareCloseNativeObjectScopeV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope);

using FFinareReleaseNativeObjectV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Handle);

using FFinareInvokeNativeObjectV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Target,
	uint64 MemberId,
	const FFinareValueV2* Arguments,
	uint32 ArgumentCount,
	FFinareValueV2* OutResult,
	uint64* OutHandle);

using FFinareBorrowNativeObjectMemoryV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Target,
	uint64 MemberId,
	uint8 Kind,
	uint32 Size,
	uint8 bWrite,
	FFinareMemoryCallback Callback,
	void* UserData);

using FFinareBeginNativeObjectTextV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Target,
	uint64 MemberId,
	const FFinareValueV2* Arguments,
	uint32 ArgumentCount,
	const uint8* InputData,
	uint32 InputLength,
	uint64* OutToken,
	uint32* OutRequiredBytes);

using FFinareReadNativeObjectTextV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Token,
	uint8* OutputBuffer,
	uint32 OutputCapacity,
	uint32* OutRequiredBytes,
	FFinareValueV2* OutResult,
	uint64* OutHandle);

using FFinareDiscardNativeObjectTextV2 = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Token);

using FFinareOpenCallbackScopeV2 = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64* OutScope);

using FFinareCloseCallbackScopeV2 = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope);

using FFinareRegisterCallbackV2 = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	const uint8* SignaturePathData,
	uint32 SignaturePathLength,
	FFinareCallback Callback,
	void* UserData,
	uint64* OutToken);

using FFinareReleaseCallbackV2 = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Token);

/** Sub-table 1: Unified property, function, fast-scalar, correlated, and NativeData dispatch. */
struct alignas(8) FFinareDispatchApiV2
{
	uint32 StructSize = sizeof(FFinareDispatchApiV2);
	uint32 ValueSize = sizeof(FFinareValueV2);
	uint32 CallFrameSize = sizeof(FFinareCallFrameV2);
	uint32 Reserved = 0;
	uint64 Capabilities = 0;
	FFinareExecuteByPathV2 ReadPropertyByPath = nullptr;
	FFinareExecuteByPathV2 WritePropertyByPath = nullptr;
	FFinareExecuteByPathV2 InvokeByPath = nullptr;
	FFinareNativeExecuteByIdV3 ReadPropertyById = nullptr;
	FFinareNativeExecuteByIdV3 WritePropertyById = nullptr;
	FFinareNativeExecuteByIdV3 InvokeById = nullptr;
	FFinareNativeInvokeInt32x2ByIdV3 InvokeInt32x2ById = nullptr;
	FFinareNativeInvokeFixedByIdV3 InvokeFixedById = nullptr;
	FFinareNativeInvokeCorrelatedByIdV3 InvokeCorrelatedById = nullptr;
	FFinareNativeReleaseCorrelatedResultV3 ReleaseCorrelatedResult = nullptr;
	FFinareExecuteNativeDataV2 ExecuteNativeData = nullptr;
	FFinareBorrowNativeDataV2 BorrowNativeData = nullptr;
};

/** Sub-table 2: Unified UObject reference leases and non-UObject native objects. */
struct alignas(8) FFinareObjectApiV2
{
	uint32 StructSize = sizeof(FFinareObjectApiV2);
	uint32 ValueSize = sizeof(FFinareValueV2);
	uint64 NativeObjectCapabilities = 0;
	FFinareOpenUObjectReferenceScope OpenUObjectScope = nullptr;
	FFinareCloseUObjectReferenceScope CloseUObjectScope = nullptr;
	FFinareRetainUObjectReference RetainUObject = nullptr;
	FFinareReleaseUObjectReference ReleaseUObject = nullptr;
	FFinareOpenNativeObjectScopeV2 OpenNativeScope = nullptr;
	FFinareCloseNativeObjectScopeV2 CloseNativeScope = nullptr;
	FFinareReleaseNativeObjectV2 ReleaseNativeObject = nullptr;
	FFinareInvokeNativeObjectV2 InvokeNativeObject = nullptr;
	FFinareBorrowNativeObjectMemoryV2 BorrowNativeObjectMemory = nullptr;
	uint32 MaxTextInputBytes = 0;
	uint32 MaxTextOutputBytes = 0;
	uint32 MaxTextPendingBytes = 0;
	uint32 MaxTextPendingCount = 0;
	FFinareBeginNativeObjectTextV2 BeginNativeText = nullptr;
	FFinareReadNativeObjectTextV2 ReadNativeText = nullptr;
	FFinareDiscardNativeObjectTextV2 DiscardNativeText = nullptr;
};

/** Sub-table 3: Unified reflected event subscriptions and callback scopes. */
struct alignas(8) FFinareCallbackApiV2
{
	uint32 StructSize = sizeof(FFinareCallbackApiV2);
	uint32 EventFrameSize = sizeof(FFinareNativeEventFrameV4);
	uint32 CallbackRequestSize = sizeof(FFinareCallbackRequest);
	uint32 CallbackResponseSize = sizeof(FFinareCallbackResponse);
	FFinareNativeSubscribeEventV4 SubscribeEvent = nullptr;
	FFinareNativeUnsubscribeEventV4 UnsubscribeEvent = nullptr;
	FFinareOpenCallbackScopeV2 OpenCallbackScope = nullptr;
	FFinareCloseCallbackScopeV2 CloseCallbackScope = nullptr;
	FFinareRegisterCallbackV2 RegisterCallback = nullptr;
	FFinareReleaseCallbackV2 ReleaseCallback = nullptr;
};

/** Sub-table 4: Data-plane and async/latent World service sub-tables. */
struct alignas(8) FFinareServiceApiV2
{
	uint32 StructSize = sizeof(FFinareServiceApiV2);
	uint32 Reserved = 0;
	const FFinareSharedDataTransportV4* SharedData = nullptr;
	const FFinareGameplayDataTransportV4* GameplayData = nullptr;
	const FFinareAsyncTransportV5* Async = nullptr;
};

/** Sub-table 5: Single-bootstrap native-to-managed entry point table populated by CoreCLR. */
struct alignas(8) FFinareManagedEntryApiV2
{
	uint32 AbiVersion = UE::Finare::HostAbiV2::AbiVersion;
	uint32 StructSize = sizeof(FFinareManagedEntryApiV2);
	uint32 ValueSize = sizeof(FFinareValueV2);
	uint32 CallFrameSize = sizeof(FFinareCallFrameV2);

	int32 (FINARE_ABI_CALL *CreateWorld)(uint64 WorldHostId, void* Context, const FFinareHostApiV2* HostApi) = nullptr;
	int32 (FINARE_ABI_CALL *DestroyWorld)(uint64 WorldHostId) = nullptr;
	int32 (FINARE_ABI_CALL *GetWorldCount)() = nullptr;
	int32 (FINARE_ABI_CALL *CollectRetiredLoadContexts)() = nullptr;
	int32 (FINARE_ABI_CALL *CreateScript)(
		uint64 WorldHostId, uint64 InstanceId, uint64 Host, uint64 Target,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength) = nullptr;
	int32 (FINARE_ABI_CALL *CreateScriptWithBlueprintContract)(
		uint64 WorldHostId, uint64 InstanceId, uint64 Host, uint64 Target,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength,
		const uint8* ContractData, int32 ContractLength) = nullptr;
	int32 (FINARE_ABI_CALL *TickScript)(uint64 WorldHostId, uint64 InstanceId, float DeltaSeconds) = nullptr;
	int32 (FINARE_ABI_CALL *ConfigureScriptDebug)(
		uint64 WorldHostId, uint64 InstanceId, const uint8* ConfigurationData, int32 ConfigurationLength) = nullptr;
	int32 (FINARE_ABI_CALL *BeginScriptDebugTick)(uint64 WorldHostId, uint64 InstanceId, float DeltaSeconds) = nullptr;
	int32 (FINARE_ABI_CALL *GetScriptDebugState)(
		uint64 WorldHostId, uint64 InstanceId, uint8* Buffer, int32 BufferCapacity) = nullptr;
	int32 (FINARE_ABI_CALL *GetScriptReloadState)(
		uint64 WorldHostId, uint64 InstanceId, uint8* Buffer, int32 BufferCapacity) = nullptr;
	int32 (FINARE_ABI_CALL *SetScriptProfilerEnabled)(uint64 WorldHostId, uint64 InstanceId, int32 Enabled) = nullptr;
	int32 (FINARE_ABI_CALL *GetScriptProfilerTrace)(
		uint64 WorldHostId, uint64 InstanceId, uint8* Buffer, int32 BufferCapacity) = nullptr;
	int32 (FINARE_ABI_CALL *ControlScriptDebug)(
		uint64 WorldHostId, uint64 InstanceId, int32 Control, const uint8* PauseIdData, int32 PauseIdLength) = nullptr;
	int32 (FINARE_ABI_CALL *DisableScriptDebug)(uint64 WorldHostId, uint64 InstanceId) = nullptr;
	int32 (FINARE_ABI_CALL *IsScriptDebugActive)(uint64 WorldHostId, uint64 InstanceId) = nullptr;
	int32 (FINARE_ABI_CALL *DispatchEvent)(
		uint64 WorldHostId, uint64 InstanceId, int32 EventKind, uint64 Source, uint64 Argument) = nullptr;
	int32 (FINARE_ABI_CALL *InvokeScriptFunctionV2)(
		uint64 WorldHostId, uint64 InstanceId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength,
		const uint8* FunctionNameData, int32 FunctionNameLength,
		FFinareCallFrameV2* Frame) = nullptr;
	int32 (FINARE_ABI_CALL *ReloadScript)(
		uint64 WorldHostId, uint64 InstanceId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength) = nullptr;
	int32 (FINARE_ABI_CALL *PrepareScriptReload)(
		uint64 WorldHostId, uint64 InstanceId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength) = nullptr;
	int32 (FINARE_ABI_CALL *CommitScriptReload)(uint64 WorldHostId, uint64 InstanceId, int32 CandidateGeneration) = nullptr;
	int32 (FINARE_ABI_CALL *AbortScriptReload)(uint64 WorldHostId, uint64 InstanceId, int32 CandidateGeneration) = nullptr;
	int32 (FINARE_ABI_CALL *FinalizeScriptReload)(uint64 WorldHostId, uint64 InstanceId, int32 CandidateGeneration) = nullptr;
	int32 (FINARE_ABI_CALL *PrepareStaticLibraryReload)(
		uint64 WorldHostId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength) = nullptr;
	int32 (FINARE_ABI_CALL *CommitStaticLibraryReload)(
		uint64 WorldHostId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength,
		int32 CandidateGeneration) = nullptr;
	int32 (FINARE_ABI_CALL *AbortStaticLibraryReload)(
		uint64 WorldHostId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength,
		int32 CandidateGeneration) = nullptr;
	int32 (FINARE_ABI_CALL *FinalizeStaticLibraryReload)(
		uint64 WorldHostId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength,
		int32 CandidateGeneration) = nullptr;
	int32 (FINARE_ABI_CALL *DestroyScript)(uint64 WorldHostId, uint64 InstanceId) = nullptr;
	int32 (FINARE_ABI_CALL *GetScriptCount)(uint64 WorldHostId) = nullptr;
	int32 (FINARE_ABI_CALL *GetInvocationMetrics)(
		uint64 WorldHostId, uint64* OutCallFrameInvocationCount, uint64* OutLegacyInvocationCount) = nullptr;
	int32 (FINARE_ABI_CALL *GetLastError)(uint64 WorldHostId, uint8* Buffer, int32 BufferCapacity) = nullptr;
	int32 (FINARE_ABI_CALL *HasConstruction)(
		const uint8* ProgramData, int32 ProgramLength,
		const uint8* TypeData, int32 TypeLength,
		uint8* ErrorBuffer, int32 ErrorCapacity) = nullptr;
	int32 (FINARE_ABI_CALL *ConstructScript)(
		void* Context, const FFinareHostApiV2* HostApi, const void* Operations,
		uint64 Host, int32 bIsCDO,
		const uint8* ProgramData, int32 ProgramLength,
		const uint8* TypeData, int32 TypeLength,
		uint8* ErrorBuffer, int32 ErrorCapacity) = nullptr;
};

/** Root unified ABI v2.0 contract connecting UE C++ host and managed CoreCLR runtime. */
struct alignas(8) FFinareHostApiV2
{
	uint32 AbiVersion = UE::Finare::HostAbiV2::AbiVersion;
	uint32 StructSize = sizeof(FFinareHostApiV2);
	uint64 Capabilities = 0;
	uint8 (FINARE_ABI_CALL *RetainContext)(void* Context) = nullptr;
	void (FINARE_ABI_CALL *ReleaseContext)(void* Context) = nullptr;
	const FFinareDispatchApiV2* Dispatch = nullptr;
	const FFinareObjectApiV2* Objects = nullptr;
	const FFinareCallbackApiV2* Callbacks = nullptr;
	const FFinareServiceApiV2* Services = nullptr;
	const FFinareManagedEntryApiV2* ManagedEntry = nullptr;
};

static_assert(std::is_standard_layout_v<FFinareDispatchApiV2>);
static_assert(std::is_trivially_copyable_v<FFinareDispatchApiV2>);
static_assert(sizeof(FFinareDispatchApiV2) == 120);
static_assert(alignof(FFinareDispatchApiV2) == 8);
static_assert(STRUCT_OFFSET(FFinareDispatchApiV2, Capabilities) == 16);
static_assert(STRUCT_OFFSET(FFinareDispatchApiV2, ReadPropertyByPath) == 24);
static_assert(STRUCT_OFFSET(FFinareDispatchApiV2, ReadPropertyById) == 48);
static_assert(STRUCT_OFFSET(FFinareDispatchApiV2, ExecuteNativeData) == 104);
static_assert(STRUCT_OFFSET(FFinareDispatchApiV2, BorrowNativeData) == 112);

static_assert(std::is_standard_layout_v<FFinareObjectApiV2>);
static_assert(std::is_trivially_copyable_v<FFinareObjectApiV2>);
static_assert(sizeof(FFinareObjectApiV2) == 128);
static_assert(alignof(FFinareObjectApiV2) == 8);
static_assert(STRUCT_OFFSET(FFinareObjectApiV2, NativeObjectCapabilities) == 8);
static_assert(STRUCT_OFFSET(FFinareObjectApiV2, OpenUObjectScope) == 16);
static_assert(STRUCT_OFFSET(FFinareObjectApiV2, OpenNativeScope) == 48);
static_assert(STRUCT_OFFSET(FFinareObjectApiV2, MaxTextInputBytes) == 88);
static_assert(STRUCT_OFFSET(FFinareObjectApiV2, BeginNativeText) == 104);

static_assert(std::is_standard_layout_v<FFinareCallbackApiV2>);
static_assert(std::is_trivially_copyable_v<FFinareCallbackApiV2>);
static_assert(sizeof(FFinareCallbackApiV2) == 64);
static_assert(alignof(FFinareCallbackApiV2) == 8);
static_assert(STRUCT_OFFSET(FFinareCallbackApiV2, SubscribeEvent) == 16);
static_assert(STRUCT_OFFSET(FFinareCallbackApiV2, OpenCallbackScope) == 32);

static_assert(std::is_standard_layout_v<FFinareServiceApiV2>);
static_assert(std::is_trivially_copyable_v<FFinareServiceApiV2>);
static_assert(sizeof(FFinareServiceApiV2) == 32);
static_assert(alignof(FFinareServiceApiV2) == 8);
static_assert(STRUCT_OFFSET(FFinareServiceApiV2, SharedData) == 8);
static_assert(STRUCT_OFFSET(FFinareServiceApiV2, Async) == 24);

static_assert(std::is_standard_layout_v<FFinareManagedEntryApiV2>);
static_assert(std::is_trivially_copyable_v<FFinareManagedEntryApiV2>);
static_assert(sizeof(FFinareManagedEntryApiV2) == 280);
static_assert(alignof(FFinareManagedEntryApiV2) == 8);
static_assert(STRUCT_OFFSET(FFinareManagedEntryApiV2, CreateWorld) == 16);
static_assert(STRUCT_OFFSET(FFinareManagedEntryApiV2, InvokeScriptFunctionV2) == 152);
static_assert(STRUCT_OFFSET(FFinareManagedEntryApiV2, ConstructScript) == 272);

static_assert(std::is_standard_layout_v<FFinareHostApiV2>);
static_assert(std::is_trivially_copyable_v<FFinareHostApiV2>);
static_assert(sizeof(FFinareHostApiV2) == 72);
static_assert(alignof(FFinareHostApiV2) == 8);
static_assert(STRUCT_OFFSET(FFinareHostApiV2, Capabilities) == 8);
static_assert(STRUCT_OFFSET(FFinareHostApiV2, RetainContext) == 16);
static_assert(STRUCT_OFFSET(FFinareHostApiV2, Dispatch) == 32);
static_assert(STRUCT_OFFSET(FFinareHostApiV2, ManagedEntry) == 64);

extern "C" FINARERUNTIME_API const FFinareHostApiV2* Finare_GetHostApiV2();
