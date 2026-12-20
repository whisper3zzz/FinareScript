#include "Component/FinareComponentInternal.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformProperties.h"
#include "HAL/PlatformTime.h"
#include "Dom/JsonObject.h"
#include "EnhancedInputComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "FinareAsset.h"
#include "FinareAuthoringActivationScope.h"
#include "FinareBlueprint.h"
#include "FinareCoreClrHost.h"
#include "FinareDeclarationMaterializer.h"
#include "FinareNativeTransport.h"
#include "FinareObjectRegistry.h"
#include "FinareRuntimeDiagnostic.h"
#include "FinareWorldSubsystem.h"
#include "FinareWorldContext.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"
#include "UObject/StructOnScope.h"

bool UFinareComponent::GetRuntimeDebugContext(
	FFinareRuntimeDebugContext& OutContext) const
{
	const UWorld* World = GetWorld();
	const UFinareWorldSubsystem* Host =
		World != nullptr ? World->GetSubsystem<UFinareWorldSubsystem>() : nullptr;
	if (Host == nullptr || (ManagedScriptInstanceId == 0 && !LastRuntimeDiagnostic.IsValid()))
	{
		return false;
	}
	OutContext = {};
	OutContext.WorldHostId = ManagedScriptInstanceId != 0
		                         ? Host->GetWorldHostId()
		                         : LastRuntimeDiagnostic.WorldHostId;
	OutContext.WorldName = World->GetName();
	OutContext.WorldType = UE::Finare::Component::Private::DescribeWorldType(
		World->WorldType);
	OutContext.InstanceId = ManagedScriptInstanceId != 0
		                        ? ManagedScriptInstanceId
		                        : LastRuntimeDiagnostic.InstanceId;
	OutContext.Generation = ManagedScriptInstanceId != 0
		                        ? FCString::Atoi(*ActiveGeneration)
		                        : LastRuntimeDiagnostic.Generation;
	OutContext.HostHandle = ManagedHostHandle != 0
		                        ? ManagedHostHandle
		                        : LastRuntimeDiagnostic.HostHandle;
	OutContext.TargetHandle = ManagedTargetHandle != 0
		                          ? ManagedTargetHandle
		                          : LastRuntimeDiagnostic.TargetHandle;
	OutContext.AssemblyPath = ActiveResolvedAssemblyPath.IsEmpty()
		                          ? LastRuntimeDiagnostic.AssemblyPath
		                          : ActiveResolvedAssemblyPath;
	OutContext.TypeName = ActiveResolvedTypeName.IsEmpty()
		                      ? LastRuntimeDiagnostic.TypeName
		                      : ActiveResolvedTypeName;
	OutContext.bRunning = bScriptRunning;
	OutContext.bPausedAtFrameBoundary = bDebugPausedAtFrameBoundary;
	OutContext.bSemanticDebugEnabled = bSemanticDebugEnabled;
	OutContext.bSemanticDebugActive = bSemanticDebugTickActive;
	OutContext.bSemanticDebugPaused = bSemanticDebugPaused;
	OutContext.SemanticDebugStateJson = SemanticDebugStateJson;
	OutContext.LastDiagnostic = LastRuntimeDiagnostic;
	return OutContext.IsValid();
}

bool UFinareComponent::PauseAtDebugFrameBoundary()
{
	if (!bScriptRunning)
	{
		return false;
	}
	bDebugPausedAtFrameBoundary = true;
	bDebugStepFrameRequested = false;
	SetComponentTickEnabled(true);
	return true;
}

bool UFinareComponent::ContinueFromDebugFrameBoundary()
{
	if (!bScriptRunning || !bDebugPausedAtFrameBoundary)
	{
		return false;
	}
	bDebugPausedAtFrameBoundary = false;
	bDebugStepFrameRequested = false;
	SetComponentTickEnabled(bTickAutomatically || bReloadRequested);
	return true;
}

bool UFinareComponent::StepOneDebugFrame()
{
	if (!bScriptRunning || !bDebugPausedAtFrameBoundary)
	{
		return false;
	}
	bDebugStepFrameRequested = true;
	SetComponentTickEnabled(true);
	return true;
}

