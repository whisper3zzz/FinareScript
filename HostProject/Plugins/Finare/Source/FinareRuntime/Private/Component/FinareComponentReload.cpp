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

bool UFinareComponent::PreflightScriptReloadWithTransaction(
	const FString& PublicationTransactionJson,
	FString& OutPreflightTransactionJson) const
{
	check(IsInGameThread());
	OutPreflightTransactionJson.Reset();

	const int32 FromGeneration = FCString::Atoi(*ActiveGeneration);
	const int32 CandidateGeneration = bScriptRunning
		                                  ? FMath::Max(1, FromGeneration + 1)
		                                  : FromGeneration;
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString Error;
	if (!Transaction.Initialize(
		PublicationTransactionJson,
		FromGeneration,
		Error))
	{
		UE::Finare::Component::Private::FReloadTransactionBuilder Failure;
		FString Ignored;
		Failure.Initialize(FString(), FromGeneration, Ignored);
		Failure.AddPhase(
			TEXT("batchPreflight"),
			TEXT("failed"),
			0.0,
			Error);
		OutPreflightTransactionJson = Failure.Finish(
			TEXT("failed"),
			CandidateGeneration,
			FromGeneration,
			nullptr,
			bSemanticDebugTickActive,
			Error);
		return false;
	}

	const UFinareWorldSubsystem* Host = bScriptRunning && GetWorld() != nullptr
		                                    ? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
		                                    : nullptr;
	const auto Reject = [&Transaction,
			&OutPreflightTransactionJson,
			CandidateGeneration,
			FromGeneration,
			Host,
			this](
		const FString& FailureState,
		const FString& FailureMessage)
	{
		Transaction.AddPhase(
			TEXT("batchPreflight"),
			FailureState,
			0.0,
			FailureMessage);
		const bool bRestartRequired = FailureState == TEXT("restartRequired");
		OutPreflightTransactionJson = Transaction.Finish(
			bRestartRequired ? TEXT("restartRequired") : TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			bSemanticDebugTickActive,
			FailureMessage);
		return false;
	};

	if (bScriptRunning && Host == nullptr)
	{
		return Reject(
			TEXT("failed"),
			TEXT("The Finare World host is unavailable during reload preflight."));
	}

	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		Error))
	{
		return Reject(TEXT("failed"), Error);
	}

	if (bScriptRunning)
	{
		const FName CandidateOwnershipKey = LifecycleOwnershipKey.IsNone()
			                                    ? ActiveLifecycleOwnershipKey
			                                    : LifecycleOwnershipKey;
		if (ActiveLifecycleOwnershipKey.IsNone() ||
			CandidateOwnershipKey != ActiveLifecycleOwnershipKey)
		{
			Error = FString::Printf(
				TEXT(
					"Reload cannot change lifecycle ownership from '%s' to '%s'; stop the active runtime before changing coexistence routes."),
				*ActiveLifecycleOwnershipKey.ToString(),
				*CandidateOwnershipKey.ToString());
			return Reject(TEXT("restartRequired"), Error);
		}
		if (!IFileManager::Get().FileExists(*ResolvedAssemblyPath))
		{
			Error = FString::Printf(
				TEXT("The managed script assembly does not exist: '%s'."),
				*ResolvedAssemblyPath);
			return Reject(TEXT("failed"), Error);
		}
	}

	FInstancedPropertyBag CandidateScriptState;
	TArray<FGuid> CandidateOverrideIds;
	FFinareStateMigrationReport CandidateMigration;
	FString CandidateDeclarationAssetPath;
	if (!BuildScriptState(
		ResolvedAsset,
		ScriptState,
		GetEffectiveScriptStateOverrideIds(),
		CandidateScriptState,
		CandidateOverrideIds,
		CandidateMigration,
		CandidateDeclarationAssetPath,
		Error))
	{
		return Reject(TEXT("failed"), Error);
	}

	if (Transaction.IsAuthoringPublication() &&
		CandidateMigration.DroppedOverrideCount > 0)
	{
		Error = FString::Printf(
			TEXT(
				"Restart required: this edit would discard %d explicit instance state override(s). No matching instance was reloaded."),
			CandidateMigration.DroppedOverrideCount);
		return Reject(TEXT("restartRequired"), Error);
	}

	Transaction.AddPhase(
		TEXT("batchPreflight"),
		TEXT("succeeded"),
		0.0,
		FString::Printf(
			TEXT(
				"Validated the %s instance candidate and preserved %d explicit state override(s) before the batch reload barrier."),
			bScriptRunning ? TEXT("running") : TEXT("stopped/editor"),
			CandidateOverrideIds.Num()));
	OutPreflightTransactionJson = Transaction.Finish(
		TEXT("preflightPassed"),
		CandidateGeneration,
		FromGeneration,
		Host,
		bSemanticDebugTickActive);
	return true;
}

