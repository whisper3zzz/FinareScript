#include "FinareCoreClrHost.h"

#include "Containers/StringConv.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Templates/Greater.h"

#if PLATFORM_WINDOWS
#define FINARE_HOSTFXR_CALLTYPE __cdecl
#define FINARE_CORECLR_DELEGATE_CALLTYPE __stdcall
using FFinareHostChar = wchar_t;
#else
#define FINARE_HOSTFXR_CALLTYPE
#define FINARE_CORECLR_DELEGATE_CALLTYPE
using FFinareHostChar = char;
#endif

namespace UE::Finare::CoreClr::Private
{
	using FHostFxrInitialize = int32(FINARE_HOSTFXR_CALLTYPE *)(
		const FFinareHostChar* RuntimeConfigPath,
		const void* Parameters,
		void** HostContext);
	using FHostFxrGetRuntimeDelegate = int32(FINARE_HOSTFXR_CALLTYPE *)(
		void* HostContext,
		int32 DelegateType,
		void** Delegate);
	using FHostFxrClose = int32(FINARE_HOSTFXR_CALLTYPE *)(void* HostContext);
	using FLoadAssemblyAndGetFunctionPointer = int32(
		FINARE_CORECLR_DELEGATE_CALLTYPE *)(
		const FFinareHostChar* AssemblyPath,
		const FFinareHostChar* TypeName,
		const FFinareHostChar* MethodName,
		const FFinareHostChar* DelegateTypeName,
		void* Reserved,
		void** Delegate);
	using FGetLastErrorEntryPoint = int32(FINARE_ABI_CALL *)(
		uint64 WorldHostId,
		uint8* Buffer,
		int32 BufferCapacity);
	using FGetScriptDebugStateEntryPoint = int32(FINARE_ABI_CALL *)(
		uint64 WorldHostId,
		uint64 InstanceId,
		uint8* Buffer,
		int32 BufferCapacity);
	using FGetManagedEntryApiV2EntryPoint = int32(FINARE_ABI_CALL *)(
		FFinareManagedEntryApiV2* OutApi);

	bool IsManagedEntryApiComplete(const FFinareManagedEntryApiV2& Api)
	{
		return Api.CreateWorld != nullptr &&
			Api.DestroyWorld != nullptr &&
			Api.GetWorldCount != nullptr &&
			Api.CollectRetiredLoadContexts != nullptr &&
			Api.CreateScript != nullptr &&
			Api.CreateScriptWithBlueprintContract != nullptr &&
			Api.TickScript != nullptr &&
			Api.ConfigureScriptDebug != nullptr &&
			Api.BeginScriptDebugTick != nullptr &&
			Api.GetScriptDebugState != nullptr &&
			Api.GetScriptReloadState != nullptr &&
			Api.SetScriptProfilerEnabled != nullptr &&
			Api.GetScriptProfilerTrace != nullptr &&
			Api.ControlScriptDebug != nullptr &&
			Api.DisableScriptDebug != nullptr &&
			Api.IsScriptDebugActive != nullptr &&
			Api.DispatchEvent != nullptr &&
			Api.InvokeScriptFunctionV2 != nullptr &&
			Api.ReloadScript != nullptr &&
			Api.PrepareScriptReload != nullptr &&
			Api.CommitScriptReload != nullptr &&
			Api.AbortScriptReload != nullptr &&
			Api.FinalizeScriptReload != nullptr &&
			Api.PrepareStaticLibraryReload != nullptr &&
			Api.CommitStaticLibraryReload != nullptr &&
			Api.AbortStaticLibraryReload != nullptr &&
			Api.FinalizeStaticLibraryReload != nullptr &&
			Api.DestroyScript != nullptr &&
			Api.GetScriptCount != nullptr &&
			Api.GetInvocationMetrics != nullptr &&
			Api.GetLastError != nullptr &&
			Api.HasConstruction != nullptr &&
			Api.ConstructScript != nullptr;
	}

	constexpr int32 LoadAssemblyAndGetFunctionPointerDelegateType = 5;
	constexpr int32 MaximumManagedBoundaryErrorBytes = 1024 * 1024;
	constexpr int32 MaximumManagedDebugStateBytes = 4 * 1024 * 1024;