bool UFinareComponent::SetGameplayProfilerEnabled(
	bool bEnabled,
	FString& OutError)
{
	check(IsInGameThread());
	if (!bScriptRunning || ManagedScriptInstanceId == 0)
	{
		OutError = TEXT("A live managed script is required before profiling.");
		return false;
	}
	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr || !Host->SetManagedScriptProfilerEnabled(
		ManagedScriptInstanceId,
		bEnabled,
		OutError))
	{
		if (Host == nullptr)
		{
			OutError = TEXT("The Finare World host is unavailable during profiler control.");
		}
		return false;
	}
	bGameplayProfilerEnabled = bEnabled;
	LastGameplayProfileTrace.Reset();
	OutError.Reset();
	return true;
}

bool UFinareComponent::CaptureGameplayProfileTrace(
	FString& OutJson,
	FString& OutError)
{
	check(IsInGameThread());
	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (!bScriptRunning || ManagedScriptInstanceId == 0 || Host == nullptr ||
		!Host->GetManagedScriptProfilerTrace(
			ManagedScriptInstanceId,
			OutJson,
			OutError))
	{
		if (!bScriptRunning || ManagedScriptInstanceId == 0)
		{
			OutError = TEXT("A live managed script is required before profile capture.");
		}
		else if (Host == nullptr)
		{
			OutError = TEXT("The Finare World host is unavailable during profile capture.");
		}
		OutJson.Reset();
		return false;
	}
	LastGameplayProfileTrace = OutJson;
	OutError.Reset();
	return true;
}

bool UFinareComponent::ConfigureSemanticDebug(
	const FString& ConfigurationJson,
	FString& OutError)
{
	check(IsInGameThread());
	if (!bScriptRunning || ManagedScriptInstanceId == 0)
	{
		OutError = TEXT("A live managed script is required before semantic debug attach.");
		return false;
	}
	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr || !Host->ConfigureManagedScriptDebug(
		ManagedScriptInstanceId,
		ConfigurationJson,
		OutError))
	{
		if (Host == nullptr)
		{
			OutError = TEXT("The Finare World host is unavailable during debug attach.");
		}
		return false;
	}
	bSemanticDebugEnabled = true;
	bSemanticDebugTickActive = false;
	bSemanticDebugPaused = false;
	SemanticDebugStateJson.Reset();
	bDebugPausedAtFrameBoundary = false;
	bDebugStepFrameRequested = false;
	SetComponentTickEnabled(true);
	OutError.Reset();
	return true;
}

bool UFinareComponent::ControlSemanticDebug(
	EFinareSemanticDebugControl Control,
	const FString& PauseId,
	FString& OutError)
{
	check(IsInGameThread());
	if (!bScriptRunning || !bSemanticDebugEnabled || ManagedScriptInstanceId == 0)
	{
		OutError = TEXT("The component has no attached live semantic debug session.");
		return false;
	}
	if (Control != EFinareSemanticDebugControl::Pause && PauseId.IsEmpty())
	{
		OutError = TEXT("Continue and step commands require the exact current pause ID.");
		return false;
	}
	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr || !Host->ControlManagedScriptDebug(
		ManagedScriptInstanceId,
		static_cast<int32>(Control),
		PauseId,
		OutError))
	{
		if (Host == nullptr)
		{
			OutError = TEXT("The Finare World host is unavailable during debug control.");
		}
		return false;
	}
	if (Control != EFinareSemanticDebugControl::Pause)
	{
		bSemanticDebugPaused = false;
	}
	SetComponentTickEnabled(true);
	OutError.Reset();
	return true;
}

bool UFinareComponent::DisableSemanticDebug(FString& OutError)
{
	check(IsInGameThread());
	return DisableSemanticDebugAndDrain(OutError);
}

