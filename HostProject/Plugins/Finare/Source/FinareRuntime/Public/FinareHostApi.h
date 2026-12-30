#pragma once

#include "CoreMinimal.h"
#include "FinareNativeTransport.h"

#include <type_traits>

#if PLATFORM_WINDOWS
#define FINARE_ABI_CALL __cdecl
#else
#define FINARE_ABI_CALL
#endif

struct FFinareHostApi;

namespace UE::Finare::HostAbi
{
	inline constexpr uint32 AbiVersion = 2;
}

enum class EFinareHostCapabilities : uint64
{
	None = 0,
	Dispatch = 1ull << 0,
	Objects = 1ull << 1,
	Callbacks = 1ull << 2,
	Services = 1ull << 3,
	ManagedEntry = 1ull << 4,
};

ENUM_CLASS_FLAGS(EFinareHostCapabilities);

enum class EFinareNativeObjectCapabilities : uint64
{
	None = 0,
	ObjectArguments = 1ull << 0,
	TextLane = 1ull << 1,
	MemoryBorrow = 1ull << 2,
};

ENUM_CLASS_FLAGS(EFinareNativeObjectCapabilities);

using FFinareExecuteByPath = void (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	const uint8* PathData,
	int32 PathLength,
	FFinareNativeCallFrame* Frame);

using FFinareExecuteNativeData = void (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	const uint8* PathData,
	int32 PathLength,
	uint8 Operation,
	FFinareNativeCallFrame* Frame);

using FFinareBorrowNativeData = uint8 (FINARE_ABI_CALL *)(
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

using FFinareOpenNativeObjectScope = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64* OutScope);

using FFinareCloseNativeObjectScope = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope);

using FFinareReleaseNativeObject = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Handle);

using FFinareInvokeNativeObject = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Target,
	uint64 MemberId,
	const FFinareNativeValue* Arguments,
	uint32 ArgumentCount,
	FFinareNativeValue* OutResult,
	uint64* OutHandle);

using FFinareBorrowNativeObjectMemory = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Target,
	uint64 MemberId,
	uint8 Kind,
	uint32 Size,
	uint8 bWrite,
	FFinareMemoryCallback Callback,
	void* UserData);

using FFinareBeginNativeObjectText = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Target,
	uint64 MemberId,
	const FFinareNativeValue* Arguments,
	uint32 ArgumentCount,
	const uint8* InputData,
	uint32 InputLength,
	uint64* OutToken,
	uint32* OutRequiredBytes);

using FFinareReadNativeObjectText = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Token,
	uint8* OutputBuffer,
	uint32 OutputCapacity,
	uint32* OutRequiredBytes,
	FFinareNativeValue* OutResult,
	uint64* OutHandle);

using FFinareDiscardNativeObjectText = EFinareNativeObjectStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Token);

using FFinareOpenCallbackScope = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64* OutScope);

using FFinareCloseCallbackScope = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope);

using FFinareRegisterCallback = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	const uint8* SignaturePathData,
	uint32 SignaturePathLength,
	FFinareCallback Callback,
	void* UserData,
	uint64* OutToken);

using FFinareReleaseCallback = EFinareCallbackStatus (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Scope,
	uint64 Token);

using FFinareTryReadScalarPropertyById = uint8 (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	uint64 MemberId,
	FFinareNativeValue* OutValue);

using FFinareTryWriteScalarPropertyById = uint8 (FINARE_ABI_CALL *)(
	void* Context,
	uint64 Target,
	uint64 MemberId,
	const FFinareNativeValue* Value);

/** Sub-table 1: Unified property, function, fast-scalar, correlated, and NativeData dispatch. */
struct alignas(8) FFinareDispatchApi
{
	uint32 StructSize = sizeof(FFinareDispatchApi);
	uint32 ValueSize = sizeof(FFinareNativeValue);
	uint32 CallFrameSize = sizeof(FFinareNativeCallFrame);
	uint32 Reserved = 0;
	uint64 Capabilities = 0;
	FFinareExecuteByPath ReadPropertyByPath = nullptr;
	FFinareExecuteByPath WritePropertyByPath = nullptr;
	FFinareExecuteByPath InvokeByPath = nullptr;
	FFinareNativeExecuteById ReadPropertyById = nullptr;
	FFinareNativeExecuteById WritePropertyById = nullptr;
	FFinareNativeExecuteById InvokeById = nullptr;
	FFinareNativeInvokeInt32x2ById InvokeInt32x2ById = nullptr;
	FFinareNativeInvokeFixedById InvokeFixedById = nullptr;
	FFinareNativeInvokeCorrelatedById InvokeCorrelatedById = nullptr;
	FFinareNativeReleaseCorrelatedResult ReleaseCorrelatedResult = nullptr;
	FFinareExecuteNativeData ExecuteNativeData = nullptr;
	FFinareBorrowNativeData BorrowNativeData = nullptr;
	FFinareTryReadScalarPropertyById TryReadScalarPropertyById = nullptr;
	FFinareTryWriteScalarPropertyById TryWriteScalarPropertyById = nullptr;
};

