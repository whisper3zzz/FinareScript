#include "Misc/AutomationTest.h"

#include "Engine/World.h"
#include "FinareAsset.h"
#include "FinareCoreClrHost.h"
#include "FinareHostApiV2.h"
#include "FinareProjectSetup.h"
#include "FinareWorldSubsystem.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/UObjectGlobals.h"

#if WITH_AUTOMATION_TESTS

namespace UE::Finare::Tests::ProjectSetup::Private
{
	bool WriteStubFile(const FString& Path, const FString& Content = TEXT("stub\n"))
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		return FFileHelper::SaveStringToFile(
			Content,
			*Path,
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareProjectSetupCommandsTest,
	"Finare.Unreal.ProjectSetup.CommandResolutionAndFirstPlay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareProjectSetupCommandsTest::RunTest(const FString& Parameters)
{
	using UE::Finare::Tests::ProjectSetup::Private::WriteStubFile;

	const FString TempRoot = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(
			FPaths::ProjectSavedDir(),
			TEXT("FinareTests"),
			FString::Printf(TEXT("ProjectSetup_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits))));
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempRoot, false, true);
	};

	const FString ProjectFile = FPaths::Combine(TempRoot, TEXT("SampleGame.uproject"));
	const FString PluginRoot = FPaths::Combine(TempRoot, TEXT("Plugins/Finare"));
	const FString EngineRoot = FPaths::Combine(TempRoot, TEXT("EngineRoot"));
	const FString SourcePath = FPaths::Combine(TempRoot, TEXT("Managed/Sample.cs"));

	TestTrue(TEXT("Write stub .uproject"), WriteStubFile(ProjectFile, TEXT("{}\n")));
	TestTrue(
		TEXT("Write stub Finare.Cli.exe"),
		WriteStubFile(FPaths::Combine(PluginRoot, TEXT("Tools/Finare.Cli/Finare.Cli.exe"))));
	TestTrue(
		TEXT("Write stub setup-unreal-project.ps1"),
		WriteStubFile(FPaths::Combine(PluginRoot, TEXT("Tools/setup-unreal-project.ps1"))));
	TestTrue(
		TEXT("Write stub run-finare-onboarding-after-process.ps1"),
		WriteStubFile(FPaths::Combine(PluginRoot, TEXT("Tools/run-finare-onboarding-after-process.ps1"))));
	TestTrue(
		TEXT("Write stub start-finare-authoring.ps1"),
		WriteStubFile(FPaths::Combine(PluginRoot, TEXT("Tools/start-finare-authoring.ps1"))));
	TestTrue(TEXT("Write stub Sample.cs"), WriteStubFile(SourcePath, TEXT("// sample\n")));

	FFinareProjectSetupPaths Paths;
	FString Error;
	TestTrue(
		TEXT("ResolvePaths succeeds for complete project-local layout"),
		FFinareProjectSetup::ResolvePaths(ProjectFile, PluginRoot, EngineRoot, Paths, Error));
	if (!Error.IsEmpty())
	{
		AddError(Error);
		return false;
	}

	FFinareProjectSetupPaths DailyPaths;
	TestTrue(
		TEXT("ResolveDailyBuildPaths succeeds"),
		FFinareProjectSetup::ResolveDailyBuildPaths(ProjectFile, PluginRoot, EngineRoot, DailyPaths, Error));
	TestEqual(TEXT("DailyBuildReport matches"), DailyPaths.DailyBuildReport, Paths.DailyBuildReport);

	const EFinareProjectSetupOperation Operations[] = {
		EFinareProjectSetupOperation::PreviewAdoption,
		EFinareProjectSetupOperation::RepairAdoption,
		EFinareProjectSetupOperation::Doctor,
		EFinareProjectSetupOperation::ExportDiagnostics,
		EFinareProjectSetupOperation::DailyBuildAttached,
		EFinareProjectSetupOperation::BuildAfterEditorExit,
	};
	for (EFinareProjectSetupOperation Op : Operations)
	{
		FFinareProjectSetupCommand Command;
		const bool bBuilt = FFinareProjectSetup::BuildCommand(Op, Paths, 12345u, Command, Error);
		TestTrue(
			FString::Printf(TEXT("BuildCommand succeeds for op %d"), static_cast<int32>(Op)),
			bBuilt);
		TestFalse(TEXT("Command executable is non-empty"), Command.Executable.IsEmpty());
		TestFalse(TEXT("Command arguments are non-empty"), Command.Arguments.IsEmpty());
		TestFalse(TEXT("Command report path is non-empty"), Command.ReportPath.IsEmpty());
		if (Op == EFinareProjectSetupOperation::BuildAfterEditorExit)
		{
			TestTrue(TEXT("BuildAfterEditorExit is detached"), Command.bDetached);
			TestTrue(
				TEXT("BuildAfterEditorExit passes Editor PID"),
				Command.Arguments.Contains(TEXT("-WaitForProcessId 12345")));
		}
		else
		{
			TestFalse(TEXT("Attached operation is not detached"), Command.bDetached);
		}
	}

	FFinareProjectSetupCommand AuthoringCommand;
	TestTrue(
		TEXT("BuildAuthoringCommand succeeds"),
		FFinareProjectSetup::BuildAuthoringCommand(Paths, SourcePath, AuthoringCommand, Error));
	TestTrue(TEXT("Authoring command is detached"), AuthoringCommand.bDetached);
	TestTrue(
		TEXT("Authoring command references Sample.cs"),
		AuthoringCommand.Arguments.Contains(TEXT("Sample.cs")));

	FString RequestPath;
	TestTrue(
		TEXT("WriteFirstPlayRequest succeeds"),
		FFinareProjectSetup::WriteFirstPlayRequest(
			TempRoot,
			TEXT("req-001"),
			TEXT("Actor"),
			TEXT("/Game/UnifiedScript/Sample/BP_Sample.BP_Sample_C"),
			TEXT("/Game/UnifiedScript/Sample/SA_Sample"),
			SourcePath,
			TEXT("SampleGame.Finare.Sample"),
			RequestPath,
			Error));

	FFinareFirstPlayRequest ReadBack;
	TestTrue(
		TEXT("ReadFirstPlayRequest succeeds"),
		FFinareProjectSetup::ReadFirstPlayRequest(RequestPath, ReadBack, Error));
	TestEqual(TEXT("RequestId round-trips"), ReadBack.RequestId, FString(TEXT("req-001")));
	TestTrue(TEXT("Status starts as buildRequired"), ReadBack.IsBuildRequired());
	TestEqual(TEXT("ClassKind round-trips"), ReadBack.ClassKind, FString(TEXT("Actor")));
	TestEqual(
		TEXT("BlueprintAssetPath round-trips"),
		ReadBack.BlueprintAssetPath,
		FString(TEXT("/Game/UnifiedScript/Sample/BP_Sample.BP_Sample_C")));
	TestEqual(
		TEXT("ManagedTypeName round-trips"),
		ReadBack.ManagedTypeName,
		FString(TEXT("SampleGame.Finare.Sample")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareProjectSetupManagedRuntimeTest,
	"Finare.Unreal.ProjectSetup.ManagedRuntimeStartup",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareProjectSetupManagedRuntimeTest::RunTest(const FString& Parameters)
{
	FFinareCoreClrHost& Host = FFinareCoreClrHost::Get();
	const bool bInitialized = Host.Initialize();
	TestTrue(TEXT("CoreCLR host initializes"), bInitialized);
	if (!bInitialized)
	{
		AddError(FString::Printf(TEXT("CoreCLR init error: %s"), *Host.GetLastError()));
		return false;
	}
	TestFalse(TEXT("hostfxr path is non-empty"), Host.GetHostFxrPath().IsEmpty());

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	TestNotNull(TEXT("Transient Game World created"), World);
	if (World == nullptr)
	{
		return false;
	}
	ON_SCOPE_EXIT
	{
		World->DestroyWorld(false);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
	};

	if (!World->bIsWorldInitialized)
	{
		World->InitWorld();
	}

	UFinareWorldSubsystem* Subsystem = World->GetSubsystem<UFinareWorldSubsystem>();
	TestNotNull(TEXT("UFinareWorldSubsystem exists on transient Game World"), Subsystem);
	if (Subsystem == nullptr)
	{
		return false;
	}
	TestTrue(TEXT("Managed world host is ready"), Subsystem->IsManagedWorldReady());
	const FFinareHostApiV2* HostApi = Subsystem->GetHostApi();
	TestNotNull(TEXT("HostApiV2 table is non-null"), HostApi);
	if (HostApi != nullptr)
	{
		TestEqual(
			TEXT("HostApiV2 version matches"),
			HostApi->AbiVersion,
			UE::Finare::HostAbiV2::AbiVersion);
	}

	const FString FirstScriptAssetPath = TEXT("/Game/UnifiedScript/FirstScript/SA_FirstScript.SA_FirstScript");
	if (UFinareAsset* FirstScriptAsset = LoadObject<UFinareAsset>(nullptr, *FirstScriptAssetPath))
	{
		FString ProgramPath;
		FString TypeName;
		FString Error;
		const bool bResolved = FirstScriptAsset->ResolveRuntimeConfiguration(
			true,
			ProgramPath,
			TypeName,
			Error);
		TestTrue(TEXT("SA_FirstScript resolves compiled chunk"), bResolved);
		if (!bResolved)
		{
			AddError(Error);
			return false;
		}
		TestTrue(
			TEXT("Resolved program is a .uschunk"),
			ProgramPath.EndsWith(TEXT(".uschunk"), ESearchCase::IgnoreCase));
		TestTrue(
			TEXT("Resolved .uschunk file exists on disk"),
			IFileManager::Get().FileExists(*ProgramPath));
	}

	return true;
}

#endif