bool UFinareComponent::RefreshSemanticDebugState(
	FString& OutError,
	bool& bOutFaulted)
{
	check(IsInGameThread());
	bOutFaulted = false;
	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	FString Json;
	if (Host == nullptr || !Host->GetManagedScriptDebugState(
		ManagedScriptInstanceId,
		Json,
		OutError))
	{
		if (Host == nullptr)
		{
			OutError = TEXT("The Finare World host is unavailable during debug polling.");
		}
		return false;
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	FString Schema;
	FString State;
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() ||
		!Root->TryGetStringField(TEXT("schemaVersion"), Schema) ||
		Schema != TEXT("unifiedscript.debug-session/v0.2") ||
		!Root->TryGetStringField(TEXT("state"), State))
	{
		OutError = TEXT("The managed live World debugger returned invalid state JSON.");
		return false;
	}

	SemanticDebugStateJson = MoveTemp(Json);
	if (State == TEXT("running"))
	{
		bSemanticDebugTickActive = true;
		bSemanticDebugPaused = false;
	}
	else if (State == TEXT("paused"))
	{
		bSemanticDebugTickActive = true;
		bSemanticDebugPaused = true;
	}
	else if (State == TEXT("completed"))
	{
		bSemanticDebugTickActive = false;
		bSemanticDebugPaused = false;
		FString RuntimeDiagnostic;
		if (Root->TryGetStringField(TEXT("runtimeDiagnostic"), RuntimeDiagnostic) &&
			!RuntimeDiagnostic.IsEmpty())
		{
			SetScriptFailure(MoveTemp(RuntimeDiagnostic));
			bOutFaulted = true;
		}
		else
		{
			const TSharedPtr<FJsonObject>* Result = nullptr;
			const TSharedPtr<FJsonObject>* Fault = nullptr;
			FString Outcome;
			FString Message;
			if (Root->TryGetObjectField(TEXT("result"), Result) && Result != nullptr &&
				(*Result)->TryGetStringField(TEXT("outcome"), Outcome) &&
				Outcome == TEXT("faulted") &&
				(*Result)->TryGetObjectField(TEXT("fault"), Fault) && Fault != nullptr &&
				(*Fault)->TryGetStringField(TEXT("message"), Message))
			{
				SetScriptFailure(FString::Printf(
					TEXT("Live semantic debug execution failed: %s"),
					*Message));
				bOutFaulted = true;
			}
		}
	}
	else
	{
		OutError = FString::Printf(
			TEXT("The managed live World debugger returned unsupported state '%s'."),
			*State);
		return false;
	}
	OutError.Reset();
	return true;
}

bool UFinareComponent::DisableSemanticDebugAndDrain(FString& OutError)
{
	check(IsInGameThread());
	if ((!bSemanticDebugEnabled && !bSemanticDebugTickActive) ||
		ManagedScriptInstanceId == 0)
	{
		bSemanticDebugEnabled = false;
		bSemanticDebugTickActive = false;
		bSemanticDebugPaused = false;
		OutError.Reset();
		return true;
	}

	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr || !Host->DisableManagedScriptDebug(
		ManagedScriptInstanceId,
		OutError))
	{
		if (Host == nullptr)
		{
			OutError = TEXT("The Finare World host is unavailable during debug detach.");
		}
		return false;
	}

	const double Deadline = FPlatformTime::Seconds() + 2.0;
	for (;;)
	{
		Host->PumpManagedBridgeCalls();
		bool bActive = false;
		if (!Host->IsManagedScriptDebugActive(
			ManagedScriptInstanceId,
			bActive,
			OutError))
		{
			return false;
		}
		if (!bActive)
		{
			break;
		}
		if (FPlatformTime::Seconds() >= Deadline)
		{
			OutError = TEXT(
				"Timed out draining the live semantic debug execution before lifecycle mutation.");
			return false;
		}
		FPlatformProcess::SleepNoStats(0.0f);
	}

	bSemanticDebugEnabled = false;
	bSemanticDebugTickActive = false;
	bSemanticDebugPaused = false;
	SemanticDebugStateJson.Reset();
	SetComponentTickEnabled(
		bTickAutomatically || bReloadRequested || bDebugPausedAtFrameBoundary);
	OutError.Reset();
	return true;
}

void UFinareComponent::RequestReload()
{
	bReloadRequested = true;
	if (bScriptRunning)
	{
		SetComponentTickEnabled(true);
	}
}