/** Sub-table 2: Unified UObject reference leases and non-UObject native objects. */
struct alignas(8) FFinareObjectApi
{
	uint32 StructSize = sizeof(FFinareObjectApi);
	uint32 ValueSize = sizeof(FFinareNativeValue);
	uint64 NativeObjectCapabilities = 0;
	FFinareOpenUObjectReferenceScope OpenUObjectScope = nullptr;
	FFinareCloseUObjectReferenceScope CloseUObjectScope = nullptr;
	FFinareRetainUObjectReference RetainUObject = nullptr;
	FFinareReleaseUObjectReference ReleaseUObject = nullptr;
	FFinareOpenNativeObjectScope OpenNativeScope = nullptr;
	FFinareCloseNativeObjectScope CloseNativeScope = nullptr;
	FFinareReleaseNativeObject ReleaseNativeObject = nullptr;
	FFinareInvokeNativeObject InvokeNativeObject = nullptr;
	FFinareBorrowNativeObjectMemory BorrowNativeObjectMemory = nullptr;
	uint32 MaxTextInputBytes = 0;
	uint32 MaxTextOutputBytes = 0;
	uint32 MaxTextPendingBytes = 0;
	uint32 MaxTextPendingCount = 0;
	FFinareBeginNativeObjectText BeginNativeText = nullptr;
	FFinareReadNativeObjectText ReadNativeText = nullptr;
	FFinareDiscardNativeObjectText DiscardNativeText = nullptr;
};

/** Sub-table 3: Unified reflected event subscriptions and callback scopes. */
struct alignas(8) FFinareCallbackApi
{
	uint32 StructSize = sizeof(FFinareCallbackApi);
	uint32 EventFrameSize = sizeof(FFinareNativeEventFrame);
	uint32 CallbackRequestSize = sizeof(FFinareCallbackRequest);
	uint32 CallbackResponseSize = sizeof(FFinareCallbackResponse);
	FFinareNativeSubscribeEvent SubscribeEvent = nullptr;
	FFinareNativeUnsubscribeEvent UnsubscribeEvent = nullptr;
	FFinareOpenCallbackScope OpenCallbackScope = nullptr;
	FFinareCloseCallbackScope CloseCallbackScope = nullptr;
	FFinareRegisterCallback RegisterCallback = nullptr;
	FFinareReleaseCallback ReleaseCallback = nullptr;
};

/** Sub-table 4: Data-plane and async/latent World service sub-tables. */
struct alignas(8) FFinareServiceApi
{
	uint32 StructSize = sizeof(FFinareServiceApi);
	uint32 Reserved = 0;
	const FFinareSharedDataTransport* SharedData = nullptr;
	const FFinareGameplayDataTransport* GameplayData = nullptr;
	const FFinareAsyncTransport* Async = nullptr;
};

/** Sub-table 5: Single-bootstrap native-to-managed entry point table populated by CoreCLR. */
struct alignas(8) FFinareManagedEntryApi
{
	uint32 AbiVersion = UE::Finare::HostAbi::AbiVersion;
	uint32 StructSize = sizeof(FFinareManagedEntryApi);
	uint32 ValueSize = sizeof(FFinareNativeValue);
	uint32 CallFrameSize = sizeof(FFinareNativeCallFrame);

	int32 (FINARE_ABI_CALL *CreateWorld)(uint64 WorldHostId, void* Context, const FFinareHostApi* HostApi) = nullptr;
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
	int32 (FINARE_ABI_CALL *InvokeScriptFunction)(
		uint64 WorldHostId, uint64 InstanceId,
		const uint8* AssemblyPathData, int32 AssemblyPathLength,
		const uint8* TypeNameData, int32 TypeNameLength,
		const uint8* FunctionNameData, int32 FunctionNameLength,
		FFinareNativeCallFrame* Frame) = nullptr;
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
		void* Context, const FFinareHostApi* HostApi, const void* Operations,
		uint64 Host, int32 bIsCDO,
		const uint8* ProgramData, int32 ProgramLength,
		const uint8* TypeData, int32 TypeLength,
		uint8* ErrorBuffer, int32 ErrorCapacity) = nullptr;
};