bool UFinareComponent::ReloadScriptWithTransaction(
	const FString& PublicationTransactionJson)
{
	check(IsInGameThread());
	if (!bScriptRunning)
	{
		return StartScript();
	}

	const int32 FromGeneration = FCString::Atoi(*ActiveGeneration);
	const int32 CandidateGeneration = FMath::Max(1, FromGeneration + 1);
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString TransactionError;
	if (!Transaction.Initialize(
		PublicationTransactionJson,
		FromGeneration,
		TransactionError))
	{
		UE::Finare::Component::Private::FReloadTransactionBuilder Failure;
		FString Ignored;
		Failure.Initialize(FString(), FromGeneration, Ignored);
		Failure.AddPhase(
			TEXT("publicationProvenance"),
			TEXT("failed"),
			0.0,
			TransactionError);
		LastReloadTransaction = Failure.Finish(
			TEXT("failed"),
			CandidateGeneration,
			FromGeneration,
			nullptr,
			bSemanticDebugTickActive,
			TransactionError);
		SetScriptFailure(MoveTemp(TransactionError));
		return false;
	}

	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr)
	{
		FString Error = TEXT("The Finare World host is unavailable during Reload.");
		Transaction.AddPhase(TEXT("worldValidation"), TEXT("failed"), 0.0, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("failed"),
			CandidateGeneration,
			FromGeneration,
			nullptr,
			bSemanticDebugTickActive,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	double PhaseStart = FPlatformTime::Seconds();
	bDebugPausedAtFrameBoundary = false;
	bDebugStepFrameRequested = false;
	FString DebugDrainError;
	if (!DisableSemanticDebugAndDrain(DebugDrainError))
	{
		Transaction.AddPhase(
			TEXT("debugDrain"),
			TEXT("failed"),
			PhaseStart,
			DebugDrainError);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			bSemanticDebugTickActive,
			DebugDrainError);
		SetScriptFailure(MoveTemp(DebugDrainError));
		return false;
	}
	Transaction.AddPhase(
		TEXT("debugDrain"),
		TEXT("succeeded"),
		PhaseStart,
		TEXT("Cleared frame-boundary state, disabled semantic execution, and drained its worker before reload."));

	FString Error;
	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	PhaseStart = FPlatformTime::Seconds();
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		Error))
	{
		Transaction.AddPhase(
			TEXT("configurationResolution"), TEXT("failed"), PhaseStart, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("configurationResolution"),
		TEXT("succeeded"),
		PhaseStart,
		TEXT("Resolved the Script Asset assembly, type, and declaration paths."));
	const FName CandidateOwnershipKey = LifecycleOwnershipKey.IsNone()
		                                    ? ActiveLifecycleOwnershipKey
		                                    : LifecycleOwnershipKey;
	if (ActiveLifecycleOwnershipKey.IsNone() ||
		CandidateOwnershipKey != ActiveLifecycleOwnershipKey)
	{
		Error = FString::Printf(
			TEXT(
				"Reload cannot change lifecycle ownership from '%s' to '%s'; stop the active runtime before changing coexistence routes."),
			*ActiveLifecycleOwnershipKey.ToString(),
			*CandidateOwnershipKey.ToString());
		Transaction.AddPhase(
			TEXT("ownershipValidation"), TEXT("failed"), 0.0, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("ownershipValidation"),
		TEXT("succeeded"),
		0.0,
		TEXT("Retained the active World lifecycle claim across the candidate generation."));
	if (!IFileManager::Get().FileExists(*ResolvedAssemblyPath))
	{
		Error = FString::Printf(
			TEXT("The managed script assembly does not exist: '%s'."),
			*ResolvedAssemblyPath);
		Transaction.AddPhase(
			TEXT("artifactValidation"), TEXT("failed"), 0.0, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("artifactValidation"),
		TEXT("succeeded"),
		0.0,
		TEXT("Validated that the published managed assembly is readable."));

	FInstancedPropertyBag CandidateScriptState;
	TArray<FGuid> CandidateOverrideIds;
	FFinareStateMigrationReport CandidateMigration;
	FString CandidateDeclarationAssetPath;
	PhaseStart = FPlatformTime::Seconds();
	if (!BuildScriptState(
		ResolvedAsset,
		ScriptState,
		GetEffectiveScriptStateOverrideIds(),
		CandidateScriptState,
		CandidateOverrideIds,
		CandidateMigration,
		CandidateDeclarationAssetPath,
		Error))
	{
		Transaction.AddPhase(
			TEXT("stateMigration"), TEXT("failed"), PhaseStart, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("stateMigration"),
		TEXT("succeeded"),
		PhaseStart,
		FString::Printf(
			TEXT("Prepared %d state value(s), preserving %d override(s)."),
			CandidateScriptState.GetNumPropertiesInBag(),
			CandidateOverrideIds.Num()));

	if (Transaction.IsAuthoringPublication())
	{
		if (CandidateMigration.DroppedOverrideCount > 0)
		{
			Error = FString::Printf(
				TEXT(
					"Restart required: this edit would discard %d explicit instance state override(s). The active generation and its state were left unchanged."),
				CandidateMigration.DroppedOverrideCount);
			Transaction.AddPhase(
				TEXT("schemaCompatibility"),
				TEXT("restartRequired"),
				0.0,
				Error);
			LastReloadTransaction = Transaction.Finish(
				TEXT("restartRequired"),
				CandidateGeneration,
				FromGeneration,
				Host,
				false,
				Error);
			LastScriptError = Error;
			LastRuntimeDiagnostic = {};
			return false;
		}
		Transaction.AddPhase(
			TEXT("schemaCompatibility"),
			TEXT("succeeded"),
			0.0,
			TEXT(
				"The authoring edit preserves every explicit instance state override and can swap generations transactionally."));
	}

	FInstancedPropertyBag PreviousScriptState = ScriptState;
	TArray<FGuid> PreviousOverrideIds = ScriptStateOverrideIds;
	const bool bPreviousOverrideBaselineInitialized =
		bScriptStateOverrideBaselineInitialized;
	const int32 PreviousOverrideCount = MaterializedStateOverrideCount;
	ScriptState = MoveTemp(CandidateScriptState);
	ScriptStateOverrideIds = MoveTemp(CandidateOverrideIds);
	bScriptStateOverrideBaselineInitialized = true;
	int32 Generation = 0;
	const bool bManagedReloaded = Host->ReloadManagedScript(
		ManagedScriptInstanceId,
		ResolvedAssemblyPath,
		ResolvedTypeName,
		Generation,
		Error);
	FString ManagedTransactionJson;
	FString ManagedTransactionError;
	if (Host->GetManagedScriptReloadState(
		ManagedScriptInstanceId,
		ManagedTransactionJson,
		ManagedTransactionError))
	{
		Transaction.AppendManagedPhases(ManagedTransactionJson);
	}
	else
	{
		Transaction.AddPhase(
			TEXT("managedTransactionRead"),
			TEXT("failed"),
			0.0,
			ManagedTransactionError);
	}
	if (!bManagedReloaded)
	{
		ScriptState = MoveTemp(PreviousScriptState);
		ScriptStateOverrideIds = MoveTemp(PreviousOverrideIds);
		bScriptStateOverrideBaselineInitialized =
			bPreviousOverrideBaselineInitialized;
		MaterializedStateOverrideCount = PreviousOverrideCount;
		Transaction.AddPhase(
			TEXT("stateRollback"),
			TEXT("restored"),
			0.0,
			TEXT("Restored the previous property bag and explicit override identities."));
		PhaseStart = FPlatformTime::Seconds();
		const int32 RetiredLoadContextsAlive =
			FFinareCoreClrHost::Get().CollectRetiredManagedLoadContexts();
		Transaction.AddPhase(
			TEXT("oldContextCollection"),
			RetiredLoadContextsAlive == 0 ? TEXT("succeeded") : TEXT("retained"),
			PhaseStart,
			FString::Printf(
				TEXT("Collected rejected candidate contexts; %d retired context(s) remain alive."),
				RetiredLoadContextsAlive));
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			CandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error,
			RetiredLoadContextsAlive);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	ActiveGeneration = FString::FromInt(Generation);
	ActiveScriptAsset = ResolvedAsset;
	ActiveScriptAssetPath = ResolvedAsset != nullptr
		                        ? ResolvedAsset->GetPathName()
		                        : FString();
	ActiveDeclarationAssetPath = MoveTemp(CandidateDeclarationAssetPath);
	ApplyStateMigrationDiagnostics(CandidateMigration);
	ActiveResolvedAssemblyPath = MoveTemp(ResolvedAssemblyPath);
	ActiveResolvedTypeName = MoveTemp(ResolvedTypeName);
	Transaction.AddPhase(
		TEXT("stateCommit"),
		TEXT("succeeded"),
		0.0,
		TEXT("Committed the migrated property bag after the managed generation swap."));
	PhaseStart = FPlatformTime::Seconds();
	const int32 RetiredLoadContextsAlive =
		FFinareCoreClrHost::Get().CollectRetiredManagedLoadContexts();
	Transaction.AddPhase(
		TEXT("oldContextCollection"),
		RetiredLoadContextsAlive == 0 ? TEXT("succeeded") : TEXT("retained"),
		PhaseStart,
		FString::Printf(
			TEXT("Forced collectible-context reclamation; %d retired context(s) remain alive."),
			RetiredLoadContextsAlive));
	LastReloadTransaction = Transaction.Finish(
		TEXT("committed"),
		CandidateGeneration,
		Generation,
		Host,
		false,
		FString(),
		RetiredLoadContextsAlive);
	LastScriptError.Reset();
	LastRuntimeDiagnostic = {};
	return true;
}

bool UFinareComponent::PrepareScriptReloadWithTransaction(
	const FString& PreflightTransactionJson)
{
	check(IsInGameThread());
	if (PreparedScriptReload.IsValid())
	{
		SetScriptFailure(TEXT("A Script Class reload candidate is already prepared."));
		return false;
	}

	const int32 FromGeneration = FCString::Atoi(*ActiveGeneration);
	const int32 ExpectedCandidateGeneration = bScriptRunning
		                                          ? FMath::Max(1, FromGeneration + 1)
		                                          : FromGeneration;
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString Error;
	if (!Transaction.Initialize(PreflightTransactionJson, FromGeneration, Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	UFinareWorldSubsystem* Host = bScriptRunning && GetWorld() != nullptr
		                              ? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
		                              : nullptr;
	if (bScriptRunning && Host == nullptr)
	{
		Error = TEXT("The Finare World host is unavailable during reload prepare.");
		Transaction.AddPhase(TEXT("batchPrepare"), TEXT("failed"), 0.0, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			ExpectedCandidateGeneration,
			FromGeneration,
			nullptr,
			bSemanticDebugTickActive,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	if (bScriptRunning)
	{
		const double DebugDrainStarted = FPlatformTime::Seconds();
		bDebugPausedAtFrameBoundary = false;
		bDebugStepFrameRequested = false;
		if (!DisableSemanticDebugAndDrain(Error))
		{
			Transaction.AddPhase(
				TEXT("debugDrain"), TEXT("failed"), DebugDrainStarted, Error);
			LastReloadTransaction = Transaction.Finish(
				TEXT("rolledBack"),
				ExpectedCandidateGeneration,
				FromGeneration,
				Host,
				bSemanticDebugTickActive,
				Error);
			SetScriptFailure(MoveTemp(Error));
			return false;
		}
		Transaction.AddPhase(
			TEXT("debugDrain"),
			TEXT("succeeded"),
			DebugDrainStarted,
			TEXT("Disabled semantic execution before preparing the retained-generation swap."));
	}

	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	double PhaseStarted = FPlatformTime::Seconds();
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		Error))
	{
		Transaction.AddPhase(
			TEXT("configurationResolution"), TEXT("failed"), PhaseStarted, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			ExpectedCandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("configurationResolution"),
		TEXT("succeeded"),
		PhaseStarted,
		TEXT("Resolved the prepared Script Asset assembly, type, and declaration paths."));

	if (bScriptRunning)
	{
		const FName CandidateOwnershipKey = LifecycleOwnershipKey.IsNone()
			                                    ? ActiveLifecycleOwnershipKey
			                                    : LifecycleOwnershipKey;
		if (ActiveLifecycleOwnershipKey.IsNone() ||
			CandidateOwnershipKey != ActiveLifecycleOwnershipKey)
		{
			Error = FString::Printf(
				TEXT(
					"Reload cannot change lifecycle ownership from '%s' to '%s'; stop the active runtime before changing coexistence routes."),
				*ActiveLifecycleOwnershipKey.ToString(),
				*CandidateOwnershipKey.ToString());
			Transaction.AddPhase(
				TEXT("ownershipValidation"), TEXT("failed"), 0.0, Error);
			LastReloadTransaction = Transaction.Finish(
				TEXT("restartRequired"),
				ExpectedCandidateGeneration,
				FromGeneration,
				Host,
				false,
				Error);
			LastScriptError = Error;
			LastRuntimeDiagnostic = {};
			return false;
		}
		if (!IFileManager::Get().FileExists(*ResolvedAssemblyPath))
		{
			Error = FString::Printf(
				TEXT("The managed script assembly does not exist: '%s'."),
				*ResolvedAssemblyPath);
			Transaction.AddPhase(
				TEXT("artifactValidation"), TEXT("failed"), 0.0, Error);
			LastReloadTransaction = Transaction.Finish(
				TEXT("rolledBack"),
				ExpectedCandidateGeneration,
				FromGeneration,
				Host,
				false,
				Error);
			SetScriptFailure(MoveTemp(Error));
			return false;
		}
	}

	FInstancedPropertyBag CandidateScriptState;
	TArray<FGuid> CandidateOverrideIds;
	FFinareStateMigrationReport CandidateMigration;
	FString CandidateDeclarationAssetPath;
	PhaseStarted = FPlatformTime::Seconds();
	if (!BuildScriptState(
		ResolvedAsset,
		ScriptState,
		GetEffectiveScriptStateOverrideIds(),
		CandidateScriptState,
		CandidateOverrideIds,
		CandidateMigration,
		CandidateDeclarationAssetPath,
		Error))
	{
		Transaction.AddPhase(TEXT("stateMigration"), TEXT("failed"), PhaseStarted, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("rolledBack"),
			ExpectedCandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	Transaction.AddPhase(
		TEXT("stateMigration"),
		TEXT("succeeded"),
		PhaseStarted,
		FString::Printf(
			TEXT("Prepared %d state value(s), preserving %d override(s)."),
			CandidateScriptState.GetNumPropertiesInBag(),
			CandidateOverrideIds.Num()));
	if (Transaction.IsAuthoringPublication() &&
		CandidateMigration.DroppedOverrideCount > 0)
	{
		Error = FString::Printf(
			TEXT(
				"Restart required: this edit would discard %d explicit instance state override(s). No prepared candidate was published."),
			CandidateMigration.DroppedOverrideCount);
		Transaction.AddPhase(
			TEXT("schemaCompatibility"), TEXT("restartRequired"), 0.0, Error);
		LastReloadTransaction = Transaction.Finish(
			TEXT("restartRequired"),
			ExpectedCandidateGeneration,
			FromGeneration,
			Host,
			false,
			Error);
		LastScriptError = Error;
		LastRuntimeDiagnostic = {};
		return false;
	}

	TUniquePtr<FPreparedScriptReloadState> Prepared =
		MakeUnique<FPreparedScriptReloadState>();
	Prepared->bWasRunning = bScriptRunning;
	Prepared->FromGeneration = FromGeneration;
	Prepared->CandidateGeneration = ExpectedCandidateGeneration;
	Prepared->PreviousScriptState = ScriptState;
	Prepared->PreviousOverrideIds = ScriptStateOverrideIds;
	Prepared->bPreviousOverrideBaselineInitialized =
		bScriptStateOverrideBaselineInitialized;
	Prepared->PreviousMaterializedStateCount = MaterializedStateCount;
	Prepared->PreviousMaterializedStateOverrideCount =
		MaterializedStateOverrideCount;
	Prepared->PreviousLastStateMigration = LastStateMigration;
	Prepared->PreviousManagedState = ManagedState;
	Prepared->bPreviousStartAutomatically = bStartAutomatically;
	Prepared->bPreviousTickAutomatically = bTickAutomatically;
	Prepared->PreviousActiveAsset = ActiveScriptAsset;
	Prepared->PreviousActiveScriptAssetPath = ActiveScriptAssetPath;
	Prepared->PreviousActiveDeclarationAssetPath = ActiveDeclarationAssetPath;
	Prepared->PreviousResolvedAssemblyPath = ActiveResolvedAssemblyPath;
	Prepared->PreviousResolvedTypeName = ActiveResolvedTypeName;
	Prepared->CandidateAsset = ResolvedAsset;
	Prepared->CandidateDeclarationAssetPath = CandidateDeclarationAssetPath;
	Prepared->CandidateResolvedAssemblyPath = ResolvedAssemblyPath;
	Prepared->CandidateResolvedTypeName = ResolvedTypeName;

	ScriptState = MoveTemp(CandidateScriptState);
	ScriptStateOverrideIds = MoveTemp(CandidateOverrideIds);
	bScriptStateOverrideBaselineInitialized = true;
	ApplyStateMigrationDiagnostics(CandidateMigration);

	if (bScriptRunning)
	{
		int32 ManagedCandidateGeneration = 0;
		const bool bManagedPrepared = Host->PrepareManagedScriptReload(
			ManagedScriptInstanceId,
			ResolvedAssemblyPath,
			ResolvedTypeName,
			ManagedCandidateGeneration,
			Error);
		FString ManagedTransactionJson;
		FString ManagedTransactionError;
		if (Host->GetManagedScriptReloadState(
			ManagedScriptInstanceId,
			ManagedTransactionJson,
			ManagedTransactionError))
		{
			Transaction.AppendManagedPhases(ManagedTransactionJson);
		}
		else
		{
			Transaction.AddPhase(
				TEXT("managedTransactionRead"),
				TEXT("failed"),
				0.0,
				ManagedTransactionError);
		}
		if (!bManagedPrepared)
		{
			ScriptState = MoveTemp(Prepared->PreviousScriptState);
			ScriptStateOverrideIds = MoveTemp(Prepared->PreviousOverrideIds);
			bScriptStateOverrideBaselineInitialized =
				Prepared->bPreviousOverrideBaselineInitialized;
			MaterializedStateCount = Prepared->PreviousMaterializedStateCount;
			MaterializedStateOverrideCount =
				Prepared->PreviousMaterializedStateOverrideCount;
			LastStateMigration = Prepared->PreviousLastStateMigration;
			ManagedState = Prepared->PreviousManagedState;
			bStartAutomatically = Prepared->bPreviousStartAutomatically;
			bTickAutomatically = Prepared->bPreviousTickAutomatically;
			Transaction.AddPhase(
				TEXT("batchPrepare"),
				TEXT("failed"),
				0.0,
				TEXT(
					"The managed candidate failed before the batch commit barrier; the retained generation was restored."));
			LastReloadTransaction = Transaction.Finish(
				TEXT("rolledBack"),
				ExpectedCandidateGeneration,
				FromGeneration,
				Host,
				false,
				Error);
			SetScriptFailure(MoveTemp(Error));
			return false;
		}
		Prepared->CandidateGeneration = ManagedCandidateGeneration;
	}

	Transaction.AddPhase(
		TEXT("batchPrepare"),
		TEXT("succeeded"),
		0.0,
		bScriptRunning
			? TEXT(
				"Loaded, started, and rebound the candidate while retaining the stopped previous generation for batch rollback.")
			: TEXT("Prepared compatible stopped/editor state without mutating its committed declaration identity."));
	Prepared->TransactionJson = Transaction.Finish(
		TEXT("prepared"),
		Prepared->CandidateGeneration,
		FromGeneration,
		Host,
		false);
	LastReloadTransaction = Prepared->TransactionJson;
	PreparedScriptReload = MoveTemp(Prepared);
	LastScriptError.Reset();
	LastRuntimeDiagnostic = {};
	return true;
}

bool UFinareComponent::CommitPreparedScriptReload()
{
	check(IsInGameThread());
	if (!PreparedScriptReload.IsValid())
	{
		SetScriptFailure(TEXT("No Script Class reload candidate is prepared."));
		return false;
	}
	if (PreparedScriptReload->bCommitted)
	{
		return true;
	}

	UFinareWorldSubsystem* Host = PreparedScriptReload->bWasRunning &&
	                              GetWorld() != nullptr
		                              ? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
		                              : nullptr;
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString Error;
	if (!Transaction.Initialize(
		PreparedScriptReload->TransactionJson,
		PreparedScriptReload->FromGeneration,
		Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	int32 ActiveCandidateGeneration = PreparedScriptReload->CandidateGeneration;
	if (PreparedScriptReload->bWasRunning)
	{
		if (Host == nullptr ||
			!Host->CommitManagedScriptReload(
				ManagedScriptInstanceId,
				PreparedScriptReload->CandidateGeneration,
				ActiveCandidateGeneration,
				Error))
		{
			Transaction.AddPhase(TEXT("batchCommit"), TEXT("failed"), 0.0, Error);
			LastReloadTransaction = Transaction.Finish(
				TEXT("failed"),
				PreparedScriptReload->CandidateGeneration,
				PreparedScriptReload->FromGeneration,
				Host,
				false,
				Error);
			SetScriptFailure(MoveTemp(Error));
			return false;
		}
		FString ManagedJson;
		FString ManagedError;
		if (Host->GetManagedScriptReloadState(
			ManagedScriptInstanceId, ManagedJson, ManagedError))
		{
			Transaction.AppendManagedPhases(ManagedJson);
		}
	}

	if (PreparedScriptReload->bWasRunning)
	{
		ActiveGeneration = FString::FromInt(ActiveCandidateGeneration);
		ActiveScriptAsset = PreparedScriptReload->CandidateAsset.Get();
		ActiveScriptAssetPath = ActiveScriptAsset != nullptr
			                        ? ActiveScriptAsset->GetPathName()
			                        : FString();
		ActiveResolvedAssemblyPath = PreparedScriptReload->CandidateResolvedAssemblyPath;
		ActiveResolvedTypeName = PreparedScriptReload->CandidateResolvedTypeName;
	}
	ActiveDeclarationAssetPath =
		PreparedScriptReload->CandidateDeclarationAssetPath;
	Transaction.AddPhase(
		TEXT("stateCommit"),
		TEXT("succeeded"),
		0.0,
		PreparedScriptReload->bWasRunning
			? TEXT("Committed migrated state with the prepared managed generation pointer swap.")
			: TEXT("Committed compatible declaration state without starting managed code."));
	Transaction.AddPhase(
		TEXT("batchCommit"),
		TEXT("succeeded"),
		0.0,
		TEXT("Published the prepared candidate without lifecycle callbacks or old-generation retirement."));
	PreparedScriptReload->bCommitted = true;
	LastReloadTransaction = Transaction.Finish(
		TEXT("commitPendingFinalize"),
		PreparedScriptReload->CandidateGeneration,
		PreparedScriptReload->bWasRunning
			? ActiveCandidateGeneration
			: PreparedScriptReload->FromGeneration,
		Host,
		false);
	PreparedScriptReload->TransactionJson = LastReloadTransaction;
	LastScriptError.Reset();
	LastRuntimeDiagnostic = {};
	return true;
}

bool UFinareComponent::AbortPreparedScriptReload(const FString& Reason)
{
	check(IsInGameThread());
	if (!PreparedScriptReload.IsValid())
	{
		return true;
	}

	UFinareWorldSubsystem* Host = PreparedScriptReload->bWasRunning &&
	                              GetWorld() != nullptr
		                              ? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
		                              : nullptr;
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString Error;
	if (!Transaction.Initialize(
		PreparedScriptReload->TransactionJson,
		PreparedScriptReload->FromGeneration,
		Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	bool bManagedRestored = true;
	FString ManagedError;
	if (PreparedScriptReload->bWasRunning)
	{
		bManagedRestored = Host != nullptr && Host->AbortManagedScriptReload(
			ManagedScriptInstanceId,
			PreparedScriptReload->CandidateGeneration,
			ManagedError);
		if (Host != nullptr)
		{
			FString ManagedJson;
			FString ManagedTransactionError;
			if (Host->GetManagedScriptReloadState(
				ManagedScriptInstanceId,
				ManagedJson,
				ManagedTransactionError))
			{
				Transaction.AppendManagedPhases(ManagedJson);
			}
		}
	}

	ScriptState = MoveTemp(PreparedScriptReload->PreviousScriptState);
	ScriptStateOverrideIds = MoveTemp(PreparedScriptReload->PreviousOverrideIds);
	bScriptStateOverrideBaselineInitialized =
		PreparedScriptReload->bPreviousOverrideBaselineInitialized;
	MaterializedStateCount = PreparedScriptReload->PreviousMaterializedStateCount;
	MaterializedStateOverrideCount =
		PreparedScriptReload->PreviousMaterializedStateOverrideCount;
	LastStateMigration = PreparedScriptReload->PreviousLastStateMigration;
	ManagedState = PreparedScriptReload->PreviousManagedState;
	bStartAutomatically = PreparedScriptReload->bPreviousStartAutomatically;
	bTickAutomatically = PreparedScriptReload->bPreviousTickAutomatically;
	ActiveGeneration = FString::FromInt(PreparedScriptReload->FromGeneration);
	ActiveScriptAsset = PreparedScriptReload->PreviousActiveAsset.Get();
	ActiveScriptAssetPath = PreparedScriptReload->PreviousActiveScriptAssetPath;
	ActiveDeclarationAssetPath =
		PreparedScriptReload->PreviousActiveDeclarationAssetPath;
	ActiveResolvedAssemblyPath =
		PreparedScriptReload->PreviousResolvedAssemblyPath;
	ActiveResolvedTypeName = PreparedScriptReload->PreviousResolvedTypeName;
	Transaction.AddPhase(
		TEXT("stateRollback"),
		TEXT("restored"),
		0.0,
		TEXT("Restored the exact native state bag, overrides, active identity, and component lifecycle settings."));
	Transaction.AddPhase(
		TEXT("batchAbort"),
		bManagedRestored ? TEXT("restored") : TEXT("failed"),
		0.0,
		bManagedRestored
			? TEXT("Discarded the prepared candidate and restarted the retained previous generation.")
			: ManagedError);
	const int32 CandidateGeneration = PreparedScriptReload->CandidateGeneration;
	const int32 FromGeneration = PreparedScriptReload->FromGeneration;
	PreparedScriptReload.Reset();
	const FString Failure = bManagedRestored
		                        ? Reason
		                        : FString::Printf(TEXT("%s %s"), *Reason, *ManagedError);
	LastReloadTransaction = Transaction.Finish(
		bManagedRestored ? TEXT("rolledBack") : TEXT("failed"),
		CandidateGeneration,
		FromGeneration,
		Host,
		false,
		Failure);
	if (!bManagedRestored)
	{
		SetScriptFailure(Failure);
		return false;
	}
	LastScriptError = Failure;
	LastRuntimeDiagnostic = {};
	return true;
}

bool UFinareComponent::FinalizePreparedScriptReload()
{
	check(IsInGameThread());
	if (!PreparedScriptReload.IsValid() || !PreparedScriptReload->bCommitted)
	{
		SetScriptFailure(TEXT("A committed Script Class reload candidate is required before finalization."));
		return false;
	}

	UFinareWorldSubsystem* Host = PreparedScriptReload->bWasRunning &&
	                              GetWorld() != nullptr
		                              ? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
		                              : nullptr;
	UE::Finare::Component::Private::FReloadTransactionBuilder Transaction;
	FString Error;
	if (!Transaction.Initialize(
		PreparedScriptReload->TransactionJson,
		PreparedScriptReload->FromGeneration,
		Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	bool bFinalized = true;
	if (PreparedScriptReload->bWasRunning)
	{
		bFinalized = Host != nullptr && Host->FinalizeManagedScriptReload(
			ManagedScriptInstanceId,
			PreparedScriptReload->CandidateGeneration,
			Error);
		if (Host != nullptr)
		{
			FString ManagedJson;
			FString ManagedTransactionError;
			if (Host->GetManagedScriptReloadState(
				ManagedScriptInstanceId,
				ManagedJson,
				ManagedTransactionError))
			{
				Transaction.AppendManagedPhases(ManagedJson);
			}
		}
	}
	Transaction.AddPhase(
		TEXT("batchFinalize"),
		bFinalized ? TEXT("succeeded") : TEXT("failed"),
		0.0,
		bFinalized
			? TEXT("Retired the retained previous generation after every batch member committed.")
			: Error);
	const int32 CandidateGeneration = PreparedScriptReload->CandidateGeneration;
	const int32 ActiveWorldGeneration = PreparedScriptReload->bWasRunning
		                                    ? FCString::Atoi(*ActiveGeneration)
		                                    : PreparedScriptReload->FromGeneration;
	PreparedScriptReload.Reset();
	const int32 RetiredLoadContextsAlive = bFinalized
		                                       ? FFinareCoreClrHost::Get().CollectRetiredManagedLoadContexts()
		                                       : INDEX_NONE;
	LastReloadTransaction = Transaction.Finish(
		bFinalized ? TEXT("committed") : TEXT("failed"),
		CandidateGeneration,
		ActiveWorldGeneration,
		Host,
		false,
		bFinalized ? FString() : Error,
		RetiredLoadContextsAlive);
	if (!bFinalized)
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	LastScriptError.Reset();
	LastRuntimeDiagnostic = {};
	return true;
}

