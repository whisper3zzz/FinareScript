#include "Misc/AutomationTest.h"

#include "Async/Async.h"
#include "Components/SceneComponent.h"
#include "Engine/Blueprint.h"
#include "FinareAsset.h"
#include "FinareBlueprint.h"
#include "FinareCoreClrHost.h"
#include "FinareHostApiV2.h"
#include "FinareInvocationBridge.h"
#include "FinareNativeTransport.h"
#include "FinareObjectRegistry.h"
#include "Fixtures/FinareTestObjects.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"
#include "Interfaces/IPluginManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

#if WITH_AUTOMATION_TESTS

namespace
{
	FString ResolveBundledDotNet()
	{
		const FString Bundled = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::EngineDir(), TEXT("Binaries/ThirdParty/DotNet/10.0/win-x64/dotnet.exe")));
		return IFileManager::Get().FileExists(*Bundled) ? Bundled : TEXT("dotnet");
	}

	bool BuildTempCSharpAssembly(
		const FString& TempDir,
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

		const FString ProjDir = FPaths::Combine(TempDir, AssemblyName);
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
			OutError = TEXT("Failed to write temporary C# project files.");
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
	FFinareNativeConstructionFingerprintAndHierarchyTest,
	"Finare.Integration.NativeConstruction.FingerprintAndHierarchy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareNativeConstructionFingerprintAndHierarchyTest::RunTest(const FString& Parameters)
{
	const FString TempDir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Temp/FinareNativeConstructionTests"), FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	IFileManager::Get().MakeDirectory(*TempDir, true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	};

	const FString SourceV1 = TEXT(
		"using Finare.Unreal;\n"
		"public sealed class ConstructActorTest : UnrealObjectScript\n"
		"{\n"
		"    public void Unrelated() { _ = 1; }\n"
		"    protected override void OnConstruct(UnrealConstructionContext context)\n"
		"    {\n"
		"        context.Bridge.WriteProperty(context.Host.Handle, \"/Script/FinareTests.FinareTestConstructActor:MoveSpeed\", 600.0f);\n"
		"        context.Bridge.WriteProperty(context.Host.Handle, \"/Script/FinareTests.FinareTestConstructActor:JumpHeight\", 250.0f);\n"
		"    }\n"
		"}\n");

	// Unrelated edit + new class shifts metadata tokens without changing OnConstruct behavior.
	const FString SourceV2 = TEXT(
		"using Finare.Unreal;\n"
		"public sealed class UnrelatedAddedType { public string Msg => \"hello\"; }\n"
		"public sealed class ConstructActorTest : UnrealObjectScript\n"
		"{\n"
		"    public void AddedBefore() { _ = \"shift tokens\"; }\n"
		"    public void Unrelated() { _ = 9999; }\n"
		"    protected override void OnConstruct(UnrealConstructionContext context)\n"
		"    {\n"
		"        context.Bridge.WriteProperty(context.Host.Handle, \"/Script/FinareTests.FinareTestConstructActor:MoveSpeed\", 600.0f);\n"
		"        context.Bridge.WriteProperty(context.Host.Handle, \"/Script/FinareTests.FinareTestConstructActor:JumpHeight\", 250.0f);\n"
		"    }\n"
		"}\n");

	// Actual OnConstruct change.
	const FString SourceV3 = TEXT(
		"using Finare.Unreal;\n"
		"public sealed class ConstructActorTest : UnrealObjectScript\n"
		"{\n"
		"    public void Unrelated() { _ = 1; }\n"
		"    protected override void OnConstruct(UnrealConstructionContext context)\n"
		"    {\n"
		"        context.Bridge.WriteProperty(context.Host.Handle, \"/Script/FinareTests.FinareTestConstructActor:MoveSpeed\", 850.0f);\n"
		"        context.Bridge.WriteProperty(context.Host.Handle, \"/Script/FinareTests.FinareTestConstructActor:JumpHeight\", 300.0f);\n"
		"    }\n"
		"}\n");

	FString DllV1, DllV2, DllV3, Error;
	if (!TestTrue(TEXT("Build C# v1"), BuildTempCSharpAssembly(TempDir, TEXT("ConstructV1"), SourceV1, DllV1, Error)))
	{
		AddError(Error);
		return false;
	}
	if (!TestTrue(TEXT("Build C# v2"), BuildTempCSharpAssembly(TempDir, TEXT("ConstructV2"), SourceV2, DllV2, Error)))
	{
		AddError(Error);
		return false;
	}
	if (!TestTrue(TEXT("Build C# v3"), BuildTempCSharpAssembly(TempDir, TEXT("ConstructV3"), SourceV3, DllV3, Error)))
	{
		AddError(Error);
		return false;
	}

	// Verify per-type fingerprint stability across unrelated edits and sensitivity to OnConstruct edits.
	bool bHookV1 = false, bHookV2 = false, bHookV3 = false;
	FString DigestV1, DigestV2, DigestV3;
	TestTrue(TEXT("Inspect v1"), UFinareBlueprintGeneratedClass::InspectManagedConstruction(DllV1, TEXT("ConstructActorTest"), bHookV1, DigestV1, Error));
	TestTrue(TEXT("Inspect v2"), UFinareBlueprintGeneratedClass::InspectManagedConstruction(DllV2, TEXT("ConstructActorTest"), bHookV2, DigestV2, Error));
	TestTrue(TEXT("Inspect v3"), UFinareBlueprintGeneratedClass::InspectManagedConstruction(DllV3, TEXT("ConstructActorTest"), bHookV3, DigestV3, Error));
	TestTrue(TEXT("v1 has OnConstruct"), bHookV1);
	TestTrue(TEXT("v2 has OnConstruct"), bHookV2);
	TestTrue(TEXT("v3 has OnConstruct"), bHookV3);
	TestTrue(TEXT("Digest uses ctor-v1 prefix"), DigestV1.StartsWith(TEXT("ctor-v1:")));
	TestEqual(TEXT("Unrelated edits keep identical constructor digest"), DigestV2, DigestV1);
	TestNotEqual(TEXT("OnConstruct edit changes constructor digest"), DigestV3, DigestV1);

	// Create parent UFinareBlueprint + UFinareAsset targeting AFinareTestConstructActor.
	UPackage* TransientPkg = GetTransientPackage();
	UFinareAsset* ScriptAsset = NewObject<UFinareAsset>(TransientPkg, MakeUniqueObjectName(TransientPkg, UFinareAsset::StaticClass(), TEXT("TestConstructAsset")));
	ScriptAsset->ScriptTypeName = TEXT("ConstructActorTest");
	ScriptAsset->ScriptAssemblyPath = DllV1;
	ScriptAsset->ScriptClassKind = EFinareClassKind::Actor;

	UFinareBlueprint* ParentBp = CastChecked<UFinareBlueprint>(FKismetEditorUtilities::CreateBlueprint(
		AFinareTestConstructActor::StaticClass(),
		TransientPkg,
		MakeUniqueObjectName(TransientPkg, UFinareBlueprint::StaticClass(), TEXT("TestConstructParentBP")),
		BPTYPE_Normal,
		UFinareBlueprint::StaticClass(),
		UFinareBlueprintGeneratedClass::StaticClass()));
	ParentBp->ScriptAsset = ScriptAsset;
	const FString ExpectedParentClassPath = FString::Printf(TEXT("%s.%s_C"), *ParentBp->GetOutermost()->GetName(), *ParentBp->GetName());
	ScriptAsset->GeneratedClassPath = FSoftClassPath(ExpectedParentClassPath);

	FKismetEditorUtilities::CompileBlueprint(ParentBp, EBlueprintCompileOptions::SkipGarbageCollection);
	UFinareBlueprintGeneratedClass* ParentClass = Cast<UFinareBlueprintGeneratedClass>(ParentBp->GeneratedClass);
	if (!TestNotNull(TEXT("Parent generated class exists"), ParentClass))
	{
		return false;
	}
	TestTrue(TEXT("Parent class has managed construction"), ParentClass->bHasManagedConstruction);
	TestEqual(TEXT("Parent class stored ctor-v1 digest"), ParentClass->ManagedConstructionProgramHash, DigestV1);

	AFinareTestConstructActor* ParentCdo = Cast<AFinareTestConstructActor>(ParentClass->GetDefaultObject());
	if (!TestNotNull(TEXT("Parent CDO exists"), ParentCdo))
	{
		return false;
	}
	TestEqual(TEXT("Parent CDO MoveSpeed from v1 OnConstruct"), ParentCdo->MoveSpeed, 600.0f);
	TestEqual(TEXT("Parent CDO JumpHeight from v1 OnConstruct"), ParentCdo->JumpHeight, 250.0f);

	// Validate v2 (unrelated edit) passes against v1 CDO without requiring rebuild!
	TestTrue(TEXT("Validate v2 passes against v1 CDO"), ParentClass->ValidateManagedConstruction(DllV2, Error));
	// Validate v3 (real OnConstruct edit) is rejected against v1 CDO!
	TestFalse(TEXT("Validate v3 rejected against v1 CDO"), ParentClass->ValidateManagedConstruction(DllV3, Error));

	// Edit parent CDO JumpHeight explicitly and compile a child Blueprint.
	// Child CDO construction must NOT clobber the parent-edited JumpHeight back to 250.0f.
	ParentCdo->JumpHeight = 999.0f;
	UBlueprint* ChildBp = FKismetEditorUtilities::CreateBlueprint(
		ParentClass,
		TransientPkg,
		MakeUniqueObjectName(TransientPkg, UBlueprint::StaticClass(), TEXT("TestConstructChildBP")),
		BPTYPE_Normal,
		UBlueprint::StaticClass(),
		UBlueprintGeneratedClass::StaticClass());
	FKismetEditorUtilities::CompileBlueprint(ChildBp, EBlueprintCompileOptions::SkipGarbageCollection);
	AFinareTestConstructActor* ChildCdo = ChildBp && ChildBp->GeneratedClass
		? Cast<AFinareTestConstructActor>(ChildBp->GeneratedClass->GetDefaultObject())
		: nullptr;
	if (!TestNotNull(TEXT("Child CDO exists"), ChildCdo))
	{
		return false;
	}
	TestEqual(TEXT("Child CDO preserves parent-edited JumpHeight (999)"), ChildCdo->JumpHeight, 999.0f);

	// Recompile ParentBp with v3 (MoveSpeed: 600 -> 850, JumpHeight: 250 -> 300).
	// Unedited MoveSpeed must update to 850 while explicit override JumpHeight=999 must be preserved.
	ScriptAsset->ScriptAssemblyPath = DllV3;
	FKismetEditorUtilities::CompileBlueprint(ParentBp, EBlueprintCompileOptions::SkipGarbageCollection);
	ParentClass = Cast<UFinareBlueprintGeneratedClass>(ParentBp->GeneratedClass);
	ParentCdo = ParentClass ? Cast<AFinareTestConstructActor>(ParentClass->GetDefaultObject()) : nullptr;
	if (!TestNotNull(TEXT("Recompiled parent CDO exists"), ParentCdo))
	{
		return false;
	}
	TestEqual(TEXT("Recompiled parent CDO updated to v3 digest"), ParentClass->ManagedConstructionProgramHash, DigestV3);
	TestEqual(TEXT("Recompiled parent CDO MoveSpeed default recorded as 850"),
		ParentClass->ManagedConstructionDefaults.FindRef(TEXT("MoveSpeed")), FString(TEXT("850.000000")));
	TestEqual(TEXT("Recompiled parent CDO updates unedited MoveSpeed to 850"), ParentCdo->MoveSpeed, 850.0f);
	TestEqual(TEXT("Recompiled parent CDO preserves explicit JumpHeight override (999)"), ParentCdo->JumpHeight, 999.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareNativeConstructionThreadPinnedScopeTest,
	"Finare.Integration.NativeConstruction.ThreadPinnedScope",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareNativeConstructionThreadPinnedScopeTest::RunTest(const FString& Parameters)
{
	UObject* Root = NewObject<UFinareTestObject>(GetTransientPackage(), NAME_None, RF_Transient);
	USceneComponent* Child = NewObject<USceneComponent>(Root, NAME_None, RF_Transient);

	bool bWorkerSucceeded = false;
	bool bForeignRejected = false;
	FString WorkerError;

	TFuture<void> Worker = Async(EAsyncExecution::Thread, [&]()
	{
		const uint32 WorkerThreadId = FPlatformTLS::GetCurrentThreadId();
		FFinareObjectRegistry Registry(*Root);
		FFinareInvocationBridge Bridge(Registry);
		FFinareNativeBridgeContext* Context = new FFinareNativeBridgeContext(Bridge, WorkerThreadId);
		ON_SCOPE_EXIT
		{
			Context->Detach();
			Context->Release();
		};

		FFinareObjectHandleResult Result;
		const FFinareObjectHandle RootHandle = Registry.RegisterObject(Root, Result);
		if (!Result.IsSuccess())
		{
			WorkerError = FString::Printf(TEXT("RegisterObject(Root) failed: %s"), *Result.Message);
			return;
		}
		const FFinareObjectHandle ChildHandle = Registry.RegisterObject(Child, Result);
		if (!Result.IsSuccess())
		{
			WorkerError = FString::Printf(TEXT("RegisterObject(Child) failed: %s"), *Result.Message);
			return;
		}

		bool bExecutedOnOwner = false;
		const bool bOk = Context->Execute([&](FFinareInvocationBridge& InBridge)
		{
			bExecutedOnOwner = true;
			FFinareObjectHandleResult ResolveRes;
			UObject* Resolved = InBridge.GetObjectRegistry().ResolveObject(ChildHandle, ResolveRes);
			if (Resolved != Child)
			{
				WorkerError = TEXT("Child handle resolved to wrong object on worker thread.");
			}
		});
		if (!bOk || !bExecutedOnOwner || !WorkerError.IsEmpty())
		{
			if (WorkerError.IsEmpty())
			{
				WorkerError = TEXT("Context->Execute failed on owning worker thread.");
			}
			return;
		}

		// Spawn a foreign thread and verify both Registry and Context reject access immediately (no deadlock).
		TFuture<void> Foreign = Async(EAsyncExecution::Thread, [&]()
		{
			FFinareObjectHandleResult ForeignRes;
			UObject* ForeignObj = Registry.ResolveObject(RootHandle, ForeignRes);
			const bool bForeignExec = Context->Execute([](FFinareInvocationBridge&) {});
			bForeignRejected = (ForeignObj == nullptr) &&
				(ForeignRes.Error == EFinareObjectHandleError::NotGameThread) &&
				!bForeignExec;
		});
		Foreign.Wait();
		bWorkerSucceeded = bForeignRejected;
	});
	Worker.Wait();

	TestTrue(FString::Printf(TEXT("Thread-pinned construction scope succeeded on worker thread (%s)"), *WorkerError), bWorkerSucceeded);
	TestTrue(TEXT("Foreign thread access rejected without enqueueing or deadlocking"), bForeignRejected);
	return bWorkerSucceeded && bForeignRejected;
}

#endif