bool UFinareComponent::RefreshScriptState()
{
	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	FString Error;
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		Error,
		!IsTemplate()))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	FInstancedPropertyBag Candidate;
	TArray<FGuid> CandidateOverrideIds;
	FFinareStateMigrationReport CandidateMigration;
	FString CandidateAssetPath;
	if (!BuildScriptState(
		ResolvedAsset,
		ScriptState,
		GetEffectiveScriptStateOverrideIds(),
		Candidate,
		CandidateOverrideIds,
		CandidateMigration,
		CandidateAssetPath,
		Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	ScriptState = MoveTemp(Candidate);
	ScriptStateOverrideIds = MoveTemp(CandidateOverrideIds);
	bScriptStateOverrideBaselineInitialized = true;
	ActiveDeclarationAssetPath = MoveTemp(CandidateAssetPath);
	ApplyStateMigrationDiagnostics(CandidateMigration);
	LastScriptError.Reset();
	return true;
}

bool UFinareComponent::RefreshScriptStateWithTransaction(
	const FString& PublicationTransactionJson)
{
	check(IsInGameThread());
	if (PublicationTransactionJson.IsEmpty())
	{
		return RefreshScriptState();
	}

	const int32 Generation = FCString::Atoi(*ActiveGeneration);
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString Error;
	if (!Transaction.Initialize(PublicationTransactionJson, Generation, Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	double PhaseStart = FPlatformTime::Seconds();
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		Error,
		!IsTemplate()))
	{
		Transaction.AddPhase(
			TEXT("configurationResolution"),
			TEXT("failed"),
			PhaseStart,
			Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"), Generation, Generation, nullptr, false, Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("configurationResolution"),
		TEXT("succeeded"),
		PhaseStart,
		TEXT("Resolved the stopped/editor instance Script Asset and declaration paths."));

	FInstancedPropertyBag Candidate;
	TArray<FGuid> CandidateOverrideIds;
	FFinareStateMigrationReport CandidateMigration;
	FString CandidateAssetPath;
	PhaseStart = FPlatformTime::Seconds();
	if (!BuildScriptState(
		ResolvedAsset,
		ScriptState,
		GetEffectiveScriptStateOverrideIds(),
		Candidate,
		CandidateOverrideIds,
		CandidateMigration,
		CandidateAssetPath,
		Error))
	{
		Transaction.AddPhase(TEXT("stateMigration"), TEXT("failed"), PhaseStart, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"), Generation, Generation, nullptr, false, Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("stateMigration"),
		TEXT("succeeded"),
		PhaseStart,
		FString::Printf(
			TEXT("Prepared %d state value(s), preserving %d override(s)."),
			Candidate.GetNumPropertiesInBag(),
			CandidateOverrideIds.Num()));

	if (Transaction.IsAuthoringPublication() && CandidateMigration.DroppedOverrideCount > 0)
	{
		Error = FString::Printf(
			TEXT(
				"Restart required: this edit would discard %d explicit instance state override(s). The stopped/editor instance state was left unchanged."),
			CandidateMigration.DroppedOverrideCount);
		Transaction.AddPhase(
			TEXT("schemaCompatibility"),
			TEXT("restartRequired"),
			0.0,
			Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("restartRequired"), Generation, Generation, nullptr, false, Error);
		LastScriptError = Error;
		LastRuntimeDiagnostic = {};
		return false;
	}

	Transaction.AddPhase(
		TEXT("schemaCompatibility"),
		TEXT("succeeded"),
		0.0,
		TEXT("The authoring edit preserves every explicit stopped/editor instance state override."));
	ScriptState = MoveTemp(Candidate);
	ScriptStateOverrideIds = MoveTemp(CandidateOverrideIds);
	bScriptStateOverrideBaselineInitialized = true;
	ActiveDeclarationAssetPath = MoveTemp(CandidateAssetPath);
	ApplyStateMigrationDiagnostics(CandidateMigration);
	Transaction.AddPhase(
		TEXT("stateCommit"),
		TEXT("succeeded"),
		0.0,
		TEXT("Committed the compatible declaration state without starting a managed generation."));
	LastReloadTransaction = Transaction.Finish(
		TEXT("committed"), Generation, Generation, nullptr, false);
	LastScriptError.Reset();
	LastRuntimeDiagnostic = {};
	return true;
}

int32 UFinareComponent::GetScriptStateInt32(
	const FString& Name,
	int32 Fallback) const
{
	const auto Result = ScriptState.GetValueInt32(FName(Name));
	return Result.IsValid() ? Result.GetValue() : Fallback;
}

bool UFinareComponent::SetScriptStateInt32(
	const FString& Name,
	int32 Value)
{
	if (Name.IsEmpty())
	{
		return false;
	}

	const FPropertyBagPropertyDesc* Desc =
		ScriptState.FindPropertyDescByName(FName(Name));
	if (Desc == nullptr ||
		ScriptState.SetValueInt32(Desc->Name, Value) != EPropertyBagResult::Success)
	{
		return false;
	}

	MarkScriptStateOverridden(Desc->ID);
	return true;
}

void UFinareComponent::CopyScriptStateOverrideMetadata(
	const UFinareComponent& Source)
{
	if (this == &Source)
	{
		return;
	}
	ScriptStateOverrideIds = Source.ScriptStateOverrideIds;
	bScriptStateOverrideBaselineInitialized =
		Source.bScriptStateOverrideBaselineInitialized;
	MaterializedStateOverrideCount = ScriptStateOverrideIds.Num();
}

void UFinareComponent::GetScriptStateOverrideMetadata(
	TArray<FGuid>& OutOverrideIds,
	bool& bOutBaselineInitialized) const
{
	OutOverrideIds = ScriptStateOverrideIds;
	bOutBaselineInitialized = bScriptStateOverrideBaselineInitialized;
}

void UFinareComponent::SetScriptStateOverrideMetadata(
	TConstArrayView<FGuid> OverrideIds,
	bool bBaselineInitialized)
{
	ScriptStateOverrideIds = OverrideIds;
	bScriptStateOverrideBaselineInitialized = bBaselineInitialized;
	MaterializedStateOverrideCount = ScriptStateOverrideIds.Num();
}

bool UFinareComponent::IsScriptStateOverridden(const FString& Name) const
{
	const FPropertyBagPropertyDesc* Desc =
		ScriptState.FindPropertyDescByName(FName(Name));
	return Desc != nullptr && GetEffectiveScriptStateOverrideIds().Contains(Desc->ID);
}

bool UFinareComponent::ResetScriptStateOverride(const FString& Name)
{
	const FPropertyBagPropertyDesc* Desc =
		ScriptState.FindPropertyDescByName(FName(Name));
	if (Desc == nullptr)
	{
		SetScriptFailure(FString::Printf(
			TEXT("Script State does not contain '%s'."),
			*Name));
		return false;
	}

	const TArray<FGuid> PreviousOverrideIds = ScriptStateOverrideIds;
	const bool bPreviousOverrideBaselineInitialized =
		bScriptStateOverrideBaselineInitialized;
	ScriptStateOverrideIds = GetEffectiveScriptStateOverrideIds();
	bScriptStateOverrideBaselineInitialized = true;
	ScriptStateOverrideIds.Remove(Desc->ID);
	if (RefreshScriptState())
	{
		return true;
	}

	ScriptStateOverrideIds = PreviousOverrideIds;
	bScriptStateOverrideBaselineInitialized =
		bPreviousOverrideBaselineInitialized;
	return false;
}

bool UFinareComponent::ResetAllScriptStateOverrides()
{
	const TArray<FGuid> PreviousOverrideIds = ScriptStateOverrideIds;
	const bool bPreviousOverrideBaselineInitialized =
		bScriptStateOverrideBaselineInitialized;
	ScriptStateOverrideIds.Reset();
	bScriptStateOverrideBaselineInitialized = true;
	if (RefreshScriptState())
	{
		return true;
	}

	ScriptStateOverrideIds = PreviousOverrideIds;
	bScriptStateOverrideBaselineInitialized =
		bPreviousOverrideBaselineInitialized;
	return false;
}

UObject* UFinareComponent::GetNativeReceiver() const
{
	if (bNativeReceiverExplicit)
	{
		return NativeReceiver.Get();
	}
	const UFinareAsset* ConfiguredAsset = ScriptAsset.Get();
	if (ConfiguredAsset == nullptr && !ScriptAssetPath.IsEmpty())
	{
		const FSoftObjectPath AssetReference(ScriptAssetPath);
		ConfiguredAsset = Cast<UFinareAsset>(
			AssetReference.IsValid() ? AssetReference.TryLoad() : nullptr);
	}
	if (ConfiguredAsset != nullptr &&
		ConfiguredAsset->ScriptClassKind == EFinareClassKind::Actor &&
		GetOwner() != nullptr)
	{
		// Actor carriers are an execution detail.  The generated Actor itself is
		// the native receiver and therefore owns its lifecycle/Blueprint route.
		return GetOwner();
	}
	return const_cast<UFinareComponent*>(this);
}

