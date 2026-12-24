#include "Misc/AutomationTest.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "FinareActor.h"
#include "FinareAsset.h"
#include "FinareComponent.h"
#include "FinareCoreClrHost.h"
#include "FinareWorldSubsystem.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#if WITH_AUTOMATION_TESTS

namespace UE::Finare::Tests::HotReload::Private
{
	FString ResolveBundledDotNet()
	{
		const FString Bundled = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::EngineDir(), TEXT("Binaries/ThirdParty/DotNet/10.0/win-x64/dotnet.exe")));
		return IFileManager::Get().FileExists(*Bundled) ? Bundled : TEXT("dotnet");
	}

	bool BuildTempReloadAssembly(
		const FString& TempDir,
		const FString& ProjectFolder,
		const FString& AssemblyName,
		const FString& SourceCode,
		FString& OutDllPath,
		FString& OutError)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("Finare"));
		if (!Plugin.IsValid())
		{
			OutError = TEXT("Could not locate Finare plugin.");
			return false;
		}
		const FString ManagedDir = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(Plugin->GetBaseDir(), TEXT("Binaries/Managed")));
		const FString FinareUnrealDll = FPaths::Combine(ManagedDir, TEXT("Finare.Unreal.dll"));
		const FString FinareCoreDll = FPaths::Combine(ManagedDir, TEXT("Finare.Core.dll"));
		const FString FinareRuntimeDll = FPaths::Combine(ManagedDir, TEXT("Finare.Runtime.dll"));

		const FString ProjDir = FPaths::Combine(TempDir, ProjectFolder);
		IFileManager::Get().MakeDirectory(*ProjDir, true);

		const FString CsProj = FString::Printf(TEXT(
			"<Project Sdk=\"Microsoft.NET.Sdk\">\n"
			"  <PropertyGroup>\n"
			"    <TargetFramework>net10.0</TargetFramework>\n"
			"    <ImplicitUsings>enable</ImplicitUsings>\n"
			"    <Nullable>enable</Nullable>\n"
			"    <AssemblyName>%s</AssemblyName>\n"
			"  </PropertyGroup>\n"
			"  <ItemGroup>\n"
			"    <Reference Include=\"Finare.Unreal\"><HintPath>%s</HintPath><Private>false</Private></Reference>\n"
			"    <Reference Include=\"Finare.Core\"><HintPath>%s</HintPath><Private>false</Private></Reference>\n"
			"    <Reference Include=\"Finare.Runtime\"><HintPath>%s</HintPath><Private>false</Private></Reference>\n"
			"  </ItemGroup>\n"
			"</Project>\n"),
			*AssemblyName, *FinareUnrealDll, *FinareCoreDll, *FinareRuntimeDll);

		const FString CsProjPath = FPaths::Combine(ProjDir, AssemblyName + TEXT(".csproj"));
		const FString SourcePath = FPaths::Combine(ProjDir, TEXT("Script.cs"));
		if (!FFileHelper::SaveStringToFile(CsProj, *CsProjPath) ||
			!FFileHelper::SaveStringToFile(SourceCode, *SourcePath))
		{
			OutError = TEXT("Failed to write temporary C# reload project files.");
			return false;
		}

		const FString DotNet = ResolveBundledDotNet();
		const FString Args = FString::Printf(TEXT("build \"%s\" -c Debug --nologo -v quiet"), *CsProjPath);
		int32 ReturnCode = -1;
		FString StdOut;
		FString StdErr;
		const bool bLaunched = FPlatformProcess::ExecProcess(*DotNet, *Args, &ReturnCode, &StdOut, &StdErr);
		if (!bLaunched || ReturnCode != 0)
		{
			OutError = FString::Printf(TEXT("dotnet build failed (launched=%d code=%d): %s\n%s"),
				bLaunched ? 1 : 0, ReturnCode, *StdOut, *StdErr);
			return false;
		}

		OutDllPath = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(ProjDir, TEXT("bin/Debug/net10.0"), AssemblyName + TEXT(".dll")));
		if (!IFileManager::Get().FileExists(*OutDllPath))
		{
			OutError = FString::Printf(TEXT("Built assembly not found at '%s'."), *OutDllPath);
			return false;
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareEditToReloadCommitTest,
	"Finare.Integration.HotReload.EditCommitPreservesState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareEditToReloadCommitTest::RunTest(const FString& Parameters)
{
	using UE::Finare::Tests::HotReload::Private::BuildTempReloadAssembly;

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Temp/FinareEditToReloadTests"), FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	const FString SourceV1 = TEXT(
		"using Finare.Unreal;\n"
		"namespace FinareReloadTest;\n"
		"public sealed class ReloadScript : UnrealActorScript\n"
		"{\n"
		"    protected override void OnTick(float deltaSeconds)\n"
		"    {\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:SetManagedActorState\", [\"v1-tick\"]);\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:IncrementManagedTickCount\", []);\n"
		"    }\n"
		"}\n");

	const FString SourceV2 = TEXT(
		"using Finare.Unreal;\n"
		"namespace FinareReloadTest;\n"
		"public sealed class ReloadScript : UnrealActorScript\n"
		"{\n"
		"    protected override void OnTick(float deltaSeconds)\n"
		"    {\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:SetManagedActorState\", [\"v2-reloaded-tick\"]);\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:IncrementManagedTickCount\", []);\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:IncrementManagedTickCount\", []);\n"
		"    }\n"
		"}\n");

	FString DllV1;
	FString DllV2;
	FString BuildError;
	if (!BuildTempReloadAssembly(TempDir, TEXT("v1"), TEXT("FinareReloadV1"), SourceV1, DllV1, BuildError) ||
		!BuildTempReloadAssembly(TempDir, TEXT("v2"), TEXT("FinareReloadV2"), SourceV2, DllV2, BuildError))
	{
		AddError(BuildError);
		return false;
	}

	FFinareCoreClrHost& CoreClr = FFinareCoreClrHost::Get();
	const int32 WorldsBefore = CoreClr.GetManagedWorldCount();

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	TestNotNull(TEXT("Created transient Game World"), World);
	if (World == nullptr)
	{
		return false;
	}
	if (GEngine != nullptr)
	{
		FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
		WorldContext.SetCurrentWorld(World);
	}
	ON_SCOPE_EXIT
	{
		if (World != nullptr)
		{
			if (GEngine != nullptr)
			{
				GEngine->DestroyWorldContext(World);
			}
			World->DestroyWorld(false);
			CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		}
	};
	if (!World->bIsWorldInitialized)
	{
		World->InitWorld();
	}
	World->InitializeActorsForPlay(FURL());

	UFinareWorldSubsystem* Subsystem = World->GetSubsystem<UFinareWorldSubsystem>();
	TestNotNull(TEXT("UFinareWorldSubsystem ready"), Subsystem);
	if (Subsystem == nullptr || !Subsystem->IsManagedWorldReady())
	{
		AddError(TEXT("Managed world host is not ready."));
		return false;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AFinareActor* Actor = World->SpawnActor<AFinareActor>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
	TestNotNull(TEXT("Spawned AFinareActor"), Actor);
	if (Actor == nullptr || Actor->ScriptComponent == nullptr)
	{
		return false;
	}

	UFinareAsset* Asset = NewObject<UFinareAsset>(GetTransientPackage());
	Asset->SchemaVersion = 1;
	Asset->ScriptAssemblyPath = DllV1;
	Asset->ScriptTypeName = TEXT("FinareReloadTest.ReloadScript");
	Asset->RequiredTargetClass = AFinareActor::StaticClass();

	UFinareComponent* Component = Actor->ScriptComponent;
	Component->bStartAutomatically = false;
	Component->ScriptAsset = Asset;
	World->BeginPlay();

	const bool bStarted = Component->StartScript();
	TestTrue(TEXT("StartScript v1 succeeds"), bStarted);
	if (!bStarted)
	{
		AddError(Component->LastScriptError);
		return false;
	}
	TestEqual(TEXT("v1 ActiveGeneration == 1"), Component->ActiveGeneration, FString(TEXT("1")));

	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v1 state after tick"), Actor->ManagedActorState, FString(TEXT("v1-tick")));
	TestEqual(TEXT("v1 tick count after tick"), Actor->ManagedTickCount, 1);

	// Hot reload to v2
	Asset->ScriptAssemblyPath = DllV2;
	const bool bReloaded = Component->ReloadScript();
	TestTrue(TEXT("ReloadScript v2 succeeds"), bReloaded);
	if (!bReloaded)
	{
		AddError(Component->LastScriptError);
		return false;
	}
	TestTrue(TEXT("Script still running after reload"), Component->bScriptRunning);
	TestTrue(TEXT("LastScriptError empty after reload"), Component->LastScriptError.IsEmpty());
	TestEqual(TEXT("v2 ActiveGeneration == 2"), Component->ActiveGeneration, FString(TEXT("2")));
	TestEqual(TEXT("Native tick count preserved across reload"), Actor->ManagedTickCount, 1);

	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v2 state after reloaded tick"), Actor->ManagedActorState, FString(TEXT("v2-reloaded-tick")));
	TestEqual(TEXT("v2 executed double increment"), Actor->ManagedTickCount, 3);

	Component->StopScript();
	TestFalse(TEXT("Script stopped cleanly"), Component->bScriptRunning);
	TestEqual(TEXT("Zero managed scripts after StopScript"), Subsystem->GetManagedScriptCount(), 0);
	TestEqual(TEXT("Zero gameplay lifecycle claims after StopScript"), Subsystem->GetGameplayLifecycleClaimCount(), 0);
	Actor->Destroy();

	if (GEngine != nullptr)
	{
		GEngine->DestroyWorldContext(World);
	}
	World->DestroyWorld(false);
	World = nullptr;
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestEqual(TEXT("Managed world count restored after teardown"), CoreClr.GetManagedWorldCount(), WorldsBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareEditToReloadRollbackTest,
	"Finare.Integration.HotReload.FailedCandidateRollsBackToOldGeneration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareEditToReloadRollbackTest::RunTest(const FString& Parameters)
{
	using UE::Finare::Tests::HotReload::Private::BuildTempReloadAssembly;

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Temp/FinareEditToReloadTests"), FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	const FString SourceV1 = TEXT(
		"using Finare.Unreal;\n"
		"namespace FinareReloadTest;\n"
		"public sealed class ReloadScript : UnrealActorScript\n"
		"{\n"
		"    protected override void OnTick(float deltaSeconds)\n"
		"    {\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:SetManagedActorState\", [\"v1-tick\"]);\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:IncrementManagedTickCount\", []);\n"
		"    }\n"
		"}\n");

	const FString SourceBadV2 = TEXT(
		"using System;\n"
		"using Finare.Unreal;\n"
		"namespace FinareReloadTest;\n"
		"public sealed class ReloadScript : UnrealActorScript\n"
		"{\n"
		"    protected override void OnBeginPlay()\n"
		"    {\n"
		"        throw new InvalidOperationException(\"Simulated v2 startup failure\");\n"
		"    }\n"
		"}\n");

	FString DllV1;
	FString DllBadV2;
	FString BuildError;
	if (!BuildTempReloadAssembly(TempDir, TEXT("v1"), TEXT("FinareReloadOkV1"), SourceV1, DllV1, BuildError) ||
		!BuildTempReloadAssembly(TempDir, TEXT("v2bad"), TEXT("FinareReloadBadV2"), SourceBadV2, DllBadV2, BuildError))
	{
		AddError(BuildError);
		return false;
	}

	FFinareCoreClrHost& CoreClr = FFinareCoreClrHost::Get();
	const int32 WorldsBefore = CoreClr.GetManagedWorldCount();

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	TestNotNull(TEXT("Created transient Game World"), World);
	if (World == nullptr)
	{
		return false;
	}
	if (GEngine != nullptr)
	{
		FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
		WorldContext.SetCurrentWorld(World);
	}
	ON_SCOPE_EXIT
	{
		if (World != nullptr)
		{
			if (GEngine != nullptr)
			{
				GEngine->DestroyWorldContext(World);
			}
			World->DestroyWorld(false);
			CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		}
	};
	if (!World->bIsWorldInitialized)
	{
		World->InitWorld();
	}
	World->InitializeActorsForPlay(FURL());

	UFinareWorldSubsystem* Subsystem = World->GetSubsystem<UFinareWorldSubsystem>();
	TestNotNull(TEXT("UFinareWorldSubsystem ready"), Subsystem);
	if (Subsystem == nullptr || !Subsystem->IsManagedWorldReady())
	{
		AddError(TEXT("Managed world host is not ready."));
		return false;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AFinareActor* Actor = World->SpawnActor<AFinareActor>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
	TestNotNull(TEXT("Spawned AFinareActor"), Actor);
	if (Actor == nullptr || Actor->ScriptComponent == nullptr)
	{
		return false;
	}

	UFinareAsset* Asset = NewObject<UFinareAsset>(GetTransientPackage());
	Asset->SchemaVersion = 1;
	Asset->ScriptAssemblyPath = DllV1;
	Asset->ScriptTypeName = TEXT("FinareReloadTest.ReloadScript");
	Asset->RequiredTargetClass = AFinareActor::StaticClass();

	UFinareComponent* Component = Actor->ScriptComponent;
	Component->bStartAutomatically = false;
	Component->ScriptAsset = Asset;
	World->BeginPlay();

	const bool bStarted = Component->StartScript();
	TestTrue(TEXT("StartScript v1 succeeds"), bStarted);
	if (!bStarted)
	{
		AddError(Component->LastScriptError);
		return false;
	}
	TestEqual(TEXT("v1 ActiveGeneration == 1"), Component->ActiveGeneration, FString(TEXT("1")));

	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v1 state after tick"), Actor->ManagedActorState, FString(TEXT("v1-tick")));
	TestEqual(TEXT("v1 tick count after tick"), Actor->ManagedTickCount, 1);

	// Attempt reload to failing v2 candidate
	Asset->ScriptAssemblyPath = DllBadV2;
	AddExpectedError(TEXT("Simulated v2 startup failure"), EAutomationExpectedErrorFlags::Contains, 1);
	const bool bReloaded = Component->ReloadScript();
	TestFalse(TEXT("ReloadScript with failing v2 returns false"), bReloaded);
	TestFalse(TEXT("LastScriptError populated on failed reload"), Component->LastScriptError.IsEmpty());
	TestTrue(TEXT("Old v1 generation remains running"), Component->bScriptRunning);
	TestEqual(TEXT("ActiveGeneration rolled back to 1"), Component->ActiveGeneration, FString(TEXT("1")));

	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("Old v1 tick still executes cleanly"), Actor->ManagedActorState, FString(TEXT("v1-tick")));
	TestEqual(TEXT("Old v1 incremented tick count to 2"), Actor->ManagedTickCount, 2);

	Component->StopScript();
	TestFalse(TEXT("Script stopped cleanly"), Component->bScriptRunning);
	TestEqual(TEXT("Zero managed scripts after StopScript"), Subsystem->GetManagedScriptCount(), 0);
	TestEqual(TEXT("Zero gameplay lifecycle claims after StopScript"), Subsystem->GetGameplayLifecycleClaimCount(), 0);
	Actor->Destroy();

	if (GEngine != nullptr)
	{
		GEngine->DestroyWorldContext(World);
	}
	World->DestroyWorld(false);
	World = nullptr;
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	TestEqual(TEXT("Managed world count restored after teardown"), CoreClr.GetManagedWorldCount(), WorldsBefore);
	return true;
}

#endif
