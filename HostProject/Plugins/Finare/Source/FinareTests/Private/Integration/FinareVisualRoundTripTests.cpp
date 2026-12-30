#include "Misc/AutomationTest.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "FinareActor.h"
#include "FinareAsset.h"
#include "FinareAuthoringSurface.h"
#include "FinareAuthoringWorkbench.h"
#include "FinareComponent.h"
#include "FinareCoreClrHost.h"
#include "FinareEdGraph.h"
#include "FinareEditorDiagnostics.h"
#include "FinareWorldSubsystem.h"
#include "Graph/FinareGraphLayoutStore.h"
#include "Graph/FinareGraphPresentation.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HttpManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#if WITH_AUTOMATION_TESTS

namespace UE::Finare::Tests::VisualRoundTrip::Private
{
	FString ResolveBundledDotNet()
	{
		const FString Bundled = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::EngineDir(), TEXT("Binaries/ThirdParty/DotNet/10.0/win-x64/dotnet.exe")));
		return IFileManager::Get().FileExists(*Bundled) ? Bundled : TEXT("dotnet");
	}

	bool ResolveManagedAndCliPaths(
		FString& OutCliDll,
		FString& OutFinareCoreDll,
		FString& OutFinareRuntimeDll,
		FString& OutFinareUnrealDll,
		FString& OutError)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("Finare"));
		if (!Plugin.IsValid())
		{
			OutError = TEXT("Could not locate Finare plugin.");
			return false;
		}
		const FString PluginDir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir());
		const FString ManagedDir = FPaths::Combine(PluginDir, TEXT("Binaries/Managed"));
		OutFinareCoreDll = FPaths::Combine(ManagedDir, TEXT("Finare.Core.dll"));
		OutFinareRuntimeDll = FPaths::Combine(ManagedDir, TEXT("Finare.Runtime.dll"));
		OutFinareUnrealDll = FPaths::Combine(ManagedDir, TEXT("Finare.Unreal.dll"));

		const TArray<FString> Candidates = {
			FPaths::ConvertRelativePathToFull(FPaths::Combine(
				FPaths::ProjectDir(), TEXT("../src/Finare.Cli/bin/Release/net10.0/Finare.Cli.dll"))),
			FPaths::ConvertRelativePathToFull(FPaths::Combine(
				FPaths::ProjectDir(), TEXT("../src/Finare.Cli/bin/Debug/net10.0/Finare.Cli.dll"))),
			FPaths::Combine(PluginDir, TEXT("Tools/Finare.Cli/Finare.Cli.dll")),
		};
		for (const FString& Candidate : Candidates)
		{
			if (IFileManager::Get().FileExists(*Candidate))
			{
				OutCliDll = Candidate;
				return true;
			}
		}
		OutError = TEXT("Could not locate Finare.Cli.dll in src/Finare.Cli/bin or Plugin Tools.");
		return false;
	}

	bool SendHttpRequestSync(
		const FString& Method,
		const FString& Url,
		const FString& Body,
		const TArray<TPair<FString, FString>>& Headers,
		int32& OutStatusCode,
		FString& OutResponseBody,
		FString& OutError,
		double TimeoutSeconds = 20.0)
	{
		OutStatusCode = 0;
		OutResponseBody.Reset();
		OutError.Reset();

		TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
		Request->SetURL(Url);
		Request->SetVerb(Method);
		Request->SetTimeout(static_cast<float>(TimeoutSeconds));
		for (const TPair<FString, FString>& Header : Headers)
		{
			Request->SetHeader(Header.Key, Header.Value);
		}
		if (!Body.IsEmpty())
		{
			Request->SetHeader(TEXT("Content-Type"), TEXT("application/json; charset=utf-8"));
			Request->SetContentAsString(Body);
		}

		bool bCompleted = false;
		bool bSucceeded = false;
		Request->OnProcessRequestComplete().BindLambda(
			[&bCompleted, &bSucceeded, &OutStatusCode, &OutResponseBody](
				FHttpRequestPtr,
				FHttpResponsePtr Response,
				bool bConnectedSuccessfully)
			{
				bCompleted = true;
				bSucceeded = bConnectedSuccessfully && Response.IsValid();
				if (Response.IsValid())
				{
					OutStatusCode = Response->GetResponseCode();
					OutResponseBody = Response->GetContentAsString();
				}
			});

		if (!Request->ProcessRequest())
		{
			OutError = FString::Printf(TEXT("Failed to dispatch HTTP %s request to %s."), *Method, *Url);
			return false;
		}

		const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
		while (!bCompleted && FPlatformTime::Seconds() < Deadline)
		{
			FHttpModule::Get().GetHttpManager().Tick(0.01f);
			FPlatformProcess::Sleep(0.01f);
		}

		if (!bCompleted)
		{
			Request->CancelRequest();
			OutError = FString::Printf(TEXT("HTTP %s request timed out: %s"), *Method, *Url);
			return false;
		}
		if (!bSucceeded)
		{
			OutError = FString::Printf(TEXT("HTTP %s request failed to connect: %s"), *Method, *Url);
			return false;
		}
		return true;
	}

	struct FDebugServePaths
	{
		FString SourcePath;
		FString IdentityPath;
		FString SurfacePath;
		FString AssetPath;
		FString ManagedDllPath;
		FString ChunkPath;
		FString LayoutPath;
		FString HistoryPath;
	};

	class FScopedDebugServeProcess
	{
	public:
		FScopedDebugServeProcess() = default;
		~FScopedDebugServeProcess() { Stop(); }

		FScopedDebugServeProcess(const FScopedDebugServeProcess&) = delete;
		FScopedDebugServeProcess& operator=(const FScopedDebugServeProcess&) = delete;

		bool Start(const FDebugServePaths& Paths, FString& OutError)
		{
			FString CliDll;
			FString CoreDll;
			FString RuntimeDll;
			FString UnrealDll;
			if (!ResolveManagedAndCliPaths(CliDll, CoreDll, RuntimeDll, UnrealDll, OutError))
			{
				return false;
			}
			const FString DotNet = ResolveBundledDotNet();

			for (int32 Attempt = 0; Attempt < 5; ++Attempt)
			{
				Stop();
				const uint32 CandidateOffset = FGuid::NewGuid().A % 8000u;
				const int32 CandidatePort = 46100 + static_cast<int32>(CandidateOffset);
				const FString Args = FString::Printf(
					TEXT("\"%s\" debug-serve \"%s\" --port %d --identity \"%s\" --surface-out \"%s\" ")
					TEXT("--asset-out \"%s\" --managed-out \"%s\" --chunk-out \"%s\" ")
					TEXT("--layout-out \"%s\" --history \"%s\" --publish-initial ")
					TEXT("--reference \"%s\" --reference \"%s\" --reference \"%s\""),
					*CliDll,
					*Paths.SourcePath,
					CandidatePort,
					*Paths.IdentityPath,
					*Paths.SurfacePath,
					*Paths.AssetPath,
					*Paths.ManagedDllPath,
					*Paths.ChunkPath,
					*Paths.LayoutPath,
					*Paths.HistoryPath,
					*CoreDll,
					*RuntimeDll,
					*UnrealDll);

				uint32 ProcessId = 0;
				ProcHandle = FPlatformProcess::CreateProc(
					*DotNet,
					*Args,
					/*bLaunchDetached*/ false,
					/*bLaunchHidden*/ true,
					/*bLaunchReallyHidden*/ true,
					&ProcessId,
					0,
					*FPaths::GetPath(Paths.SourcePath),
					nullptr);
				if (!ProcHandle.IsValid())
				{
					OutError = FString::Printf(TEXT("Failed to launch debug-serve process: %s %s"), *DotNet, *Args);
					return false;
				}

				BaseUrl = FString::Printf(TEXT("http://127.0.0.1:%d"), CandidatePort);
				const FString WorkspaceUrl = FFinareAuthoringWorkbench::BuildWorkspaceUrl(BaseUrl);
				const double Deadline = FPlatformTime::Seconds() + 15.0;
				while (FPlatformTime::Seconds() < Deadline)
				{
					if (!FPlatformProcess::IsProcRunning(ProcHandle))
					{
						break;
					}
					int32 Status = 0;
					FString Body;
					FString HttpErr;
					if (SendHttpRequestSync(TEXT("GET"), WorkspaceUrl, TEXT(""), {}, Status, Body, HttpErr, 5.0) &&
						Status == 200)
					{
						Port = CandidatePort;
						return true;
					}
					FPlatformProcess::Sleep(0.1f);
				}

				int32 ExitCode = -1;
				if (FPlatformProcess::IsProcRunning(ProcHandle))
				{
					Stop();
					OutError = FString::Printf(TEXT("debug-serve did not respond 200 at %s within 15s."), *WorkspaceUrl);
					return false;
				}
				FPlatformProcess::GetProcReturnCode(ProcHandle, &ExitCode);
				Stop();
				OutError = FString::Printf(TEXT("debug-serve exited early on port %d (exit=%d)."), CandidatePort, ExitCode);
			}
			return false;
		}

		void Stop()
		{
			if (ProcHandle.IsValid())
			{
				if (FPlatformProcess::IsProcRunning(ProcHandle))
				{
					FPlatformProcess::TerminateProc(ProcHandle, true);
					const double Deadline = FPlatformTime::Seconds() + 2.0;
					while (FPlatformProcess::IsProcRunning(ProcHandle) && FPlatformTime::Seconds() < Deadline)
					{
						FPlatformProcess::Sleep(0.05f);
					}
				}
				FPlatformProcess::CloseProc(ProcHandle);
				ProcHandle.Reset();
			}
			Port = 0;
			BaseUrl.Reset();
		}

		const FString& GetBaseUrl() const { return BaseUrl; }

	private:
		FProcHandle ProcHandle;
		int32 Port = 0;
		FString BaseUrl;
	};

	FDebugServePaths MakePaths(const FString& TempDir, const FString& FileName)
	{
		FDebugServePaths Paths;
		Paths.SourcePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, FileName));
		Paths.IdentityPath = Paths.SourcePath + TEXT(".usids");
		Paths.SurfacePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, TEXT("authoring.surface.json")));
		Paths.AssetPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, TEXT("authoring.asset.json")));
		Paths.ManagedDllPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, TEXT("AuthoringScript.dll")));
		Paths.ChunkPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, TEXT("AuthoringScript.uschunk")));
		Paths.LayoutPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, TEXT("authoring.usgraph")));
		Paths.HistoryPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(TempDir, TEXT("authoring.ushistory.json")));
		return Paths;
	}

	const FFinareAuthoringFunction* FindFunctionByName(
		const FFinareAuthoringSurfaceDocument& Surface,
		const FString& Name)
	{
		for (const FFinareAuthoringAsset& Asset : Surface.Assets)
		{
			for (const FFinareAuthoringFunction& Function : Asset.Functions)
			{
				if (Function.Name == Name)
				{
					return &Function;
				}
			}
		}
		return nullptr;
	}

	const FFinareAuthoringEdit* FindLiteralEditByValue(
		const FFinareAuthoringFunction& Function,
		const FString& ExpectedCurrentValue)
	{
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			for (const FFinareAuthoringEdit& Edit : Action.EditCapabilities)
			{
				if (Edit.Kind == TEXT("literal") && Edit.CurrentValue == ExpectedCurrentValue)
				{
					return &Edit;
				}
			}
		}
		return nullptr;
	}

	FString NormalizeLogicalPath(const FString& Path)
	{
		FString Normalized = Path;
		FPaths::NormalizeFilename(Normalized);
		return Normalized;
	}

	bool CreateLiveWorldAndActor(
		const FString& ManagedDllPath,
		const FString& ScriptTypeName,
		UWorld*& OutWorld,
		UFinareWorldSubsystem*& OutSubsystem,
		AFinareActor*& OutActor,
		UFinareComponent*& OutComponent,
		UFinareAsset*& OutAsset,
		FString& OutError)
	{
		OutWorld = UWorld::CreateWorld(EWorldType::Game, false);
		if (OutWorld == nullptr)
		{
			OutError = TEXT("Failed to create transient Game World.");
			return false;
		}
		if (GEngine != nullptr)
		{
			FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
			WorldContext.SetCurrentWorld(OutWorld);
		}
		if (!OutWorld->bIsWorldInitialized)
		{
			OutWorld->InitWorld();
		}
		OutWorld->InitializeActorsForPlay(FURL());

		OutSubsystem = OutWorld->GetSubsystem<UFinareWorldSubsystem>();
		if (OutSubsystem == nullptr || !OutSubsystem->IsManagedWorldReady())
		{
			OutError = TEXT("UFinareWorldSubsystem managed world host is not ready.");
			return false;
		}

		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		OutActor = OutWorld->SpawnActor<AFinareActor>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (OutActor == nullptr || OutActor->ScriptComponent == nullptr)
		{
			OutError = TEXT("Failed to spawn AFinareActor with ScriptComponent.");
			return false;
		}

		OutAsset = NewObject<UFinareAsset>(GetTransientPackage());
		OutAsset->SchemaVersion = 1;
		OutAsset->ScriptAssemblyPath = ManagedDllPath;
		OutAsset->ScriptTypeName = ScriptTypeName;
		OutAsset->RequiredTargetClass = AFinareActor::StaticClass();

		OutComponent = OutActor->ScriptComponent;
		OutComponent->bStartAutomatically = false;
		OutComponent->ScriptAsset = OutAsset;
		OutWorld->BeginPlay();
		return true;
	}

	void DestroyLiveWorld(UWorld*& World)
	{
		if (World != nullptr)
		{
			if (GEngine != nullptr)
			{
				GEngine->DestroyWorldContext(World);
			}
			World->DestroyWorld(false);
			World = nullptr;
			CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		}
	}

	bool PreviewAndCommitPatch(
		const FString& PreviewUrl,
		const FString& CommitUrl,
		const FString& PayloadJson,
		int64 BaselineRevision,
		const FString& Label,
		FFinareAuthoringPreviewResult& OutPreview,
		FFinareAuthoringWorkspaceResult& OutWorkspace,
		FString& OutError)
	{
		const FString TransactionId = FString::Printf(
			TEXT("tx-%s"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower());
		TArray<TPair<FString, FString>> PreviewHeaders = {
			{TEXT("X-Finare-Baseline-Revision"), LexToString(BaselineRevision)},
			{TEXT("X-Finare-Transaction-Id"), TransactionId},
			{TEXT("X-Finare-Transaction-Label"), Label},
		};
		int32 Status = 0;
		FString Body;
		if (!SendHttpRequestSync(TEXT("POST"), PreviewUrl, PayloadJson, PreviewHeaders, Status, Body, OutError))
		{
			return false;
		}
		if (Status < 200 || Status >= 300)
		{
			OutError = FString::Printf(
				TEXT("Preview failed (HTTP %d): %s | Body=%s"),
				Status,
				*FFinareAuthoringWorkbench::ParseErrorResponse(Body, Status),
				*Body);
			return false;
		}
		if (!FFinareAuthoringWorkbench::ParsePreviewResponse(Body, OutPreview, OutError))
		{
			return false;
		}

		TArray<TPair<FString, FString>> CommitHeaders = {
			{TEXT("X-Finare-Baseline-Revision"), LexToString(BaselineRevision)},
			{TEXT("X-Finare-Transaction-Id"), OutPreview.TransactionId.IsEmpty() ? TransactionId : OutPreview.TransactionId},
			{TEXT("X-Finare-Preview-Token"), OutPreview.PreviewToken},
			{TEXT("X-Finare-Transaction-Label"), Label},
		};
		if (!SendHttpRequestSync(TEXT("POST"), CommitUrl, PayloadJson, CommitHeaders, Status, Body, OutError))
		{
			return false;
		}
		if (Status < 200 || Status >= 300)
		{
			OutError = FString::Printf(
				TEXT("Commit failed (HTTP %d): %s"),
				Status,
				*FFinareAuthoringWorkbench::ParseErrorResponse(Body, Status));
			return false;
		}
		return FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, OutWorkspace, OutError);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareVisualRoundTripGraphPatchAndReloadTest,
	"Finare.Integration.VisualRoundTrip.GraphPatchToSourceAndLiveReload",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareVisualRoundTripGraphPatchAndReloadTest::RunTest(const FString& Parameters)
{
	using namespace UE::Finare::Tests::VisualRoundTrip::Private;

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(
			FPaths::ProjectSavedDir(),
			TEXT("Temp/FinareVisualRoundTripTests"),
			FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	const FString InitialSource = TEXT(
		"using Finare;\n"
		"using Finare.Unreal;\n"
		"\n"
		"namespace FinareVisualRoundTrip;\n"
		"\n"
		"[ScriptAsset(\"Tests/VisualRoundTripActor\")]\n"
		"public sealed class VisualRoundTripActor : UnrealActorScript\n"
		"{\n"
		"    [Visual]\n"
		"    public int ComputeStep()\n"
		"    {\n"
		"        // user-comment-preserved\n"
		"        int step = 2;\n"
		"        return step;\n"
		"    }\n"
		"\n"
		"    protected override void OnTick(float deltaSeconds)\n"
		"    {\n"
		"        int value = ComputeStep();\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:SetManagedActorState\", [$\"step:{value}\"]);\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:IncrementManagedTickCount\", []);\n"
		"    }\n"
		"}\n");

	const FDebugServePaths Paths = MakePaths(TempDir, TEXT("VisualRoundTripActor.cs"));
	if (!FFileHelper::SaveStringToFile(
		InitialSource,
		*Paths.SourcePath,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		AddError(TEXT("Failed to write initial VisualRoundTripActor.cs source."));
		return false;
	}

	// Declared AFTER TempDir ON_SCOPE_EXIT so server shuts down before deleting TempDir.
	FScopedDebugServeProcess Server;
	FString Error;
	if (!Server.Start(Paths, Error))
	{
		AddError(Error);
		return false;
	}

	int32 Status = 0;
	FString Body;
	if (!SendHttpRequestSync(
		TEXT("GET"),
		FFinareAuthoringWorkbench::BuildWorkspaceUrl(Server.GetBaseUrl()),
		TEXT(""),
		{},
		Status,
		Body,
		Error) || Status != 200)
	{
		AddError(Error.IsEmpty() ? FString::Printf(TEXT("GET workspace HTTP %d"), Status) : Error);
		return false;
	}

	FFinareAuthoringWorkspaceResult Workspace;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, Workspace, Error))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Initial workspace Revision == 1"), Workspace.Revision, int64(1));
	TestEqual(TEXT("Initial workspace Generation == 1"), Workspace.Generation, int64(1));

	const FFinareAuthoringFunction* InitialFunc = FindFunctionByName(Workspace.Surface, TEXT("ComputeStep"));
	TestNotNull(TEXT("ComputeStep function projected in workspace surface"), InitialFunc);
	if (InitialFunc == nullptr)
	{
		return false;
	}
	const FString OriginalFunctionId = InitialFunc->Id;

	FFinareAuthoringSurfaceDocument DiskSurface;
	if (!FFinareAuthoringSurfaceReader::LoadFile(Paths.SurfacePath, DiskSurface, Error))
	{
		AddError(Error);
		return false;
	}
	const FFinareAuthoringFunction* DiskFunc = FindFunctionByName(DiskSurface, TEXT("ComputeStep"));
	TestNotNull(TEXT("ComputeStep function present on disk surface"), DiskFunc);
	if (DiskFunc != nullptr)
	{
		TestTrue(TEXT("Graph presentation counts visible actions"), FFinareGraphPresentation::CountVisibleActions(*DiskFunc) > 0);
	}

	// Verify initial graph layout save & reload
	if (InitialFunc->Actions.Num() > 0)
	{
		UFinareEdGraph* Graph = NewObject<UFinareEdGraph>(GetTransientPackage());
		UFinareEdGraphNode* Node = NewObject<UFinareEdGraphNode>(Graph);
		Node->SemanticId = InitialFunc->Actions[0].Id;
		Node->NodePosX = 320;
		Node->NodePosY = 180;
		TArray<UEdGraphNode*> Nodes = { Node };
		if (!FFinareGraphLayoutStore::SaveFunction(Paths.LayoutPath, OriginalFunctionId, Nodes, Error))
		{
			AddError(Error);
			return false;
		}
		FFinareGraphFunctionLayout LoadedLayout;
		if (!FFinareGraphLayoutStore::LoadFunction(Paths.LayoutPath, OriginalFunctionId, LoadedLayout, Error))
		{
			AddError(Error);
			return false;
		}
		const FVector2D* SavedPos = LoadedLayout.NodePositions.Find(Node->SemanticId);
		TestNotNull(TEXT("Saved node position loaded from .usgraph"), SavedPos);
		if (SavedPos != nullptr)
		{
			TestEqual(TEXT("Saved X == 320"), SavedPos->X, 320.0);
			TestEqual(TEXT("Saved Y == 180"), SavedPos->Y, 180.0);
		}
	}

	FFinareCoreClrHost& CoreClr = FFinareCoreClrHost::Get();
	const int32 WorldsBefore = CoreClr.GetManagedWorldCount();
	UWorld* World = nullptr;
	UFinareWorldSubsystem* Subsystem = nullptr;
	AFinareActor* Actor = nullptr;
	UFinareComponent* Component = nullptr;
	UFinareAsset* Asset = nullptr;
	ON_SCOPE_EXIT
	{
		DestroyLiveWorld(World);
	};
	if (!CreateLiveWorldAndActor(
		Paths.ManagedDllPath,
		TEXT("FinareVisualRoundTrip.VisualRoundTripActor"),
		World, Subsystem, Actor, Component, Asset, Error))
	{
		AddError(Error);
		return false;
	}

	const bool bStarted = Component->StartScript();
	TestTrue(TEXT("StartScript v1 succeeds"), bStarted);
	if (!bStarted)
	{
		AddError(Component->LastScriptError);
		return false;
	}
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v1 actor state == step:2"), Actor->ManagedActorState, FString(TEXT("step:2")));
	TestEqual(TEXT("v1 tick count == 1"), Actor->ManagedTickCount, 1);

	// 1. Graph -> C# semantic patch (2 -> 7)
	const FFinareAuthoringEdit* LiteralEdit = FindLiteralEditByValue(*InitialFunc, TEXT("2"));
	TestNotNull(TEXT("Found editable literal '2' in ComputeStep"), LiteralEdit);
	if (LiteralEdit == nullptr)
	{
		return false;
	}
	FString SemanticPatchJson;
	if (!FFinareAuthoringSurfaceReader::BuildSemanticPatch(Workspace.Surface, *LiteralEdit, TEXT("7"), SemanticPatchJson, Error))
	{
		AddError(Error);
		return false;
	}
	const FString SemanticUrl = FFinareAuthoringWorkbench::BuildSemanticPatchUrl(Server.GetBaseUrl());
	FFinareAuthoringPreviewResult SemanticPreview;
	FFinareAuthoringWorkspaceResult WorkspaceV2;
	if (!PreviewAndCommitPatch(
		FFinareAuthoringWorkbench::BuildPreviewUrl(SemanticUrl),
		SemanticUrl,
		SemanticPatchJson,
		1,
		TEXT("Replace literal 2 with 7"),
		SemanticPreview,
		WorkspaceV2,
		Error))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Semantic preview CandidateRevision == 2"), SemanticPreview.CandidateRevision, int64(2));
	TestTrue(TEXT("Semantic preview preserved semantic IDs"), SemanticPreview.RoundTrip.PreservedSemanticIds > 0);
	TestTrue(TEXT("Semantic preview preserved source comment"), SemanticPreview.RoundTrip.PreservedSourceComments >= 1);
	if (SemanticPreview.Files.Num() > 0)
	{
		TestTrue(TEXT("Semantic preview AfterText contains 7"), SemanticPreview.Files[0].AfterText.Contains(TEXT("7")));
		TestTrue(
			TEXT("Semantic preview AfterText preserves user comment"),
			SemanticPreview.Files[0].AfterText.Contains(TEXT("// user-comment-preserved")));
	}
	TestEqual(TEXT("WorkspaceV2 Revision == 2"), WorkspaceV2.Revision, int64(2));
	TestEqual(TEXT("WorkspaceV2 Generation == 2"), WorkspaceV2.Generation, int64(2));
	FString DiskSourceV2;
	TestTrue(TEXT("Loaded updated .cs from disk"), FFileHelper::LoadFileToString(DiskSourceV2, *Paths.SourcePath));
	TestTrue(TEXT("Disk .cs contains step = 7"), DiskSourceV2.Contains(TEXT("7")));
	TestTrue(TEXT("Disk .cs preserves user comment"), DiskSourceV2.Contains(TEXT("// user-comment-preserved")));

	TestTrue(TEXT("ReloadScript v2 succeeds"), Component->ReloadScript());
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v2 actor state == step:7"), Actor->ManagedActorState, FString(TEXT("step:7")));
	TestEqual(TEXT("v2 tick count == 2"), Actor->ManagedTickCount, 2);

	// 2. C# Source -> Graph patch (7 -> 15)
	FString EditedSourceV3 = WorkspaceV2.SourceText;
	TestTrue(
		TEXT("Replaced 'step = 7' with 'step = 15'"),
		EditedSourceV3.ReplaceInline(TEXT("step = 7"), TEXT("step = 15"), ESearchCase::CaseSensitive) == 1);
	FString SourcePatchJson;
	if (!FFinareAuthoringWorkbench::BuildSourceTextPatch(
		WorkspaceV2.SourcePath,
		WorkspaceV2.SourceText,
		EditedSourceV3,
		SourcePatchJson,
		Error))
	{
		AddError(Error);
		return false;
	}
	const FString SourceUrl = FFinareAuthoringWorkbench::BuildSourceTextUrl(Server.GetBaseUrl());
	FFinareAuthoringPreviewResult SourcePreview;
	FFinareAuthoringWorkspaceResult WorkspaceV3;
	if (!PreviewAndCommitPatch(
		FFinareAuthoringWorkbench::BuildPreviewUrl(SourceUrl),
		SourceUrl,
		SourcePatchJson,
		2,
		TEXT("Update step literal to 15 in C#"),
		SourcePreview,
		WorkspaceV3,
		Error))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Source preview CandidateRevision == 3"), SourcePreview.CandidateRevision, int64(3));
	TestTrue(TEXT("Source preview preserved semantic IDs"), SourcePreview.RoundTrip.PreservedSemanticIds > 0);
	TestEqual(TEXT("WorkspaceV3 Revision == 3"), WorkspaceV3.Revision, int64(3));
	TestEqual(TEXT("WorkspaceV3 Generation == 3"), WorkspaceV3.Generation, int64(3));
	const FFinareAuthoringFunction* FuncV3 = FindFunctionByName(WorkspaceV3.Surface, TEXT("ComputeStep"));
	TestNotNull(TEXT("ComputeStep still present in v3 surface"), FuncV3);
	if (FuncV3 != nullptr)
	{
		TestEqual(TEXT("ComputeStep preserved semantic ID across C# edit"), FuncV3->Id, OriginalFunctionId);
	}

	TestTrue(TEXT("ReloadScript v3 succeeds"), Component->ReloadScript());
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v3 actor state == step:15"), Actor->ManagedActorState, FString(TEXT("step:15")));
	TestEqual(TEXT("v3 tick count == 3"), Actor->ManagedTickCount, 3);

	// 3. Undo -> live reload (back to 7)
	TArray<TPair<FString, FString>> UndoHeaders = {
		{TEXT("X-Finare-Baseline-Revision"), LexToString(WorkspaceV3.Revision)},
		{TEXT("X-Finare-Transaction-Label"), TEXT("Undo to 7")},
	};
	if (!SendHttpRequestSync(
		TEXT("POST"),
		FFinareAuthoringWorkbench::BuildUndoUrl(Server.GetBaseUrl()),
		TEXT("{}"),
		UndoHeaders,
		Status,
		Body,
		Error) || Status != 200)
	{
		AddError(Error.IsEmpty() ? FString::Printf(TEXT("Undo HTTP %d: %s"), Status, *Body) : Error);
		return false;
	}
	FFinareAuthoringWorkspaceResult WorkspaceUndo;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, WorkspaceUndo, Error))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("History.bCanRedo == true after undo"), WorkspaceUndo.History.bCanRedo);
	TestTrue(TEXT("Undo source reverted to step = 7"), WorkspaceUndo.SourceText.Contains(TEXT("step = 7")));
	TestTrue(TEXT("ReloadScript after undo succeeds"), Component->ReloadScript());
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("Undo actor state == step:7"), Actor->ManagedActorState, FString(TEXT("step:7")));

	// 4. Redo -> live reload (forward to 15)
	TArray<TPair<FString, FString>> RedoHeaders = {
		{TEXT("X-Finare-Baseline-Revision"), LexToString(WorkspaceUndo.Revision)},
		{TEXT("X-Finare-Transaction-Label"), TEXT("Redo to 15")},
	};
	if (!SendHttpRequestSync(
		TEXT("POST"),
		FFinareAuthoringWorkbench::BuildRedoUrl(Server.GetBaseUrl()),
		TEXT("{}"),
		RedoHeaders,
		Status,
		Body,
		Error) || Status != 200)
	{
		AddError(Error.IsEmpty() ? FString::Printf(TEXT("Redo HTTP %d: %s"), Status, *Body) : Error);
		return false;
	}
	FFinareAuthoringWorkspaceResult WorkspaceRedo;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, WorkspaceRedo, Error))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("Redo source restored to step = 15"), WorkspaceRedo.SourceText.Contains(TEXT("step = 15")));
	TestTrue(TEXT("ReloadScript after redo succeeds"), Component->ReloadScript());
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("Redo actor state == step:15"), Actor->ManagedActorState, FString(TEXT("step:15")));

	// Clean teardown
	Component->StopScript();
	TestFalse(TEXT("Script stopped cleanly"), Component->bScriptRunning);
	TestEqual(TEXT("Zero managed scripts after StopScript"), Subsystem->GetManagedScriptCount(), 0);
	Actor->Destroy();
	DestroyLiveWorld(World);
	TestEqual(TEXT("Managed world count restored after teardown"), CoreClr.GetManagedWorldCount(), WorldsBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareVisualRoundTripDeclarationAndLayoutTest,
	"Finare.Integration.VisualRoundTrip.DeclarationPatchAndLayoutSidecar",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareVisualRoundTripDeclarationAndLayoutTest::RunTest(const FString& Parameters)
{
	using namespace UE::Finare::Tests::VisualRoundTrip::Private;

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(
			FPaths::ProjectSavedDir(),
			TEXT("Temp/FinareVisualRoundTripTests"),
			FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	const FString InitialSource = TEXT(
		"using Finare;\n"
		"\n"
		"namespace FinareVisualRoundTrip;\n"
		"\n"
		"[ScriptAsset(\"Tests/DeclarationRoundTrip\")]\n"
		"public sealed class DeclarationRoundTrip\n"
		"{\n"
		"    [Visual]\n"
		"    public int BaseValue()\n"
		"    {\n"
		"        int v = 10;\n"
		"        return v;\n"
		"    }\n"
		"}\n");

	const FDebugServePaths Paths = MakePaths(TempDir, TEXT("DeclarationRoundTrip.cs"));
	if (!FFileHelper::SaveStringToFile(
		InitialSource,
		*Paths.SourcePath,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		AddError(TEXT("Failed to write DeclarationRoundTrip.cs."));
		return false;
	}

	FScopedDebugServeProcess Server;
	FString Error;
	if (!Server.Start(Paths, Error))
	{
		AddError(Error);
		return false;
	}

	int32 Status = 0;
	FString Body;
	if (!SendHttpRequestSync(
		TEXT("GET"),
		FFinareAuthoringWorkbench::BuildWorkspaceUrl(Server.GetBaseUrl()),
		TEXT(""),
		{},
		Status,
		Body,
		Error) || Status != 200)
	{
		AddError(Error.IsEmpty() ? FString::Printf(TEXT("GET workspace HTTP %d"), Status) : Error);
		return false;
	}

	FFinareAuthoringWorkspaceResult Workspace;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, Workspace, Error))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Single asset projected"), Workspace.Surface.Assets.Num(), 1);
	if (Workspace.Surface.Assets.Num() == 0)
	{
		return false;
	}

	// Add exposed state BonusScore (int = 42, InstanceEditable)
	FFinareAuthoringExposure Exposure;
	Exposure.bInstanceEditable = true;
	Exposure.Category = TEXT("Scoring");
	FString StatePatchJson;
	if (!FFinareAuthoringSurfaceReader::BuildStateAdditionPatch(
		Workspace.Surface,
		Workspace.Surface.Assets[0],
		TEXT("BonusScore"),
		TEXT("int"),
		TEXT("integer"),
		TEXT("42"),
		Exposure,
		StatePatchJson,
		Error))
	{
		AddError(Error);
		return false;
	}
	const FString DeclUrl = FFinareAuthoringWorkbench::BuildDeclarationPatchUrl(Server.GetBaseUrl());
	FFinareAuthoringPreviewResult StatePreview;
	FFinareAuthoringWorkspaceResult WorkspaceV2;
	if (!PreviewAndCommitPatch(
		FFinareAuthoringWorkbench::BuildPreviewUrl(DeclUrl),
		DeclUrl,
		StatePatchJson,
		Workspace.Revision,
		TEXT("Add BonusScore state"),
		StatePreview,
		WorkspaceV2,
		Error))
	{
		AddError(Error);
		return false;
	}

	const FFinareAuthoringState* AddedState = WorkspaceV2.Surface.Assets[0].States.FindByPredicate(
		[](const FFinareAuthoringState& Candidate) { return Candidate.Name == TEXT("BonusScore"); });
	TestNotNull(TEXT("BonusScore state projected after commit"), AddedState);
	if (AddedState == nullptr)
	{
		return false;
	}
	TestTrue(TEXT("BonusScore exposure bInstanceEditable == true"), AddedState->Exposure.bInstanceEditable);
	const FString BonusScoreId = AddedState->Id;

	// Add [Visual] function GetBonus returning int
	FString FuncPatchJson;
	if (!FFinareAuthoringSurfaceReader::BuildFunctionAdditionPatch(
		WorkspaceV2.Surface,
		WorkspaceV2.Surface.Assets[0],
		TEXT("GetBonus"),
		TEXT("int"),
		false,
		{},
		FuncPatchJson,
		Error))
	{
		AddError(Error);
		return false;
	}
	FFinareAuthoringPreviewResult FuncPreview;
	FFinareAuthoringWorkspaceResult WorkspaceV3;
	if (!PreviewAndCommitPatch(
		FFinareAuthoringWorkbench::BuildPreviewUrl(DeclUrl),
		DeclUrl,
		FuncPatchJson,
		WorkspaceV2.Revision,
		TEXT("Add GetBonus function"),
		FuncPreview,
		WorkspaceV3,
		Error))
	{
		AddError(Error);
		return false;
	}

	const FFinareAuthoringFunction* AddedFunc = FindFunctionByName(WorkspaceV3.Surface, TEXT("GetBonus"));
	TestNotNull(TEXT("GetBonus function projected after commit"), AddedFunc);
	const FFinareAuthoringState* BonusAfter = WorkspaceV3.Surface.Assets[0].States.FindByPredicate(
		[](const FFinareAuthoringState& Candidate) { return Candidate.Name == TEXT("BonusScore"); });
	TestNotNull(TEXT("BonusScore still present after adding function"), BonusAfter);
	if (BonusAfter != nullptr)
	{
		TestEqual(TEXT("BonusScore preserved semantic ID"), BonusAfter->Id, BonusScoreId);
	}

	// Layout sidecar round-trip with node, comment region, and reroute control point
	const FFinareAuthoringFunction* BaseFunc = FindFunctionByName(WorkspaceV3.Surface, TEXT("BaseValue"));
	TestNotNull(TEXT("BaseValue function available for layout test"), BaseFunc);
	if (BaseFunc == nullptr || BaseFunc->Actions.Num() == 0)
	{
		return false;
	}

	UFinareEdGraph* Graph = NewObject<UFinareEdGraph>(GetTransientPackage());
	UFinareEdGraphNode* Node = NewObject<UFinareEdGraphNode>(Graph);
	Node->SemanticId = BaseFunc->Actions[0].Id;
	Node->NodePosX = 120;
	Node->NodePosY = 240;

	UFinareEdGraphCommentNode* Comment = NewObject<UFinareEdGraphCommentNode>(Graph);
	Comment->LayoutId = TEXT("comment-core");
	Comment->NodeComment = TEXT("Core Calculation");
	Comment->NodePosX = 80;
	Comment->NodePosY = 200;
	Comment->NodeWidth = 420;
	Comment->NodeHeight = 260;
	Comment->bLayoutCollapsed = false;

	TArray<UEdGraphNode*> GraphNodes = { Node, Comment };
	FString RerouteEdgeId;
	if (BaseFunc->Edges.Num() > 0)
	{
		RerouteEdgeId = BaseFunc->Edges[0].Id;
		UFinareEdGraphRerouteNode* Reroute = NewObject<UFinareEdGraphRerouteNode>(Graph);
		Reroute->EdgeId = RerouteEdgeId;
		Reroute->PointIndex = 0;
		Reroute->NodePosX = 260;
		Reroute->NodePosY = 300;
		GraphNodes.Add(Reroute);
	}

	if (!FFinareGraphLayoutStore::SaveFunction(Paths.LayoutPath, BaseFunc->Id, GraphNodes, Error))
	{
		AddError(Error);
		return false;
	}
	FFinareGraphFunctionLayout Loaded;
	if (!FFinareGraphLayoutStore::LoadFunction(Paths.LayoutPath, BaseFunc->Id, Loaded, Error))
	{
		AddError(Error);
		return false;
	}

	const FVector2D* NodePos = Loaded.NodePositions.Find(Node->SemanticId);
	TestNotNull(TEXT("Node position loaded"), NodePos);
	if (NodePos != nullptr)
	{
		TestEqual(TEXT("Node X == 120"), NodePos->X, 120.0);
		TestEqual(TEXT("Node Y == 240"), NodePos->Y, 240.0);
	}
	TestEqual(TEXT("One comment region loaded"), Loaded.CommentRegions.Num(), 1);
	if (Loaded.CommentRegions.Num() == 1)
	{
		TestEqual(TEXT("Comment Id matches"), Loaded.CommentRegions[0].Id, FString(TEXT("comment-core")));
		TestEqual(TEXT("Comment title matches"), Loaded.CommentRegions[0].Title, FString(TEXT("Core Calculation")));
		TestTrue(TEXT("Comment contains enclosed node"), Loaded.CommentRegions[0].NodeIds.Contains(Node->SemanticId));
	}
	if (!RerouteEdgeId.IsEmpty())
	{
		TestEqual(TEXT("One routing hint loaded"), Loaded.RoutingHints.Num(), 1);
		if (Loaded.RoutingHints.Num() == 1)
		{
			TestEqual(TEXT("Routing hint edge ID matches"), Loaded.RoutingHints[0].EdgeId, RerouteEdgeId);
			TestEqual(TEXT("Routing hint control point count == 1"), Loaded.RoutingHints[0].ControlPoints.Num(), 1);
			if (Loaded.RoutingHints[0].ControlPoints.Num() == 1)
			{
				TestEqual(TEXT("Reroute X == 260"), Loaded.RoutingHints[0].ControlPoints[0].X, 260.0);
				TestEqual(TEXT("Reroute Y == 300"), Loaded.RoutingHints[0].ControlPoints[0].Y, 300.0);
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareVisualRoundTripInvalidEditRejectedTest,
	"Finare.Integration.VisualRoundTrip.InvalidSourceEditRejectedPreservesLiveGeneration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareVisualRoundTripInvalidEditRejectedTest::RunTest(const FString& Parameters)
{
	using namespace UE::Finare::Tests::VisualRoundTrip::Private;

	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(
			FPaths::ProjectSavedDir(),
			TEXT("Temp/FinareVisualRoundTripTests"),
			FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	const FString InitialSource = TEXT(
		"using Finare;\n"
		"using Finare.Unreal;\n"
		"\n"
		"namespace FinareVisualRoundTrip;\n"
		"\n"
		"[ScriptAsset(\"Tests/VisualRoundTripReject\")]\n"
		"public sealed class VisualRoundTripReject : UnrealActorScript\n"
		"{\n"
		"    [Visual]\n"
		"    public int ComputeStep()\n"
		"    {\n"
		"        int step = 2;\n"
		"        return step;\n"
		"    }\n"
		"\n"
		"    protected override void OnTick(float deltaSeconds)\n"
		"    {\n"
		"        int value = ComputeStep();\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:SetManagedActorState\", [$\"step:{value}\"]);\n"
		"        Context.Bridge.Invoke(Context.Target, \"/Script/FinareRuntime.FinareActor:IncrementManagedTickCount\", []);\n"
		"    }\n"
		"}\n");

	const FDebugServePaths Paths = MakePaths(TempDir, TEXT("VisualRoundTripReject.cs"));
	if (!FFileHelper::SaveStringToFile(
		InitialSource,
		*Paths.SourcePath,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		AddError(TEXT("Failed to write VisualRoundTripReject.cs."));
		return false;
	}

	FScopedDebugServeProcess Server;
	FString Error;
	if (!Server.Start(Paths, Error))
	{
		AddError(Error);
		return false;
	}

	int32 Status = 0;
	FString Body;
	if (!SendHttpRequestSync(
		TEXT("GET"),
		FFinareAuthoringWorkbench::BuildWorkspaceUrl(Server.GetBaseUrl()),
		TEXT(""),
		{},
		Status,
		Body,
		Error) || Status != 200)
	{
		AddError(Error.IsEmpty() ? FString::Printf(TEXT("GET workspace HTTP %d"), Status) : Error);
		return false;
	}
	FFinareAuthoringWorkspaceResult Workspace;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, Workspace, Error))
	{
		AddError(Error);
		return false;
	}

	FFinareCoreClrHost& CoreClr = FFinareCoreClrHost::Get();
	const int32 WorldsBefore = CoreClr.GetManagedWorldCount();
	UWorld* World = nullptr;
	UFinareWorldSubsystem* Subsystem = nullptr;
	AFinareActor* Actor = nullptr;
	UFinareComponent* Component = nullptr;
	UFinareAsset* Asset = nullptr;
	ON_SCOPE_EXIT
	{
		DestroyLiveWorld(World);
	};
	if (!CreateLiveWorldAndActor(
		Paths.ManagedDllPath,
		TEXT("FinareVisualRoundTrip.VisualRoundTripReject"),
		World, Subsystem, Actor, Component, Asset, Error))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("StartScript v1 succeeds"), Component->StartScript());
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("v1 actor state == step:2"), Actor->ManagedActorState, FString(TEXT("step:2")));

	// Submit invalid C# syntax to preview endpoint
	FString BrokenSource = Workspace.SourceText;
	BrokenSource.ReplaceInline(TEXT("int step = 2;"), TEXT("int step = ;"), ESearchCase::CaseSensitive);
	FString SourcePatchJson;
	if (!FFinareAuthoringWorkbench::BuildSourceTextPatch(
		Workspace.SourcePath,
		Workspace.SourceText,
		BrokenSource,
		SourcePatchJson,
		Error))
	{
		AddError(Error);
		return false;
	}
	const FString PreviewUrl = FFinareAuthoringWorkbench::BuildPreviewUrl(
		FFinareAuthoringWorkbench::BuildSourceTextUrl(Server.GetBaseUrl()));
	TArray<TPair<FString, FString>> Headers = {
		{TEXT("X-Finare-Baseline-Revision"), LexToString(Workspace.Revision)},
		{TEXT("X-Finare-Transaction-Label"), TEXT("Broken syntax edit")},
	};
	if (!SendHttpRequestSync(TEXT("POST"), PreviewUrl, SourcePatchJson, Headers, Status, Body, Error))
	{
		AddError(Error);
		return false;
	}
	TestTrue(
		FString::Printf(TEXT("Invalid C# preview returned HTTP 4xx (got %d)"), Status),
		Status >= 400 && Status < 500);

	FFinareAuthoringErrorResult Failure;
	FString ParseError;
	if (!FFinareAuthoringWorkbench::ParseErrorResponse(Body, Status, Failure, ParseError))
	{
		AddError(FString::Printf(TEXT("ParseErrorResponse failed: %s (body=%s)"), *ParseError, *Body));
		return false;
	}
	TestTrue(TEXT("Failure contains diagnostics"), Failure.Diagnostics.Num() > 0);
	TestTrue(
		TEXT("BuildEditorDiagnostics produces editor diagnostics"),
		FFinareAuthoringWorkbench::BuildEditorDiagnostics(Failure).Num() > 0);

	// Verify workspace revision & generation unchanged and disk file untouched
	if (!SendHttpRequestSync(
		TEXT("GET"),
		FFinareAuthoringWorkbench::BuildWorkspaceUrl(Server.GetBaseUrl()),
		TEXT(""),
		{},
		Status,
		Body,
		Error) || Status != 200)
	{
		AddError(Error.IsEmpty() ? FString::Printf(TEXT("GET workspace HTTP %d"), Status) : Error);
		return false;
	}
	FFinareAuthoringWorkspaceResult WorkspaceAfter;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(Body, WorkspaceAfter, Error))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Revision remained 1"), WorkspaceAfter.Revision, int64(1));
	TestEqual(TEXT("Generation remained 1"), WorkspaceAfter.Generation, int64(1));
	FString DiskAfter;
	TestTrue(TEXT("Loaded disk source after rejected preview"), FFileHelper::LoadFileToString(DiskAfter, *Paths.SourcePath));
	TestTrue(TEXT("Disk source still contains valid 'int step = 2;'"), DiskAfter.Contains(TEXT("int step = 2;")));

	// Live actor still runs v1 cleanly
	Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("Live actor still reports step:2"), Actor->ManagedActorState, FString(TEXT("step:2")));
	TestEqual(TEXT("Live actor tick count incremented to 2"), Actor->ManagedTickCount, 2);

	Component->StopScript();
	Actor->Destroy();
	DestroyLiveWorld(World);
	TestEqual(TEXT("Managed world count restored after teardown"), CoreClr.GetManagedWorldCount(), WorldsBefore);
	return true;
}

#endif