	FString ReadManagedUtf8(
		FGetLastErrorEntryPoint EntryPoint,
		int32 MaximumBytes,
		uint64 WorldHostId)
	{
		if (EntryPoint == nullptr)
		{
			return {};
		}
		const int32 RequiredBytes = EntryPoint(WorldHostId, nullptr, 0);
		if (RequiredBytes <= 0 || RequiredBytes > MaximumBytes)
		{
			return {};
		}
		TArray<uint8> Buffer;
		Buffer.SetNumZeroed(RequiredBytes + 1);
		const int32 WrittenBytes = EntryPoint(
			WorldHostId,
			Buffer.GetData(),
			Buffer.Num());
		if (WrittenBytes <= 0 || WrittenBytes > RequiredBytes)
		{
			return {};
		}
		return FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Buffer.GetData())));
	}

	FString ReadManagedDebugState(
		FGetScriptDebugStateEntryPoint EntryPoint,
		uint64 WorldHostId,
		uint64 InstanceId)
	{
		if (EntryPoint == nullptr)
		{
			return {};
		}
		int32 RequiredBytes = EntryPoint(WorldHostId, InstanceId, nullptr, 0);
		for (int32 Attempt = 0; Attempt < 4; ++Attempt)
		{
			if (RequiredBytes <= 0 || RequiredBytes > MaximumManagedDebugStateBytes)
			{
				return {};
			}
			TArray<uint8> Buffer;
			Buffer.SetNumZeroed(RequiredBytes + 1);
			const int32 WrittenBytes = EntryPoint(
				WorldHostId,
				InstanceId,
				Buffer.GetData(),
				Buffer.Num());
			if (WrittenBytes <= 0 || WrittenBytes > MaximumManagedDebugStateBytes)
			{
				return {};
			}
			if (WrittenBytes > RequiredBytes)
			{
				// The worker published a larger snapshot between the size query and
				// copy. Retry against the newly reported immutable snapshot size.
				RequiredBytes = WrittenBytes;
				continue;
			}
			return FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Buffer.GetData())));
		}
		return {};
	}

	FString ReadManagedBoundaryError(
		FGetLastErrorEntryPoint EntryPoint,
		uint64 WorldHostId)
	{
		return ReadManagedUtf8(
			EntryPoint,
			MaximumManagedBoundaryErrorBytes,
			WorldHostId);
	}

	FString DescribeManagedFailure(
		const TCHAR* Operation,
		int32 Status,
		FGetLastErrorEntryPoint ErrorEntryPoint,
		uint64 WorldHostId)
	{
		const FString Detail = ReadManagedBoundaryError(ErrorEntryPoint, WorldHostId);
		return Detail.IsEmpty()
			       ? FString::Printf(TEXT("%s failed with status %d."), Operation, Status)
			       : FString::Printf(
				       TEXT("%s failed with status %d.%s%s"),
				       Operation,
				       Status,
				       LINE_TERMINATOR,
				       *Detail);
	}

	FString GetHostFxrFileName()
	{
#if PLATFORM_WINDOWS
		return TEXT("hostfxr.dll");
#elif PLATFORM_MAC
		return TEXT("libhostfxr.dylib");
#else
		return TEXT("libhostfxr.so");
#endif
	}

	FString GetPlatformDotNetDirectory()
	{
#if PLATFORM_WINDOWS
		return TEXT("win-x64");
#elif PLATFORM_MAC && PLATFORM_CPU_ARM_FAMILY
		return TEXT("mac-arm64");
#elif PLATFORM_MAC
		return TEXT("mac-x64");
#elif PLATFORM_CPU_ARM_FAMILY
		return TEXT("linux-arm64");
#else
		return TEXT("linux-x64");
#endif
	}

	void AddCandidate(TArray<FString>& Candidates, FString Candidate)
	{
		if (!Candidate.IsEmpty())
		{
			FPaths::NormalizeDirectoryName(Candidate);
			Candidates.AddUnique(MoveTemp(Candidate));
		}
	}

	FString FindDotNetRoot()
	{
		TArray<FString> Candidates;
		if (const TSharedPtr<IPlugin> Plugin =
				IPluginManager::Get().FindPlugin(TEXT("Finare"));
			Plugin.IsValid())
		{
			AddCandidate(
				Candidates,
				FPaths::Combine(
					Plugin->GetBaseDir(),
					TEXT("Binaries/ThirdParty/DotNet/10.0"),
					GetPlatformDotNetDirectory()));
		}
		AddCandidate(
			Candidates,
			FPlatformMisc::GetEnvironmentVariable(TEXT("FINARE_DOTNET_ROOT")));
		AddCandidate(
			Candidates,
			FPlatformMisc::GetEnvironmentVariable(TEXT("DOTNET_ROOT")));
		AddCandidate(
			Candidates,
			FPaths::Combine(
				FPaths::EngineDir(),
				TEXT("Binaries/ThirdParty/DotNet/10.0"),
				GetPlatformDotNetDirectory()));

		for (const FString& Candidate : Candidates)
		{
			if (IFileManager::Get().DirectoryExists(*FPaths::Combine(Candidate, TEXT("host/fxr"))))
			{
				return Candidate;
			}
		}
		return {};
	}

	FString FindHostFxr(const FString& DotNetRoot)
	{
		const FString FxrRoot = FPaths::Combine(DotNetRoot, TEXT("host/fxr"));
		TArray<FString> Versions;
		IFileManager::Get().FindFiles(Versions, *FPaths::Combine(FxrRoot, TEXT("*")), false, true);
		Versions.Sort(TGreater<FString>());
		for (const FString& Version : Versions)
		{
			const FString Candidate = FPaths::Combine(
				FxrRoot,
				Version,
				GetHostFxrFileName());
			if (IFileManager::Get().FileExists(*Candidate))
			{
				return Candidate;
			}
		}
		return {};
	}

	FString GetRuntimeConfigPath()
	{
		const TSharedPtr<IPlugin> Plugin =
			IPluginManager::Get().FindPlugin(TEXT("Finare"));
		return Plugin.IsValid()
			       ? FPaths::Combine(
				       Plugin->GetBaseDir(),
				       TEXT("Resources/Managed/Finare.Unreal.runtimeconfig.json"))
			       : FString();
	}

	FString GetManagedAssemblyPath()
	{
		const TSharedPtr<IPlugin> Plugin =
			IPluginManager::Get().FindPlugin(TEXT("Finare"));
		return Plugin.IsValid()
			       ? FPaths::Combine(
				       Plugin->GetBaseDir(),
				       TEXT("Binaries/Managed/Finare.Unreal.dll"))
			       : FString();
	}
}

FFinareCoreClrHost& FFinareCoreClrHost::Get()
{
	static FFinareCoreClrHost Instance;
	return Instance;
}