/** Root unified ABI v2.0 contract connecting UE C++ host and managed CoreCLR runtime. */
struct alignas(8) FFinareHostApi
{
	uint32 AbiVersion = UE::Finare::HostAbi::AbiVersion;
	uint32 StructSize = sizeof(FFinareHostApi);
	uint64 Capabilities = 0;
	uint8 (FINARE_ABI_CALL *RetainContext)(void* Context) = nullptr;
	void (FINARE_ABI_CALL *ReleaseContext)(void* Context) = nullptr;
	const FFinareDispatchApi* Dispatch = nullptr;
	const FFinareObjectApi* Objects = nullptr;
	const FFinareCallbackApi* Callbacks = nullptr;
	const FFinareServiceApi* Services = nullptr;
	const FFinareManagedEntryApi* ManagedEntry = nullptr;
};

static_assert(std::is_standard_layout_v<FFinareDispatchApi>);
static_assert(std::is_trivially_copyable_v<FFinareDispatchApi>);
static_assert(sizeof(FFinareDispatchApi) == 136);
static_assert(alignof(FFinareDispatchApi) == 8);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, Capabilities) == 16);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, ReadPropertyByPath) == 24);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, ReadPropertyById) == 48);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, ExecuteNativeData) == 104);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, BorrowNativeData) == 112);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, TryReadScalarPropertyById) == 120);
static_assert(STRUCT_OFFSET(FFinareDispatchApi, TryWriteScalarPropertyById) == 128);

static_assert(std::is_standard_layout_v<FFinareObjectApi>);
static_assert(std::is_trivially_copyable_v<FFinareObjectApi>);
static_assert(sizeof(FFinareObjectApi) == 128);
static_assert(alignof(FFinareObjectApi) == 8);
static_assert(STRUCT_OFFSET(FFinareObjectApi, NativeObjectCapabilities) == 8);
static_assert(STRUCT_OFFSET(FFinareObjectApi, OpenUObjectScope) == 16);
static_assert(STRUCT_OFFSET(FFinareObjectApi, OpenNativeScope) == 48);
static_assert(STRUCT_OFFSET(FFinareObjectApi, MaxTextInputBytes) == 88);
static_assert(STRUCT_OFFSET(FFinareObjectApi, BeginNativeText) == 104);

static_assert(std::is_standard_layout_v<FFinareCallbackApi>);
static_assert(std::is_trivially_copyable_v<FFinareCallbackApi>);
static_assert(sizeof(FFinareCallbackApi) == 64);
static_assert(alignof(FFinareCallbackApi) == 8);
static_assert(STRUCT_OFFSET(FFinareCallbackApi, SubscribeEvent) == 16);
static_assert(STRUCT_OFFSET(FFinareCallbackApi, OpenCallbackScope) == 32);

static_assert(std::is_standard_layout_v<FFinareServiceApi>);
static_assert(std::is_trivially_copyable_v<FFinareServiceApi>);
static_assert(sizeof(FFinareServiceApi) == 32);
static_assert(alignof(FFinareServiceApi) == 8);
static_assert(STRUCT_OFFSET(FFinareServiceApi, SharedData) == 8);
static_assert(STRUCT_OFFSET(FFinareServiceApi, Async) == 24);

static_assert(std::is_standard_layout_v<FFinareManagedEntryApi>);
static_assert(std::is_trivially_copyable_v<FFinareManagedEntryApi>);
static_assert(sizeof(FFinareManagedEntryApi) == 280);
static_assert(alignof(FFinareManagedEntryApi) == 8);
static_assert(STRUCT_OFFSET(FFinareManagedEntryApi, CreateWorld) == 16);
static_assert(STRUCT_OFFSET(FFinareManagedEntryApi, InvokeScriptFunction) == 152);
static_assert(STRUCT_OFFSET(FFinareManagedEntryApi, ConstructScript) == 272);

static_assert(std::is_standard_layout_v<FFinareHostApi>);
static_assert(std::is_trivially_copyable_v<FFinareHostApi>);
static_assert(sizeof(FFinareHostApi) == 72);
static_assert(alignof(FFinareHostApi) == 8);
static_assert(STRUCT_OFFSET(FFinareHostApi, Capabilities) == 8);
static_assert(STRUCT_OFFSET(FFinareHostApi, RetainContext) == 16);
static_assert(STRUCT_OFFSET(FFinareHostApi, Dispatch) == 32);
static_assert(STRUCT_OFFSET(FFinareHostApi, ManagedEntry) == 64);

extern "C" FINARERUNTIME_API const FFinareHostApi* Finare_GetHostApi();
