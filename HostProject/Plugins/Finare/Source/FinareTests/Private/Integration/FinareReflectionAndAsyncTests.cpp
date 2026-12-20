#include "Misc/AutomationTest.h"

#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "FinareAsyncService.h"
#include "FinareInvocationBridge.h"
#include "FinareObjectRegistry.h"
#include "FinareReflectionExporter.h"
#include "Fixtures/FinareTestObjects.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

#if WITH_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareReflectionInterfaceDispatchAndExportTest,
	"Finare.Integration.ReflectionSurface.InterfaceDispatchAndExport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareReflectionInterfaceDispatchAndExportTest::RunTest(const FString& Parameters)
{
	UObject* Host = GetTransientPackage();
	UFinareTestInteractableTarget* Target = NewObject<UFinareTestInteractableTarget>(Host, NAME_None, RF_Transient);
	UFinareTestObject* NonImplementer = NewObject<UFinareTestObject>(Host, NAME_None, RF_Transient);
	Target->BaseScore = 40;

	FFinareObjectRegistry Registry(*Host);
	FFinareInvocationBridge Bridge(Registry);

	FFinareObjectHandleResult HandleResult;
	const FFinareObjectHandle TargetHandle = Registry.RegisterObject(Target, HandleResult);
	TestTrue(TEXT("Registered interface target handle"), HandleResult.IsSuccess());
	const FFinareObjectHandle NonImplHandle = Registry.RegisterObject(NonImplementer, HandleResult);
	TestTrue(TEXT("Registered non-implementer handle"), HandleResult.IsSuccess());

	// 1. Dispatch UInterface BlueprintNativeEvent via reflection fallback (CLASS_Interface -> concrete owner).
	const FString InterfaceFnPath = TEXT("/Script/FinareTests.FinareTestInteractable:ComputeInteractionScore");
	FFinareValue BonusArg;
	BonusArg.Kind = EFinareValueKind::Int32;
	BonusArg.Int32Value = 17;
	FFinareValue ReturnValue;
	FFinareInvocationResult InvokeResult;
	const bool bDispatched = Bridge.Invoke(TargetHandle, InterfaceFnPath, {BonusArg}, ReturnValue, InvokeResult);
	TestTrue(FString::Printf(TEXT("Interface reflection dispatch succeeded (%s)"), *InvokeResult.Message), bDispatched);
	TestEqual(TEXT("Interface return kind is Int32"), ReturnValue.Kind, EFinareValueKind::Int32);
	TestEqual(TEXT("Interface return value is BaseScore + Bonus"), ReturnValue.Int32Value, 57);

	// 2. Non-implementer is rejected with TargetTypeMismatch.
	FFinareValue BadReturn;
	FFinareInvocationResult BadResult;
	const bool bBadDispatched = Bridge.Invoke(NonImplHandle, InterfaceFnPath, {BonusArg}, BadReturn, BadResult);
	TestFalse(TEXT("Non-implementer rejected"), bBadDispatched);
	TestEqual(TEXT("Non-implementer error is TargetTypeMismatch"), BadResult.Error, EFinareInvocationError::TargetTypeMismatch);

	// 3. Export FinareTestInteractable and confirm interface metadata + non-nativeInterfaceCall flag.
	const FString TempJson = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Temp/FinareReflectionExportTest"), FGuid::NewGuid().ToString(EGuidFormats::Digits) + TEXT(".json")));
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(TempJson), true);
	ON_SCOPE_EXIT
	{
		IFileManager::Get().Delete(*TempJson, false, true);
	};

	FFinareReflectionExportOptions Options;
	Options.OutputPath = TempJson;
	Options.Modules = {TEXT("FinareTests")};
	Options.ClassPaths = {TEXT("/Script/FinareTests.FinareTestInteractable")};
	FFinareReflectionExportResult ExportResult;
	FText ExportError;
	const bool bExported = FFinareReflectionExporter::Export(Options, ExportResult, ExportError);
	TestTrue(FString::Printf(TEXT("Reflection export succeeded (%s)"), *ExportError.ToString()), bExported);
	if (!bExported)
	{
		return false;
	}

	FString JsonText;
	TestTrue(TEXT("Read exported reflection JSON"), FFileHelper::LoadFileToString(JsonText, *TempJson));
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	TestTrue(TEXT("Parse exported reflection JSON"), FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid());
	if (!Root.IsValid())
	{
		return false;
	}

	bool bFoundInterface = false;
	bool bFoundFunction = false;
	const TArray<TSharedPtr<FJsonValue>>* Types = nullptr;
	if (Root->TryGetArrayField(TEXT("types"), Types) && Types != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& TypeVal : *Types)
		{
			const TSharedPtr<FJsonObject>* TypeObj = nullptr;
			if (!TypeVal->TryGetObject(TypeObj) || TypeObj == nullptr) continue;
			FString Path;
			(*TypeObj)->TryGetStringField(TEXT("path"), Path);
			if (Path != TEXT("/Script/FinareTests.FinareTestInteractable")) continue;
			bFoundInterface = true;
			const TSharedPtr<FJsonObject>* Traits = nullptr;
			if ((*TypeObj)->TryGetObjectField(TEXT("traits"), Traits) && Traits != nullptr)
			{
				bool bIsInterface = false;
				(*Traits)->TryGetBoolField(TEXT("interface"), bIsInterface);
				TestTrue(TEXT("Exported trait interface=true"), bIsInterface);
			}
			const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
			if ((*TypeObj)->TryGetArrayField(TEXT("functions"), Functions) && Functions != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& FnVal : *Functions)
				{
					const TSharedPtr<FJsonObject>* FnObj = nullptr;
					if (!FnVal->TryGetObject(FnObj) || FnObj == nullptr) continue;
					FString FnName;
					(*FnObj)->TryGetStringField(TEXT("name"), FnName);
					if (FnName == TEXT("ComputeInteractionScore"))
					{
						bFoundFunction = true;
						const TSharedPtr<FJsonObject>* FnTraits = nullptr;
						bool bNativeInterfaceCall = false;
						if ((*FnObj)->TryGetObjectField(TEXT("traits"), FnTraits) && FnTraits != nullptr)
						{
							(*FnTraits)->TryGetBoolField(TEXT("nativeInterfaceCall"), bNativeInterfaceCall);
						}
						TestFalse(TEXT("BlueprintNativeEvent interface method is not marked nativeInterfaceCall"), bNativeInterfaceCall);
					}
				}
			}
		}
	}
	TestTrue(TEXT("Exported JSON contains FinareTestInteractable"), bFoundInterface);
	TestTrue(TEXT("Exported JSON contains ComputeInteractionScore"), bFoundFunction);
	return bFoundInterface && bFoundFunction;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareAsyncServiceSoftLoadAndCleanupTest,
	"Finare.Integration.AsyncService.SoftLoadAndFailureCleanup",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareAsyncServiceSoftLoadAndCleanupTest::RunTest(const FString& Parameters)
{
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false, TEXT("FinareAsyncTestWorld"));
	if (!TestNotNull(TEXT("Created transient test UWorld"), TestWorld))
	{
		return false;
	}
	ON_SCOPE_EXIT
	{
		TestWorld->DestroyWorld(false);
	};

	FFinareObjectRegistry Registry(TestWorld);
	FFinareAsyncService Service(*TestWorld, Registry, 0x4153594E43544553ull);
	constexpr uint64 OwnerInstance = 77;
	constexpr uint32 OwnerGeneration = 1;

	auto MakeRequest = [&](uint64 RequestId, EFinareAsyncOperationV5 Op, const FTCHARToUTF8* PayloadUtf8, float Duration)
	{
		FFinareAsyncRequestV5 Req;
		Req.AbiVersion = UE::Finare::AsyncService::AbiVersion;
		Req.StructSize = sizeof(FFinareAsyncRequestV5);
		Req.RequestId = RequestId;
		Req.OwnerInstanceId = OwnerInstance;
		Req.OwnerGeneration = OwnerGeneration;
		Req.Operation = Op;
		Req.DurationSeconds = Duration;
		if (PayloadUtf8 != nullptr)
		{
			Req.PayloadData = reinterpret_cast<const uint8*>(PayloadUtf8->Get());
			Req.PayloadLength = static_cast<uint32>(PayloadUtf8->Length());
		}
		return Req;
	};

	// 1. Valid already-loaded class soft path resolves immediately and retains owned resource.
	FTCHARToUTF8 ValidClassUtf8(TEXT("/Script/Engine.Actor"));
	TestTrue(TEXT("Submit valid LoadClass"), Service.Submit(MakeRequest(1, EFinareAsyncOperationV5::LoadClass, &ValidClassUtf8, 0.0f)));
	FFinareAsyncCompletionViewV5 View;
	TestTrue(TEXT("Poll LoadClass completion"), Service.Poll(OwnerInstance, OwnerGeneration, View));
	TestEqual(TEXT("One completion for valid LoadClass"), View.Count, 1u);
	if (View.Count == 1 && View.Completions != nullptr)
	{
		TestEqual(TEXT("LoadClass status is Succeeded"), View.Completions[0].Status, EFinareAsyncCompletionStatusV5::Succeeded);
		FFinareObjectHandleResult ResolveRes;
		UObject* Resolved = Registry.ResolveObject({View.Completions[0].ResultHandle}, ResolveRes);
		TestEqual(TEXT("Loaded handle resolves to AActor::StaticClass()"), Resolved, static_cast<UObject*>(AActor::StaticClass()));
	}
	TestEqual(TEXT("Owned resource count incremented"), Service.NumOwnedResources(), 1);

	// 2. Invalid soft object path fails cleanly with zero leaked pending requests.
	FTCHARToUTF8 InvalidPathUtf8(TEXT("invalid/path:::"));
	TestTrue(TEXT("Submit invalid LoadObject"), Service.Submit(MakeRequest(2, EFinareAsyncOperationV5::LoadObject, &InvalidPathUtf8, 0.0f)));
	TestTrue(TEXT("Poll invalid LoadObject completion"), Service.Poll(OwnerInstance, OwnerGeneration, View));
	TestEqual(TEXT("One completion for invalid LoadObject"), View.Count, 1u);
	if (View.Count == 1 && View.Completions != nullptr)
	{
		TestEqual(TEXT("Invalid path status is Failed"), View.Completions[0].Status, EFinareAsyncCompletionStatusV5::Failed);
	}
	TestEqual(TEXT("No pending requests after invalid load"), Service.NumPending(), 0);

	// 3. Pending Delay canceled by CancelOwner releases all owned resources and pending requests.
	TestTrue(TEXT("Submit pending Delay"), Service.Submit(MakeRequest(3, EFinareAsyncOperationV5::Delay, nullptr, 10.0f)));
	TestEqual(TEXT("One pending request before cancel"), Service.NumPending(), 1);
	const uint32 CanceledCount = Service.CancelOwner(OwnerInstance, OwnerGeneration);
	TestTrue(TEXT("CancelOwner canceled at least 1 request"), CanceledCount >= 1u);
	TestEqual(TEXT("Owned resources released by CancelOwner"), Service.NumOwnedResources(), 0);
	TestEqual(TEXT("Pending requests cleared by CancelOwner"), Service.NumPending(), 0);

	Service.Shutdown();
	TestEqual(TEXT("No pending requests after Shutdown"), Service.NumPending(), 0);
	TestEqual(TEXT("No owned resources after Shutdown"), Service.NumOwnedResources(), 0);
	return true;
}

#endif