bool FFinareCoreClrHost::Initialize()
{
	FScopeLock Lock(&StateLock);
	if (State == EFinareCoreClrHostState::Ready)
	{
		return true;
	}
	if (State == EFinareCoreClrHostState::Failed)
	{
		return false;
	}
	return InitializeLocked();
}

bool FFinareCoreClrHost::HasManagedConstruction(const FString& Program, const FString& Type,
	bool& OutHasHook, FString& OutDigest, FString& OutError)
{
	OutHasHook = false;
	OutDigest.Reset();
	if (!Initialize()) { OutError = TEXT("CoreCLR is unavailable for native construction."); return false; }
	decltype(ManagedEntryApi.HasConstruction) Entry = nullptr;
	{
		FScopeLock Lock(&StateLock);
		Entry = ManagedEntryApi.HasConstruction;
	}
	if (!Entry) { OutError = TEXT("Managed constructor export HasConstruction is unavailable."); return false; }
	FTCHARToUTF8 ProgramUtf8(*Program), TypeUtf8(*Type);
	uint8 Output[4096] = {};
	const int32 Status = Entry(reinterpret_cast<const uint8*>(ProgramUtf8.Get()), ProgramUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeUtf8.Get()), TypeUtf8.Length(), Output, UE_ARRAY_COUNT(Output));
	if (Status < 0) { OutError = UTF8_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(Output)); return false; }
	if (Status == 1)
	{
		OutHasHook = true;
		OutDigest = UTF8_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(Output));
	}
	return true;
}

bool FFinareCoreClrHost::ConstructManagedObject(void* Context, const FFinareHostApiV2* HostApi,
	const void* Operations, uint64 Host, bool bIsCDO, const FString& Program, const FString& Type, FString& OutError)
{
	if (!Initialize()) { OutError = TEXT("CoreCLR is unavailable for native construction."); return false; }
	decltype(ManagedEntryApi.ConstructScript) Entry = nullptr;
	{
		FScopeLock Lock(&StateLock);
		Entry = ManagedEntryApi.ConstructScript;
	}
	if (!Entry) { OutError = TEXT("Managed constructor export ConstructScript is unavailable."); return false; }
	FTCHARToUTF8 ProgramUtf8(*Program), TypeUtf8(*Type);
	uint8 Error[4096] = {};
	const int32 Status = Entry(Context, HostApi, Operations, Host, bIsCDO ? 1 : 0,
		reinterpret_cast<const uint8*>(ProgramUtf8.Get()), ProgramUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeUtf8.Get()), TypeUtf8.Length(), Error, UE_ARRAY_COUNT(Error));
	if (Status != 0) { OutError = UTF8_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(Error)); return false; }
	return true;
}

void FFinareCoreClrHost::Shutdown()
{
	FScopeLock Lock(&StateLock);
	if (ManagedEntryApi.GetWorldCount != nullptr)
	{
		const int32 RemainingWorlds = ManagedEntryApi.GetWorldCount();
		ensureMsgf(
			RemainingWorlds == 0,
			TEXT("Finare CoreCLR host stopped with %d managed Worlds."),
			RemainingWorlds);
	}
	ManagedEntryApi = {};
	LoadAssemblyAndGetFunctionPointer = nullptr;
	if (HostFxrLibrary != nullptr)
	{
		FPlatformProcess::FreeDllHandle(HostFxrLibrary);
		HostFxrLibrary = nullptr;
	}
	LoadedHostFxrPath.Reset();
	LastError.Reset();
	State = EFinareCoreClrHostState::Stopped;
}

EFinareCoreClrHostState FFinareCoreClrHost::GetState() const
{
	FScopeLock Lock(&StateLock);
	return State;
}

bool FFinareCoreClrHost::IsReady() const
{
	return GetState() == EFinareCoreClrHostState::Ready;
}

void* FFinareCoreClrHost::GetLoadAssemblyAndGetFunctionPointer() const
{
	FScopeLock Lock(&StateLock);
	return LoadAssemblyAndGetFunctionPointer;
}

bool FFinareCoreClrHost::CreateManagedWorld(
	uint64 WorldHostId,
	FFinareNativeBridgeContext* Context,
	const FFinareHostApiV2* HostApi,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	FScopeLock Lock(&StateLock);
	if (State != EFinareCoreClrHostState::Ready ||
		ManagedEntryApi.CreateWorld == nullptr)
	{
		OutError = TEXT("The Finare managed World entry point is unavailable.");
		return false;
	}
	const int32 Result = ManagedEntryApi.CreateWorld(WorldHostId, Context, HostApi);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed World creation"),
			Result,
			ManagedEntryApi.GetLastError,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::DestroyManagedWorld(
	uint64 WorldHostId,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	FScopeLock Lock(&StateLock);
	if (State != EFinareCoreClrHostState::Ready ||
		ManagedEntryApi.DestroyWorld == nullptr)
	{
		OutError = TEXT("The Finare managed World entry point is unavailable.");
		return false;
	}
	const int32 Result = ManagedEntryApi.DestroyWorld(WorldHostId);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed World destruction"),
			Result,
			ManagedEntryApi.GetLastError,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::CreateManagedScript(
	uint64 WorldHostId,
	uint64 InstanceId,
	uint64 Host,
	uint64 Target,
	const FString& AssemblyPath,
	const FString& TypeName,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.CreateScript) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.CreateScript == nullptr)
		{
			OutError = TEXT("The Finare managed script entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.CreateScript;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || !IFileManager::Get().FileExists(*AssemblyPath))
	{
		OutError = FString::Printf(
			TEXT("The managed script assembly does not exist: '%s'."),
			*AssemblyPath);
		return false;
	}
	if (TypeName.IsEmpty())
	{
		OutError = TEXT("The managed script type name is empty.");
		return false;
	}

	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		Host,
		Target,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length());
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script creation"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::CreateManagedScriptWithBlueprintContract(
	uint64 WorldHostId,
	uint64 InstanceId,
	uint64 Host,
	uint64 Target,
	const FString& AssemblyPath,
	const FString& TypeName,
	const FString& BlueprintOverrideContractJson,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.CreateScriptWithBlueprintContract) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.CreateScriptWithBlueprintContract == nullptr)
		{
			OutError = TEXT(
				"The validated managed script entry point is unavailable; stage the updated Finare.Unreal runtime.");
			return false;
		}
		EntryPoint = ManagedEntryApi.CreateScriptWithBlueprintContract;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || !IFileManager::Get().FileExists(*AssemblyPath))
	{
		OutError = FString::Printf(
			TEXT("The managed script assembly does not exist: '%s'."),
			*AssemblyPath);
		return false;
	}
	if (TypeName.IsEmpty())
	{
		OutError = TEXT("The managed script type name is empty.");
		return false;
	}
	if (BlueprintOverrideContractJson.IsEmpty())
	{
		OutError = TEXT("The validated Blueprint override activation contract is empty.");
		return false;
	}

	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const FTCHARToUTF8 ContractUtf8(*BlueprintOverrideContractJson);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		Host,
		Target,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length(),
		reinterpret_cast<const uint8*>(ContractUtf8.Get()),
		ContractUtf8.Length());
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Validated managed script creation"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::TickManagedScript(
	uint64 WorldHostId,
	uint64 InstanceId,
	float DeltaSeconds,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.TickScript) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.TickScript == nullptr)
		{
			OutError = TEXT("The Finare managed tick entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.TickScript;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId, DeltaSeconds);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script tick"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::ConfigureManagedScriptDebug(
	uint64 WorldHostId,
	uint64 InstanceId,
	const FString& ConfigurationJson,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.ConfigureScriptDebug) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.ConfigureScriptDebug == nullptr)
		{
			OutError = TEXT("The live World debug configuration entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.ConfigureScriptDebug;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (ConfigurationJson.IsEmpty())
	{
		OutError = TEXT("A live World debug configuration is required.");
		return false;
	}
	const FTCHARToUTF8 ConfigurationUtf8(*ConfigurationJson);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		reinterpret_cast<const uint8*>(ConfigurationUtf8.Get()),
		ConfigurationUtf8.Length());
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Live World debug configuration"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::BeginManagedScriptDebugTick(
	uint64 WorldHostId,
	uint64 InstanceId,
	float DeltaSeconds,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.BeginScriptDebugTick) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.BeginScriptDebugTick == nullptr)
		{
			OutError = TEXT("The live World debug tick entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.BeginScriptDebugTick;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId, DeltaSeconds);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Live World debug tick"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::GetManagedScriptDebugState(
	uint64 WorldHostId,
	uint64 InstanceId,
	FString& OutJson,
	FString& OutError) const
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.GetScriptDebugState) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.GetScriptDebugState == nullptr)
		{
			OutJson.Reset();
			OutError = TEXT("The live World debug state entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.GetScriptDebugState;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	OutJson = ReadManagedDebugState(EntryPoint, WorldHostId, InstanceId);
	if (OutJson.IsEmpty())
	{
		const FString Detail = ReadManagedBoundaryError(ErrorEntryPoint, WorldHostId);
		OutError = Detail.IsEmpty()
			           ? TEXT("The managed script has no live World debug state.")
			           : FString::Printf(
				           TEXT("The managed live World debug state could not be read.%s%s"),
				           LINE_TERMINATOR,
				           *Detail);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::GetManagedScriptReloadState(
	uint64 WorldHostId,
	uint64 InstanceId,
	FString& OutJson,
	FString& OutError) const
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.GetScriptReloadState) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.GetScriptReloadState == nullptr)
		{
			OutJson.Reset();
			OutError = TEXT("The managed reload transaction entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.GetScriptReloadState;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	OutJson = ReadManagedDebugState(EntryPoint, WorldHostId, InstanceId);
	if (OutJson.IsEmpty())
	{
		const FString Detail = ReadManagedBoundaryError(ErrorEntryPoint, WorldHostId);
		OutError = Detail.IsEmpty()
			           ? TEXT("The managed script has no reload transaction state.")
			           : FString::Printf(
				           TEXT("The managed reload transaction state could not be read.%s%s"),
				           LINE_TERMINATOR,
				           *Detail);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::SetManagedScriptProfilerEnabled(
	uint64 WorldHostId,
	uint64 InstanceId,
	bool bEnabled,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.SetScriptProfilerEnabled) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.SetScriptProfilerEnabled == nullptr)
		{
			OutError = TEXT("The managed gameplay profiler control entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.SetScriptProfilerEnabled;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId, bEnabled ? 1 : 0);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed gameplay profiler control"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::GetManagedScriptProfilerTrace(
	uint64 WorldHostId,
	uint64 InstanceId,
	FString& OutJson,
	FString& OutError) const
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.GetScriptProfilerTrace) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.GetScriptProfilerTrace == nullptr)
		{
			OutJson.Reset();
			OutError = TEXT("The managed gameplay profiler trace entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.GetScriptProfilerTrace;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	OutJson = ReadManagedDebugState(EntryPoint, WorldHostId, InstanceId);
	if (OutJson.IsEmpty())
	{
		const FString Detail = ReadManagedBoundaryError(ErrorEntryPoint, WorldHostId);
		OutError = Detail.IsEmpty()
			           ? TEXT("The managed script has no gameplay profiler trace.")
			           : FString::Printf(
				           TEXT("The managed gameplay profiler trace could not be read.%s%s"),
				           LINE_TERMINATOR,
				           *Detail);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::ControlManagedScriptDebug(
	uint64 WorldHostId,
	uint64 InstanceId,
	int32 Control,
	const FString& PauseId,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.ControlScriptDebug) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.ControlScriptDebug == nullptr)
		{
			OutError = TEXT("The live World debug control entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.ControlScriptDebug;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const FTCHARToUTF8 PauseIdUtf8(*PauseId);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		Control,
		reinterpret_cast<const uint8*>(PauseIdUtf8.Get()),
		PauseIdUtf8.Length());
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Live World debug control"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::DisableManagedScriptDebug(
	uint64 WorldHostId,
	uint64 InstanceId,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.DisableScriptDebug) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.DisableScriptDebug == nullptr)
		{
			OutError = TEXT("The live World debug detach entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.DisableScriptDebug;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Live World debug detach"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::IsManagedScriptDebugActive(
	uint64 WorldHostId,
	uint64 InstanceId,
	bool& bOutActive,
	FString& OutError) const
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	bOutActive = false;
	decltype(ManagedEntryApi.IsScriptDebugActive) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.IsScriptDebugActive == nullptr)
		{
			OutError = TEXT("The live World debug activity entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.IsScriptDebugActive;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId);
	if (Result < 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Live World debug activity query"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	bOutActive = Result != 0;
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::DispatchManagedEvent(
	uint64 WorldHostId,
	uint64 InstanceId,
	int32 EventKind,
	uint64 Source,
	uint64 Argument,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.DispatchEvent) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.DispatchEvent == nullptr)
		{
			OutError = TEXT("The Finare managed event entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.DispatchEvent;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		EventKind,
		Source,
		Argument);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script event dispatch"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::InvokeManagedScriptFunctionV2(
	uint64 WorldHostId,
	uint64 InstanceId,
	const FString& AssemblyPath,
	const FString& TypeName,
	const FString& FunctionName,
	FFinareNativeCallFrameV3& Frame,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.InvokeScriptFunctionV2) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.InvokeScriptFunctionV2 == nullptr)
		{
			OutError = TEXT("The Finare managed function ABI v2 entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.InvokeScriptFunctionV2;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}

	FString TrimmedFunctionName = FunctionName;
	TrimmedFunctionName.TrimStartAndEndInline();
	FString TrimmedAssemblyPath = AssemblyPath;
	TrimmedAssemblyPath.TrimStartAndEndInline();
	FString TrimmedTypeName = TypeName;
	TrimmedTypeName.TrimStartAndEndInline();
	const bool bStaticCall = InstanceId == 0;
	if (TrimmedFunctionName.IsEmpty() ||
		(bStaticCall && (TrimmedAssemblyPath.IsEmpty() || TrimmedTypeName.IsEmpty())))
	{
		OutError = TEXT(
			"A managed function ABI v2 call requires a name and static calls require an assembly and type.");
		return false;
	}
	if (bStaticCall && !IFileManager::Get().FileExists(*TrimmedAssemblyPath))
	{
		OutError = FString::Printf(
			TEXT("The managed static library does not exist: '%s'."),
			*TrimmedAssemblyPath);
		return false;
	}

	const FTCHARToUTF8 AssemblyPathUtf8(*TrimmedAssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TrimmedTypeName);
	const FTCHARToUTF8 FunctionNameUtf8(*TrimmedFunctionName);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		bStaticCall
			? reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get())
			: nullptr,
		bStaticCall ? AssemblyPathUtf8.Length() : 0,
		bStaticCall
			? reinterpret_cast<const uint8*>(TypeNameUtf8.Get())
			: nullptr,
		bStaticCall ? TypeNameUtf8.Length() : 0,
		reinterpret_cast<const uint8*>(FunctionNameUtf8.Get()),
		FunctionNameUtf8.Length(),
		&Frame);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			bStaticCall
				? TEXT("Managed static library function dispatch")
				: TEXT("Managed script function ABI v2 dispatch"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::ReloadManagedScript(
	uint64 WorldHostId,
	uint64 InstanceId,
	const FString& AssemblyPath,
	const FString& TypeName,
	int32& OutGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	OutGeneration = 0;
	decltype(ManagedEntryApi.ReloadScript) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.ReloadScript == nullptr)
		{
			OutError = TEXT("The Finare managed reload entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.ReloadScript;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || !IFileManager::Get().FileExists(*AssemblyPath))
	{
		OutError = FString::Printf(
			TEXT("The managed script assembly does not exist: '%s'."),
			*AssemblyPath);
		return false;
	}
	if (TypeName.IsEmpty())
	{
		OutError = TEXT("The managed script type name is empty.");
		return false;
	}

	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length());
	if (Result <= 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script reload"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutGeneration = Result;
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::PrepareManagedScriptReload(
	uint64 WorldHostId,
	uint64 InstanceId,
	const FString& AssemblyPath,
	const FString& TypeName,
	int32& OutCandidateGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	OutCandidateGeneration = 0;
	decltype(ManagedEntryApi.PrepareScriptReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.PrepareScriptReload == nullptr)
		{
			OutError = TEXT("The Finare managed prepare-reload entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.PrepareScriptReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || !IFileManager::Get().FileExists(*AssemblyPath))
	{
		OutError = FString::Printf(
			TEXT("The managed script assembly does not exist: '%s'."),
			*AssemblyPath);
		return false;
	}
	if (TypeName.IsEmpty())
	{
		OutError = TEXT("The managed script type name is empty.");
		return false;
	}

	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		InstanceId,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length());
	if (Result <= 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script reload prepare"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutCandidateGeneration = Result;
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::CommitManagedScriptReload(
	uint64 WorldHostId,
	uint64 InstanceId,
	int32 CandidateGeneration,
	int32& OutActiveGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	OutActiveGeneration = 0;
	decltype(ManagedEntryApi.CommitScriptReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.CommitScriptReload == nullptr)
		{
			OutError = TEXT("The Finare managed commit-reload entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.CommitScriptReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (CandidateGeneration <= 0)
	{
		OutError = TEXT("The managed reload candidate generation is invalid.");
		return false;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId, CandidateGeneration);
	if (Result <= 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script reload commit"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutActiveGeneration = Result;
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::AbortManagedScriptReload(
	uint64 WorldHostId,
	uint64 InstanceId,
	int32 CandidateGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.AbortScriptReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.AbortScriptReload == nullptr)
		{
			OutError = TEXT("The Finare managed abort-reload entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.AbortScriptReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId, CandidateGeneration);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script reload abort"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::FinalizeManagedScriptReload(
	uint64 WorldHostId,
	uint64 InstanceId,
	int32 CandidateGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.AbortScriptReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.FinalizeScriptReload == nullptr)
		{
			OutError = TEXT("The Finare managed finalize-reload entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.FinalizeScriptReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId, CandidateGeneration);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script reload finalize"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::PrepareManagedStaticLibraryReload(
	uint64 WorldHostId,
	const FString& AssemblyPath,
	const FString& TypeName,
	int32& OutCandidateGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	OutCandidateGeneration = 0;
	decltype(ManagedEntryApi.PrepareStaticLibraryReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.PrepareStaticLibraryReload == nullptr ||
			ManagedEntryApi.CommitStaticLibraryReload == nullptr ||
			ManagedEntryApi.AbortStaticLibraryReload == nullptr ||
			ManagedEntryApi.FinalizeStaticLibraryReload == nullptr)
		{
			OutError = TEXT(
				"The managed static-library reload prepare entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.PrepareStaticLibraryReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty())
	{
		OutError = TEXT("The managed static-library assembly path is empty.");
		return false;
	}
	if (TypeName.IsEmpty())
	{
		OutError = TEXT("The managed static-library type name is empty.");
		return false;
	}

	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length());
	if (Result < 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed static-library reload prepare"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutCandidateGeneration = Result;
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::CommitManagedStaticLibraryReload(
	uint64 WorldHostId,
	const FString& AssemblyPath,
	const FString& TypeName,
	int32 CandidateGeneration,
	int32& OutActiveGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	OutActiveGeneration = 0;
	decltype(ManagedEntryApi.CommitStaticLibraryReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.CommitStaticLibraryReload == nullptr)
		{
			OutError = TEXT(
				"The managed static-library reload commit entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.CommitStaticLibraryReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || TypeName.IsEmpty() || CandidateGeneration <= 0)
	{
		OutError = TEXT("The managed static-library reload commit arguments are invalid.");
		return false;
	}
	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length(),
		CandidateGeneration);
	if (Result <= 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed static-library reload commit"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutActiveGeneration = Result;
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::AbortManagedStaticLibraryReload(
	uint64 WorldHostId,
	const FString& AssemblyPath,
	const FString& TypeName,
	int32 CandidateGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.CommitStaticLibraryReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.AbortStaticLibraryReload == nullptr)
		{
			OutError = TEXT(
				"The managed static-library reload abort entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.AbortStaticLibraryReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || TypeName.IsEmpty() || CandidateGeneration <= 0)
	{
		OutError = TEXT("The managed static-library reload abort arguments are invalid.");
		return false;
	}
	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length(),
		CandidateGeneration);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed static-library reload abort"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::FinalizeManagedStaticLibraryReload(
	uint64 WorldHostId,
	const FString& AssemblyPath,
	const FString& TypeName,
	int32 CandidateGeneration,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.CommitStaticLibraryReload) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.FinalizeStaticLibraryReload == nullptr)
		{
			OutError = TEXT(
				"The managed static-library reload finalize entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.FinalizeStaticLibraryReload;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	if (AssemblyPath.IsEmpty() || TypeName.IsEmpty() || CandidateGeneration <= 0)
	{
		OutError = TEXT("The managed static-library reload finalize arguments are invalid.");
		return false;
	}
	const FTCHARToUTF8 AssemblyPathUtf8(*AssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(*TypeName);
	const int32 Result = EntryPoint(
		WorldHostId,
		reinterpret_cast<const uint8*>(AssemblyPathUtf8.Get()),
		AssemblyPathUtf8.Length(),
		reinterpret_cast<const uint8*>(TypeNameUtf8.Get()),
		TypeNameUtf8.Length(),
		CandidateGeneration);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed static-library reload finalize"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

bool FFinareCoreClrHost::DestroyManagedScript(
	uint64 WorldHostId,
	uint64 InstanceId,
	FString& OutError)
{
	using namespace UE::Finare::CoreClr::Private;
	check(IsInGameThread());
	decltype(ManagedEntryApi.DestroyScript) EntryPoint = nullptr;
	FGetLastErrorEntryPoint ErrorEntryPoint = nullptr;
	{
		FScopeLock Lock(&StateLock);
		if (State != EFinareCoreClrHostState::Ready ||
			ManagedEntryApi.DestroyScript == nullptr)
		{
			OutError = TEXT("The Finare managed destroy-script entry point is unavailable.");
			return false;
		}
		EntryPoint = ManagedEntryApi.DestroyScript;
		ErrorEntryPoint = ManagedEntryApi.GetLastError;
	}
	const int32 Result = EntryPoint(WorldHostId, InstanceId);
	if (Result != 0)
	{
		OutError = DescribeManagedFailure(
			TEXT("Managed script destruction"),
			Result,
			ErrorEntryPoint,
			WorldHostId);
		return false;
	}
	OutError.Reset();
	return true;
}

int32 FFinareCoreClrHost::GetManagedScriptCount(uint64 WorldHostId) const
{
	using namespace UE::Finare::CoreClr::Private;
	FScopeLock Lock(&StateLock);
	if (State != EFinareCoreClrHostState::Ready ||
		ManagedEntryApi.GetScriptCount == nullptr)
	{
		return 0;
	}
	const int32 Result = ManagedEntryApi.GetScriptCount(WorldHostId);
	return FMath::Max(Result, 0);
}

bool FFinareCoreClrHost::GetManagedInvocationMetrics(
	uint64 WorldHostId,
	uint64& OutCallFrameInvocationCount,
	uint64& OutLegacyInvocationCount) const
{
	using namespace UE::Finare::CoreClr::Private;
	FScopeLock Lock(&StateLock);
	OutCallFrameInvocationCount = 0;
	OutLegacyInvocationCount = 0;
	if (State != EFinareCoreClrHostState::Ready ||
		ManagedEntryApi.GetInvocationMetrics == nullptr)
	{
		return false;
	}
	const int32 Result = ManagedEntryApi.GetInvocationMetrics(
		WorldHostId,
		&OutCallFrameInvocationCount,
		&OutLegacyInvocationCount);
	return Result == 0;
}

int32 FFinareCoreClrHost::GetManagedWorldCount() const
{
	using namespace UE::Finare::CoreClr::Private;
	FScopeLock Lock(&StateLock);
	return State == EFinareCoreClrHostState::Ready &&
	       ManagedEntryApi.GetWorldCount != nullptr
		       ? ManagedEntryApi.GetWorldCount()
		       : 0;
}

int32 FFinareCoreClrHost::CollectRetiredManagedLoadContexts() const
{
	using namespace UE::Finare::CoreClr::Private;
	FScopeLock Lock(&StateLock);
	return State == EFinareCoreClrHostState::Ready &&
	       ManagedEntryApi.CollectRetiredLoadContexts != nullptr
		       ? ManagedEntryApi.CollectRetiredLoadContexts()
		       : 0;
}

FString FFinareCoreClrHost::GetHostFxrPath() const
{
	FScopeLock Lock(&StateLock);
	return LoadedHostFxrPath;
}

FString FFinareCoreClrHost::GetLastError() const
{
	FScopeLock Lock(&StateLock);
	return LastError;
}

bool FFinareCoreClrHost::InitializeLocked()
{
	using namespace UE::Finare::CoreClr::Private;

	const FString RuntimeConfigPath = GetRuntimeConfigPath();
	if (RuntimeConfigPath.IsEmpty() ||
		!IFileManager::Get().FileExists(*RuntimeConfigPath))
	{
		return FailLocked(TEXT("Finare CoreCLR runtimeconfig is missing."));
	}

	const FString DotNetRoot = FindDotNetRoot();
	if (DotNetRoot.IsEmpty())
	{
		return FailLocked(TEXT("A compatible .NET root could not be found."));
	}

	LoadedHostFxrPath = FindHostFxr(DotNetRoot);
	if (LoadedHostFxrPath.IsEmpty())
	{
		return FailLocked(TEXT("hostfxr was not found under the selected .NET root."));
	}

	HostFxrLibrary = FPlatformProcess::GetDllHandle(*LoadedHostFxrPath);
	if (HostFxrLibrary == nullptr)
	{
		return FailLocked(FString::Printf(
			TEXT("Failed to load hostfxr from '%s'."),
			*LoadedHostFxrPath));
	}

	const FHostFxrInitialize InitializeForRuntimeConfig =
		reinterpret_cast<FHostFxrInitialize>(FPlatformProcess::GetDllExport(
			HostFxrLibrary,
			TEXT("hostfxr_initialize_for_runtime_config")));
	const FHostFxrGetRuntimeDelegate GetRuntimeDelegate =
		reinterpret_cast<FHostFxrGetRuntimeDelegate>(FPlatformProcess::GetDllExport(
			HostFxrLibrary,
			TEXT("hostfxr_get_runtime_delegate")));
	const FHostFxrClose Close = reinterpret_cast<FHostFxrClose>(
		FPlatformProcess::GetDllExport(HostFxrLibrary, TEXT("hostfxr_close")));
	if (InitializeForRuntimeConfig == nullptr ||
		GetRuntimeDelegate == nullptr ||
		Close == nullptr)
	{
		return FailLocked(TEXT("hostfxr does not expose the required hosting API."));
	}

	void* HostContext = nullptr;
#if PLATFORM_WINDOWS
	const int32 InitializeResult = InitializeForRuntimeConfig(
		*RuntimeConfigPath,
		nullptr,
		&HostContext);
#else
	const FTCHARToUTF8 RuntimeConfigUtf8(*RuntimeConfigPath);
	const int32 InitializeResult = InitializeForRuntimeConfig(
		RuntimeConfigUtf8.Get(),
		nullptr,
		&HostContext);
#endif
	if (InitializeResult < 0 || HostContext == nullptr)
	{
		return FailLocked(FString::Printf(
			TEXT("hostfxr runtime initialization failed with 0x%08X."),
			static_cast<uint32>(InitializeResult)));
	}

	void* LoadDelegate = nullptr;
	const int32 DelegateResult = GetRuntimeDelegate(
		HostContext,
		LoadAssemblyAndGetFunctionPointerDelegateType,
		&LoadDelegate);
	Close(HostContext);
	if (DelegateResult < 0 || LoadDelegate == nullptr)
	{
		return FailLocked(FString::Printf(
			TEXT("hostfxr delegate acquisition failed with 0x%08X."),
			static_cast<uint32>(DelegateResult)));
	}

	LoadAssemblyAndGetFunctionPointer = LoadDelegate;
	const FString ManagedAssemblyPath = GetManagedAssemblyPath();
	if (ManagedAssemblyPath.IsEmpty() ||
		!IFileManager::Get().FileExists(*ManagedAssemblyPath))
	{
		return FailLocked(TEXT(
			"Finare.Unreal.dll is not staged under the plugin Binaries/Managed directory."));
	}

	const FLoadAssemblyAndGetFunctionPointer LoadManagedEntry =
		reinterpret_cast<FLoadAssemblyAndGetFunctionPointer>(LoadDelegate);
	const FFinareHostChar* UnmanagedCallersOnly =
		reinterpret_cast<const FFinareHostChar*>(MAX_uint64);
#if PLATFORM_WINDOWS
	const FFinareHostChar* AssemblyPath = *ManagedAssemblyPath;
	const FFinareHostChar* TypeName =
		TEXT("Finare.Unreal.UnrealWorldManagedEntryPoint, Finare.Unreal");
	auto LoadEntryPoint = [&](const FFinareHostChar* MethodName, void** OutEntryPoint)
	{
		return LoadManagedEntry(
			AssemblyPath,
			TypeName,
			MethodName,
			UnmanagedCallersOnly,
			nullptr,
			OutEntryPoint);
	};
#else
	const FTCHARToUTF8 AssemblyPathUtf8(*ManagedAssemblyPath);
	const FTCHARToUTF8 TypeNameUtf8(
		TEXT("Finare.Unreal.UnrealWorldManagedEntryPoint, Finare.Unreal"));
	auto LoadEntryPoint = [&](const FFinareHostChar* MethodName, void** OutEntryPoint)
	{
		return LoadManagedEntry(
			AssemblyPathUtf8.Get(),
			TypeNameUtf8.Get(),
			MethodName,
			UnmanagedCallersOnly,
			nullptr,
			OutEntryPoint);
	};
#endif

	void* RawGetManagedEntryApiV2 = nullptr;
#if PLATFORM_WINDOWS
	const int32 BootstrapResult = LoadEntryPoint(
		TEXT("GetManagedEntryApiV2"),
		&RawGetManagedEntryApiV2);
#else
	const int32 BootstrapResult = LoadEntryPoint(
		"GetManagedEntryApiV2",
		&RawGetManagedEntryApiV2);
#endif
	if (BootstrapResult != 0 || RawGetManagedEntryApiV2 == nullptr)
	{
		return FailLocked(FString::Printf(
			TEXT("Managed entry-point GetManagedEntryApiV2 failed with 0x%08X."),
			static_cast<uint32>(BootstrapResult)));
	}

	FFinareManagedEntryApiV2 LoadedApi{};
	const int32 PopulateResult = reinterpret_cast<FGetManagedEntryApiV2EntryPoint>(
		RawGetManagedEntryApiV2)(&LoadedApi);
	if (PopulateResult != 0 ||
		LoadedApi.AbiVersion != UE::Finare::HostAbiV2::AbiVersion ||
		LoadedApi.StructSize != sizeof(FFinareManagedEntryApiV2) ||
		LoadedApi.ValueSize != sizeof(FFinareValueV2) ||
		LoadedApi.CallFrameSize != sizeof(FFinareCallFrameV2) ||
		!IsManagedEntryApiComplete(LoadedApi))
	{
		return FailLocked(FString::Printf(
			TEXT("Managed entry API v2 validation failed (status=%d, abi=%u, size=%u, value=%u, frame=%u)."),
			PopulateResult,
			LoadedApi.AbiVersion,
			LoadedApi.StructSize,
			LoadedApi.ValueSize,
			LoadedApi.CallFrameSize));
	}
	ManagedEntryApi = LoadedApi;

	LastError.Reset();
	State = EFinareCoreClrHostState::Ready;
	UE_LOG(
		LogTemp,
		Display,
		TEXT("Finare loaded CoreCLR through %s"),
		*LoadedHostFxrPath);
	return true;
}

bool FFinareCoreClrHost::FailLocked(FString Message)
{
	if (HostFxrLibrary != nullptr)
	{
		FPlatformProcess::FreeDllHandle(HostFxrLibrary);
		HostFxrLibrary = nullptr;
	}
	LoadAssemblyAndGetFunctionPointer = nullptr;
	ManagedEntryApi = {};
	LastError = MoveTemp(Message);
	State = EFinareCoreClrHostState::Failed;
	UE_LOG(LogTemp, Error, TEXT("%s"), *LastError);
	return false;
}

#undef FINARE_HOSTFXR_CALLTYPE
#undef FINARE_CORECLR_DELEGATE_CALLTYPE
