#include "FinareBlueprintClassMaterializer.h"
#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

bool FFinareBlueprintClassMaterializer::Synchronize(
	UFinareAsset& ScriptAsset,
	bool bValidateOnly,
	FFinareBlueprintClassSyncResult& OutResult,
	FString& OutError)
{
	using namespace UE::Finare::BlueprintClass::Private;

	if (ScriptAsset.ScriptClassKind == EFinareClassKind::None ||
		!ScriptAsset.ScriptClassId.IsValid() ||
		!ScriptAsset.GeneratedClassPath.IsValid())
	{
		OutError = FString::Printf(
			TEXT("Finare Asset '%s' does not have complete Script Class identity."),
			*ScriptAsset.GetPathName());
		return false;
	}

	UClass* GeneratedClass = ScriptAsset.GeneratedClassPath.TryLoadClass<UObject>();
	UFinareBlueprint* Blueprint = GeneratedClass != nullptr
		                              ? Cast<UFinareBlueprint>(GeneratedClass->ClassGeneratedBy)
		                              : nullptr;
	if (Blueprint == nullptr || Blueprint->GeneratedClass != GeneratedClass ||
		Blueprint->ScriptAsset != &ScriptAsset)
	{
		OutError = FString::Printf(
			TEXT("Finare Asset '%s' does not resolve its exact generated Blueprint '%s' and sidecar."),
			*ScriptAsset.GetPathName(),
			*ScriptAsset.GeneratedClassPath.ToString());
		return false;
	}

	FString DeclarationPath;
	FString DeclarationAssetPath;
	ScriptAsset.ResolveDeclarationConfiguration(DeclarationPath, DeclarationAssetPath);
	if (DeclarationPath.IsEmpty() || DeclarationAssetPath.IsEmpty())
	{
		OutError = FString::Printf(
			TEXT("Finare Class '%s' has incomplete declaration configuration."),
			*ScriptAsset.GetPathName());
		return false;
	}
	const FString ResolvedPath = ResolveConfiguredPath(DeclarationPath);
	FString DeclarationJson;
	if (!FFileHelper::LoadFileToString(DeclarationJson, *ResolvedPath))
	{
		OutError = FString::Printf(
			TEXT("Cannot read Script Class declaration '%s'."),
			*ResolvedPath);
		return false;
	}
	return SynchronizeJson(
		ScriptAsset,
		*Blueprint,
		DeclarationJson,
		bValidateOnly,
		OutResult,
		OutError);
}

bool FFinareBlueprintClassMaterializer::SynchronizeJson(
	UFinareAsset& ScriptAsset,
	UBlueprint& Blueprint,
	const FString& DeclarationJson,
	bool bValidateOnly,
	FFinareBlueprintClassSyncResult& OutResult,
	FString& OutError)
{
	return SynchronizeJson(
		ScriptAsset,
		Blueprint,
		DeclarationJson,
		bValidateOnly,
		OutResult,
		OutError,
		FFinareBlueprintClassMaterializerOptions());
}

bool FFinareBlueprintClassMaterializer::SynchronizeJson(
	UFinareAsset& ScriptAsset,
	UBlueprint& Blueprint,
	const FString& DeclarationJson,
	bool bValidateOnly,
	FFinareBlueprintClassSyncResult& OutResult,
	FString& OutError,
	const FFinareBlueprintClassMaterializerOptions& InputOptions)
{
	using namespace UE::Finare::BlueprintClass::Private;
	FFinareBlueprintClassMaterializerOptions Options = InputOptions;

	OutResult = FFinareBlueprintClassSyncResult();
	OutError.Reset();
	const UFinareBlueprint* UnifiedBlueprint = Cast<UFinareBlueprint>(&Blueprint);
	if (UnifiedBlueprint == nullptr || UnifiedBlueprint->ScriptAsset != &ScriptAsset ||
		Blueprint.GeneratedClass == nullptr ||
		ScriptAsset.GeneratedClassPath.ToString() != Blueprint.GeneratedClass->GetPathName())
	{
		OutError = FString::Printf(
			TEXT("Blueprint '%s' is not the exact generated proxy for '%s'."),
			*Blueprint.GetPathName(),
			*ScriptAsset.GetPathName());
		return false;
	}

	TArray<FStateDeclaration> StateDeclarations;
	TArray<FFunctionDeclaration> FunctionDeclarations;
	TArray<FLifecycleDeclaration> LifecycleDeclarations;
	TArray<FInputActionDeclaration> InputDeclarations;
	TArray<FDelegateBindingDeclaration> DelegateDeclarations;
	TArray<FInterfaceFunctionDeclaration> InterfaceDeclarations;
	TOptional<FFinareClassBindingDeclaration> PlannedClassBinding;
	if (!ReadSelectedClassBinding(
		ScriptAsset,
		DeclarationJson,
		PlannedClassBinding,
		OutError))
	{
		return false;
	}
	if (Options.bOverrideParentClassPath)
	{
		if (!PlannedClassBinding.IsSet())
		{
			OutError = TEXT("Native history supplied a parent for a declaration without class binding.");
			return false;
		}
		if (PlannedClassBinding->BaseClassPath.IsSet() &&
			PlannedClassBinding->BaseClassPath.GetValue() != Options.ParentClassPathOverride)
		{
			OutError = TEXT("Native history parent conflicts with the explicit declaration parent.");
			return false;
		}
		PlannedClassBinding->BaseClassPath = Options.ParentClassPathOverride;
	}
	FParentChangePlan ParentPlan;
	if (!BuildParentChangePlan(
		ScriptAsset,
		Blueprint,
		PlannedClassBinding,
		ParentPlan,
		OutError))
	{
		return false;
	}
	TOptional<FFinareClassBindingDeclaration> ClassBinding;
	if (!ParseDeclaration(
		ScriptAsset,
		Blueprint,
		ParentPlan.bChanged ? ParentPlan.RequestedParent : nullptr,
		DeclarationJson,
		StateDeclarations,
		FunctionDeclarations,
		LifecycleDeclarations,
		InputDeclarations,
		DelegateDeclarations,
		InterfaceDeclarations,
		ClassBinding,
		OutError))
	{
		return false;
	}
	if (Options.bOverrideParentClassPath)
	{
		if (!ClassBinding.IsSet())
		{
			OutError = TEXT("Native history supplied a parent for a declaration without class binding.");
			return false;
		}
		if (ClassBinding->BaseClassPath.IsSet() &&
			ClassBinding->BaseClassPath.GetValue() != Options.ParentClassPathOverride)
		{
			OutError = TEXT("Native history parent conflicts with the explicit declaration parent.");
			return false;
		}
		ClassBinding->BaseClassPath = Options.ParentClassPathOverride;
	}
	// Rebuild from the fully validated selected asset so malformed or
	// mismatched multi-asset documents cannot smuggle a different parent
	// between the preflight ancestry check and member parsing.
	if (!BuildParentChangePlan(
		ScriptAsset,
		Blueprint,
		ClassBinding,
		ParentPlan,
		OutError))
	{
		return false;
	}
	// Reconcile the carrier requirement in the shared publication path, including
	// commandlet/C# synchronization. Workbench and direct callers share one journal.
	const UClass* TargetParentClass = ParentPlan.bChanged
		? ParentPlan.RequestedParent : Blueprint.ParentClass.Get();
	const bool bActorParentChange = ParentPlan.bChanged &&
		ScriptAsset.ScriptClassKind == EFinareClassKind::Actor;
	const bool bOrdinaryActor = ScriptAsset.ScriptClassKind == EFinareClassKind::Actor &&
		IsOrdinaryActorParent(TargetParentClass);
	const FString CurrentRequiredTargetPath =
		ScriptAsset.RequiredTargetClass.ToSoftObjectPath().ToString();
	const bool bRepairOrdinaryTarget = bOrdinaryActor &&
		CurrentRequiredTargetPath == AFinareActor::StaticClass()->GetPathName();
	UClass* RequiredTargetClassAfterParentChange = (bActorParentChange || bRepairOrdinaryTarget)
		? (bOrdinaryActor ? AActor::StaticClass() : AFinareActor::StaticClass())
		: nullptr;
	const bool bRequiredTargetClassChanged = RequiredTargetClassAfterParentChange != nullptr &&
		CurrentRequiredTargetPath != RequiredTargetClassAfterParentChange->GetPathName();
	if (bActorParentChange || bRepairOrdinaryTarget ||
		(bOrdinaryActor && CurrentRequiredTargetPath == AActor::StaticClass()->GetPathName()))
	{
		FString DeploymentPath;
		TArray<uint8> DeploymentContent;
		const FString TargetPath = (bOrdinaryActor ? AActor::StaticClass() : AFinareActor::StaticClass())->GetPathName();
		if (!BuildDeploymentParentCandidate(ScriptAsset, TargetPath, DeploymentPath,
			DeploymentContent, OutError, &Options.ExternalPublicationFiles))
		{
			return false;
		}
		if (!DeploymentPath.IsEmpty())
		{
			FFinareExternalPublicationFile* Existing = Options.ExternalPublicationFiles.FindByPredicate(
				[&DeploymentPath](const FFinareExternalPublicationFile& File)
				{
					FString Path = FPaths::ConvertRelativePathToFull(File.Path);
					FPaths::NormalizeFilename(Path);
					return Path.Equals(DeploymentPath, ESearchCase::IgnoreCase);
				});
			if (Existing == nullptr)
			{
				Existing = &Options.ExternalPublicationFiles.AddDefaulted_GetRef();
				Existing->Path = DeploymentPath;
			}
			Existing->Content = MoveTemp(DeploymentContent);
		}
	}
	const bool bHasExternalPublicationFiles = !Options.ExternalPublicationFiles.IsEmpty();
	const bool bTransactional = ParentPlan.bChanged || bHasExternalPublicationFiles || bRequiredTargetClassChanged;

	// A native publication may carry binding/source outputs even when the
	// physical UE parent remains unchanged.  It still replaces the managed
	// authoring generation, so the same exact owner/descendant active-instance
	// guard applies before any transaction or external output is committed.
	if (bTransactional && !ParentPlan.bChanged)
	{
		for (TObjectIterator<UFinareComponent> It; It; ++It)
		{
			UFinareComponent* Component = *It;
			if (!IsValid(Component) || !Component->bScriptRunning)
			{
				continue;
			}
			const UFinareBlueprintGeneratedClass* ActiveClass =
				Component->GetActiveManagedGeneratedClass();
			if (ActiveClass != nullptr &&
				(ActiveClass == Blueprint.GeneratedClass.Get() ||
					(Blueprint.GeneratedClass != nullptr &&
						ActiveClass->IsChildOf(Blueprint.GeneratedClass.Get()))))
			{
				OutError = FString::Printf(
					TEXT(
						"Cannot publish native changes for Blueprint '%s' while a managed instance is active; stop the affected World first."),
					*Blueprint.GetPathName());
				return false;
			}
		}
	}

	if (!Options.JournalTransactionId.IsEmpty())
	{
		FGuid ParsedJournalTransactionId;
		if (!FGuid::Parse(Options.JournalTransactionId, ParsedJournalTransactionId))
		{
			OutError = TEXT("The native publication journal transaction id is invalid.");
			return false;
		}
	}

#if WITH_EDITOR
	TOptional<FFinareAuthoringActivationScope> AuthoringActivationScope;
	if (bTransactional)
	{
		// Hold the authoring owner through preflight, reinstance, and local
		// transaction rollback so reinstanced BeginPlay cannot start a stale
		// managed generation before the operation has finished.  Same-parent
		// publication still recompiles/reinstances the exact owner and its
		// managed descendants when external outputs are part of the
		// transaction, so it needs the same lifetime barrier as a parent
		// change.
		AuthoringActivationScope.Emplace(&Blueprint);
	}
#endif

	FLocalBlueprintTransaction ParentTransaction(Blueprint);
	if (bTransactional && !ParentTransaction.Isolate(OutError))
	{
		return false;
	}

	UBlueprint* PlanningBlueprint = &Blueprint;
	TArray<FParentDefaultOverrideSnapshot> PlanningParentDefaultOverrides;
	FParentDefaultSnapshotReferenceGuard PlanningParentDefaultSnapshotReferenceGuard(
		PlanningParentDefaultOverrides);
	if (ParentPlan.bChanged)
	{
		PlanningBlueprint = Cast<UBlueprint>(StaticDuplicateObject(
			&Blueprint,
			GetTransientPackage(),
			MakeUniqueObjectName(
				GetTransientPackage(),
				Blueprint.GetClass(),
				TEXT("FinareParentChangePreflight"))));
		if (PlanningBlueprint == nullptr || ParentPlan.RequestedParent == nullptr ||
			!CaptureParentDefaultOverrides(
				*PlanningBlueprint,
				ParentPlan.CurrentParent,
				ParentPlan.RequestedParent,
				PlanningParentDefaultOverrides,
				OutError) ||
			!PrepareParentChange(*PlanningBlueprint, *ParentPlan.RequestedParent, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Could not prepare the prospective Finare Blueprint parent.");
			}
			return false;
		}
	}

	if (!ValidateAddedStateNameConflicts(Blueprint, StateDeclarations, OutError))
	{
		return false;
	}

	// A live managed override may still be executing the persisted parent
	// route.  Validate the exact generated class and its active owners before
	// planning any graph, binding, or asset mutation.  ParseDeclaration has
	// already performed the native owner/signature validation, so this guard
	// compares the existing runtime contract without introducing a second
	// value-shape model.
	const UFinareBlueprintGeneratedClass* GeneratedClass =
		Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
	bool bHasActiveManagedOverrideOwner = false;
	if (GeneratedClass != nullptr)
	{
		for (TObjectIterator<UFinareComponent> It; It; ++It)
		{
			UFinareComponent* Component = *It;
			if (!IsValid(Component) || Component->IsTemplate() ||
				Component->GetWorld() == nullptr ||
				!Component->OwnsActiveManagedOverride(GeneratedClass))
			{
				continue;
			}
			bHasActiveManagedOverrideOwner = true;
			break;
		}
	}
	if (bHasActiveManagedOverrideOwner)
	{
		FString CurrentContractJson;
		FString CurrentContractError;
		if (GeneratedClass == nullptr ||
			!GeneratedClass->BuildBlueprintOverrideActivationContract(
				CurrentContractJson,
				CurrentContractError))
		{
			OutError = FString::Printf(
				TEXT("Cannot synchronize live Blueprint '%s': its persisted override "
					"contract is invalid (%s). Stop the affected instance, synchronize "
					"the Script Class, and restart it to apply an override contract change."),
				*Blueprint.GetPathName(),
				*CurrentContractError);
			return false;
		}
		if (!ValidateLiveBlueprintOverrideContract(
			Blueprint,
			*GeneratedClass,
			FunctionDeclarations,
			OutError))
		{
			return false;
		}
	}

	const UClass* EffectiveParentClass = ParentPlan.bChanged
		                                     ? ParentPlan.RequestedParent
		                                     : Blueprint.ParentClass.Get();
	const UPackage* ScriptAssetPackage = ScriptAsset.GetOutermost();
	const bool bPersistentScriptAssetPackage = ScriptAssetPackage != nullptr &&
		ScriptAssetPackage != GetTransientPackage() &&
		!ScriptAssetPackage->GetName().StartsWith(TEXT("/Engine/Transient"));
	const FString ScriptAssetPackageFilename = bPersistentScriptAssetPackage
		? FPackageName::LongPackageNameToFilename(
			ScriptAssetPackage->GetName(),
			FPackageName::GetAssetPackageExtension())
		: FString();
	FSyncPlan Plan;
	if (!BuildPlan(Blueprint, EffectiveParentClass, StateDeclarations, Plan, OutResult, OutError) ||
		!BuildFunctionPlan(
			Blueprint,
			EffectiveParentClass,
			FunctionDeclarations,
			Plan,
			OutResult,
			OutError) ||
		!BuildLifecyclePlan(
			Blueprint,
			LifecycleDeclarations,
			Plan,
			OutResult,
			OutError) ||
		!BuildGameplayBindingPlan(
			Blueprint,
			InputDeclarations,
			DelegateDeclarations,
			InterfaceDeclarations,
			Plan,
			OutResult,
			OutError))
	{
		return OutError.IsEmpty();
	}

	OutResult.bChanged |= bTransactional;
	// A class with no exposed members still owns a managed receiver. Its
	// runtime asset association is part of materialization, independently of
	// whether any property, function, or explicit lifecycle binding changed.
	if (UnifiedBlueprint != nullptr)
	{
		const UFinareBlueprintGeneratedClass* RuntimeClass =
			Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
		OutResult.bChanged |= RuntimeClass != nullptr &&
			RuntimeClass->ManagedScriptAsset != UnifiedBlueprint->ScriptAsset;
		if (RuntimeClass && (RuntimeClass->bHasManagedConstruction ||
			(!ScriptAsset.ScriptTypeName.IsEmpty() &&
				(!ScriptAsset.CompiledChunkPath.IsEmpty() || !ScriptAsset.ScriptAssemblyPath.IsEmpty()))))
		{
			FString Program, Type, ConstructionError;
			if (!ScriptAsset.ResolveRuntimeConfiguration(true, Program, Type, ConstructionError))
			{ OutError = ConstructionError; return false; }
			const bool bProgramExists = IFileManager::Get().FileExists(*Program);
			bool bCandidateHasHook = false;
			FString CandidateDigest;
			if (bProgramExists && !UFinareBlueprintGeneratedClass::InspectManagedConstruction(
				Program, Type, bCandidateHasHook, CandidateDigest, ConstructionError))
			{ OutError = ConstructionError; return false; }
			const bool bProgramChanged = bProgramExists &&
				((RuntimeClass->bHasManagedConstruction != bCandidateHasHook) ||
					(bCandidateHasHook && RuntimeClass->ManagedConstructionProgramHash != CandidateDigest));
			if ((RuntimeClass->bHasManagedConstruction || bCandidateHasHook) &&
				(bProgramChanged || !RuntimeClass->ValidateManagedConstruction(Program, ConstructionError)))
			{
				for (TObjectIterator<UFinareComponent> It; It; ++It)
					if (It->bScriptRunning && It->GetActiveManagedGeneratedClass() &&
						It->GetActiveManagedGeneratedClass()->IsChildOf(RuntimeClass))
					{ OutError = TEXT("Stop gameplay and rebuild the Script Class CDO before changing its native constructor program."); return false; }
				// A stopped program update must recreate its CDO, even when the
				// reflected declaration schema is unchanged.
				OutResult.bChanged = true;
			}
		}
	}

	if (!OutResult.bChanged)
	{
		return OutError.IsEmpty();
	}

	TArray<FParentDefaultOverrideSnapshot> ParentDefaultOverrides;
	if (ParentPlan.bChanged &&
		!CaptureParentDefaultOverrides(
			Blueprint,
			ParentPlan.CurrentParent,
			ParentPlan.RequestedParent,
			ParentDefaultOverrides,
			OutError))
	{
		return false;
	}
	TArray<FScriptComponentOwnerSnapshot> ScriptComponentOwners;
	if (bTransactional &&
		!CaptureScriptComponentOwners(Blueprint, ScriptComponentOwners, OutError))
	{
		return false;
	}
	FParentDefaultSnapshotReferenceGuard ParentDefaultSnapshotReferenceGuard(
		ParentDefaultOverrides);

	TArray<FManagedStateValueSnapshot> ManagedStateSnapshots;
	if (bTransactional &&
		!CaptureManagedStateValueSnapshots(
			Blueprint,
			Plan,
			ManagedStateSnapshots,
			OutError))
	{
		return false;
	}

	// Capture before validate-only returns and before the transactional
	// duplicate is applied.  Derived CDOs and live instances may own whole
	// collection values; followers are intentionally represented without a
	// value so restore can copy their final archetype instead of freezing the
	// old base value.
	TArray<FCollectionInstanceOverrideSnapshot> CollectionInstanceOverrides;
	FString CaptureError;
	if (!CaptureCollectionInstanceOverrides(
		Blueprint,
		Plan,
		CollectionInstanceOverrides,
		CaptureError))
	{
		OutError = CaptureError;
		DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
		return false;
	}
	FCollectionSnapshotReferenceGuard SnapshotReferenceGuard(CollectionInstanceOverrides);
	FManagedStateSnapshotReferenceGuard ManagedStateSnapshotReferenceGuard(ManagedStateSnapshots);
	FScriptComponentSnapshotReferenceGuard ScriptComponentSnapshotReferenceGuard(ScriptComponentOwners);

	FCollectionReplacementMap ReplacedObjects;
	const auto CaptureReplacementMap =
		[&ReplacedObjects](const FCoreUObjectDelegates::FReplacementObjectMap& ReplacementMap)
	{
		for (const TPair<UObject*, UObject*>& Pair : ReplacementMap)
		{
			if (Pair.Key == nullptr)
			{
				continue;
			}
			const FObjectKey OldKey(Pair.Key);
			const FObjectKey NewKey(Pair.Value);
			if (Pair.Value != nullptr && OldKey == NewKey)
			{
				// OnObjectsReinstanced may report an object that was
				// retained by the reinstancer as Old->Old.  This is a
				// stable terminal observation, not a replacement edge;
				// recording it would turn a valid chain into a cycle.
				continue;
			}
			// Raw pointers are converted immediately to serialised object
			// identities.  The event's addresses may be recycled before
			// the snapshot is restored, so they cannot be map keys.  The
			// late OnObjectsReinstanced event is required because the
			// reinstancer removes its temporary OnObjectsReplaced listener
			// before publishing the final actor/object map.
			FCollectionReplacementTarget Target;
			Target.Identity = FObjectKey(Pair.Value);
			Target.DestinationRoot.Reset(Pair.Value);
			Target.bExplicitNull = Pair.Value == nullptr;
			ReplacedObjects.Add(OldKey, MoveTemp(Target));
		}
	};
	const FDelegateHandle ReplacedObjectsHandle = FCoreUObjectDelegates::OnObjectsReplaced.AddLambda(
		CaptureReplacementMap);
	const FDelegateHandle ReinstancedObjectsHandle = FCoreUObjectDelegates::OnObjectsReinstanced.AddLambda(
		CaptureReplacementMap);
	ON_SCOPE_EXIT
	{
		FCoreUObjectDelegates::OnObjectsReinstanced.Remove(ReinstancedObjectsHandle);
	};
	if (bValidateOnly)
	{
		if (!ParentPlan.bChanged)
		{
			DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
			FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
			return OutError.IsEmpty();
		}
		UBlueprint* ValidationOnlyBlueprint = PlanningBlueprint;
		TArray<FManagedStateValueSnapshot> ValidationManagedStateSnapshots;
		TArray<FScriptComponentOwnerSnapshot> ValidationScriptComponentOwners;
		if (ValidationOnlyBlueprint == nullptr ||
			!CaptureManagedStateValueSnapshots(
				*ValidationOnlyBlueprint,
				Plan,
				ValidationManagedStateSnapshots,
				OutError) ||
			!CaptureScriptComponentOwners(
				*ValidationOnlyBlueprint,
				ValidationScriptComponentOwners,
				OutError))
		{
			DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
			FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
			return false;
		}
		FManagedStateSnapshotReferenceGuard ValidationManagedStateSnapshotReferenceGuard(
			ValidationManagedStateSnapshots);
		FScriptComponentSnapshotReferenceGuard ValidationScriptComponentSnapshotReferenceGuard(
			ValidationScriptComponentOwners);
		if (ValidationOnlyBlueprint != nullptr)
		{
			if (!ApplyPlan(
				*ValidationOnlyBlueprint,
				Plan,
				OutError,
				ParentPlan.bChanged))
			{
				if (OutError.IsEmpty())
				{
					OutError = TEXT("Could not compile the prospective parent Blueprint materialization.");
				}
				DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
				FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
				return false;
			}
			if (ParentPlan.bChanged &&
				!RestoreParentDefaultOverrides(
					PlanningParentDefaultOverrides,
					ReplacedObjects,
					OutError))
			{
				DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
				FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
				return false;
			}
			if (!RestoreManagedStateValueSnapshots(
				ValidationManagedStateSnapshots,
				ReplacedObjects,
				false,
				OutError))
			{
				DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
				FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
				return false;
			}
			for (FScriptComponentOwnerSnapshot& ComponentSnapshot :
			     ValidationScriptComponentOwners)
			{
				if (!RestoreScriptComponentOwner(
					ComponentSnapshot,
					ReplacedObjects,
					false,
					OutError))
				{
					DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
					FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
					return false;
				}
			}
		}
		DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
		FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
		return OutError.IsEmpty();
	}

	UBlueprint* ValidationBlueprint = ParentPlan.bChanged
		                                  ? PlanningBlueprint
		                                  : Cast<UBlueprint>(StaticDuplicateObject(
			                                  &Blueprint,
			                                  GetTransientPackage(),
			                                  MakeUniqueObjectName(
				                                  GetTransientPackage(),
				                                  Blueprint.GetClass(),
				                                  TEXT("FinareMaterializationPreflight"))));
	TArray<FManagedStateValueSnapshot> ValidationManagedStateSnapshots;
	TArray<FScriptComponentOwnerSnapshot> ValidationScriptComponentOwners;
	if (bTransactional && ValidationBlueprint != nullptr &&
		(!CaptureManagedStateValueSnapshots(
				*ValidationBlueprint,
				Plan,
				ValidationManagedStateSnapshots,
				OutError) ||
			!CaptureScriptComponentOwners(
				*ValidationBlueprint,
				ValidationScriptComponentOwners,
				OutError)))
	{
		ValidationBlueprint = nullptr;
	}
	FManagedStateSnapshotReferenceGuard ValidationManagedStateSnapshotReferenceGuard(
		ValidationManagedStateSnapshots);
	FScriptComponentSnapshotReferenceGuard ValidationScriptComponentSnapshotReferenceGuard(
		ValidationScriptComponentOwners);
	if (ValidationBlueprint == nullptr ||
		!ApplyPlan(
			*ValidationBlueprint,
			Plan,
			OutError,
			ParentPlan.bChanged))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("Could not create a transactional Blueprint materialization preflight.");
		}
		DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
		FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
		return false;
	}
	if (ParentPlan.bChanged &&
		!RestoreParentDefaultOverrides(
			PlanningParentDefaultOverrides,
			ReplacedObjects,
			OutError))
	{
		DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
		FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
		return false;
	}
	if (bTransactional)
	{
		if (!RestoreManagedStateValueSnapshots(
			ValidationManagedStateSnapshots,
			ReplacedObjects,
			false,
			OutError))
		{
			DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
			FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
			return false;
		}
		for (FScriptComponentOwnerSnapshot& ComponentSnapshot :
		     ValidationScriptComponentOwners)
		{
			if (!RestoreScriptComponentOwner(
				ComponentSnapshot,
				ReplacedObjects,
				false,
				OutError))
			{
				DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
				FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
				return false;
			}
		}
	}

	const UPackage* BlueprintPackage = Blueprint.GetOutermost();
	const bool bPersistentPackage = BlueprintPackage != nullptr &&
		BlueprintPackage != GetTransientPackage() &&
		!BlueprintPackage->GetName().StartsWith(TEXT("/Engine/Transient"));
	const FString PackageFilename =
		bPersistentPackage
			? FPackageName::LongPackageNameToFilename(
				BlueprintPackage->GetName(),
				FPackageName::GetAssetPackageExtension())
			: FString();
	bool bSaveStarted = false;
	bool bJournalActive = false;
	bool bJournalCloseAttempted = false;
	ClassOperationJournal::FReceipt JournalReceipt;
	auto CloseJournal = [
			&OutError,
			&JournalReceipt,
			&bJournalActive,
			&bJournalCloseAttempted]() -> bool
	{
		if (!bJournalActive)
		{
			return true;
		}
		bJournalCloseAttempted = true;
		FString JournalError;
		if (!ClassOperationJournal::Close(JournalReceipt, JournalError))
		{
			OutError += OutError.IsEmpty() ? FString() : TEXT(" ");
			OutError += TEXT("Cannot close parent change recovery journal: ") + JournalError;
			return false;
		}
		bJournalActive = false;
		return true;
	};
	auto RestorePackageSnapshots = [&]() -> bool
	{
		if (!bSaveStarted || !bJournalActive)
		{
			return true;
		}
		FString RestoreError;
		if (!ClassOperationJournal::RestoreCapturedFiles(JournalReceipt, RestoreError))
		{
			OutError += OutError.IsEmpty() ? FString() : TEXT(" ");
			OutError += TEXT("Failed to restore the Blueprint package bytes after parent transaction failure: ") +
				RestoreError;
			return false;
		}
		return true;
	};
	const TArray<FBPVariableDescription> OriginalVariables = Blueprint.NewVariables;
	const auto AppendError = [&OutError](const FString& Message)
	{
		if (!Message.IsEmpty())
		{
			if (!OutError.IsEmpty())
			{
				OutError += TEXT(" ");
			}
			OutError += Message;
		}
	};
	auto RollbackMemory = [&]() -> bool
	{
		if (!bTransactional)
		{
			Blueprint.NewVariables = OriginalVariables;
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
			FKismetEditorUtilities::CompileBlueprint(&Blueprint);
			if (Blueprint.Status == BS_Error || Blueprint.GeneratedClass == nullptr)
			{
				AppendError(
					TEXT("Blueprint materialization rollback could not recompile the original authoring state."));
				return false;
			}
			return true;
		}
		FString RollbackError;
		if (!ParentTransaction.Rollback(RollbackError))
		{
			AppendError(TEXT("Blueprint parent transaction rollback failed: ") + RollbackError);
			return false;
		}
		if (ParentPlan.bChanged &&
			(Blueprint.ParentClass != ParentPlan.CurrentParent ||
				Blueprint.GeneratedClass == nullptr ||
				Blueprint.GeneratedClass->GetSuperClass() != ParentPlan.CurrentParent))
		{
			AppendError(
				TEXT("Blueprint parent transaction rollback did not restore the original generated superclass."));
			return false;
		}
		if (ParentPlan.bChanged &&
			!RestoreParentDefaultOverrides(
				ParentDefaultOverrides,
				ReplacedObjects,
				RollbackError))
		{
			AppendError(
				TEXT("Blueprint parent transaction rollback could not restore inherited values: ") + RollbackError);
			return false;
		}
		if (bTransactional &&
			!RestoreManagedStateValueSnapshots(
				ManagedStateSnapshots,
				ReplacedObjects,
				true,
				RollbackError))
		{
			AppendError(
				TEXT("Blueprint parent transaction rollback could not restore managed values: ") + RollbackError);
			return false;
		}
		if (bTransactional)
		{
			for (FScriptComponentOwnerSnapshot& ComponentSnapshot : ScriptComponentOwners)
			{
				FString ComponentRestoreError;
				if (!RestoreScriptComponentOwner(
					ComponentSnapshot,
					ReplacedObjects,
					true,
					ComponentRestoreError))
				{
					AppendError(
						TEXT(
							"Blueprint parent transaction rollback could not restore the managed ScriptComponent owner: ")
						+
						ComponentRestoreError);
					return false;
				}
			}
		}
		return true;
	};
	auto RollbackAll = [&]() -> bool
	{
		bool bSucceeded = RollbackMemory();
		FString RollbackCollectionError;
		if (!RestoreCollectionInstanceOverrides(
			CollectionInstanceOverrides,
			ReplacedObjects,
			true,
			RollbackCollectionError))
		{
			AppendError(TEXT("Rollback also failed: ") + RollbackCollectionError);
			bSucceeded = false;
		}
		if (!RestorePackageSnapshots())
		{
			bSucceeded = false;
		}
		return bSucceeded;
	};
	auto FinishFailure = [&]()
	{
		const bool bRollbackSucceeded = RollbackAll();
		bool bRecoveryReceiptClosed = !bJournalActive;
		if (bRollbackSucceeded && bJournalActive && !bJournalCloseAttempted)
		{
			bRecoveryReceiptClosed = CloseJournal();
		}
		if (bRollbackSucceeded && bRecoveryReceiptClosed)
		{
			ParentTransaction.RestoreCapturedPackageDirtyFlags();
		}
		DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
		FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
	};

	const bool bNeedsJournal =
		((ParentPlan.bChanged || bRequiredTargetClassChanged) &&
			(!PackageFilename.IsEmpty() || !ScriptAssetPackageFilename.IsEmpty())) ||
		!Options.ExternalPublicationFiles.IsEmpty();
	if (bNeedsJournal)
	{
		ClassOperationJournal::FSnapshot PackageSnapshot;
		TArray<ClassOperationJournal::FSnapshot> JournalSnapshots;
		TSet<FString> JournalPaths;
		FString JournalError;
		bool bCaptured = true;
		if (!PackageFilename.IsEmpty())
		{
			bCaptured = ClassOperationJournal::CaptureSnapshot(
				PackageFilename,
				PackageSnapshot,
				JournalError);
			if (bCaptured)
			{
				JournalPaths.Add(FPaths::ConvertRelativePathToFull(PackageFilename));
				JournalSnapshots.Add(PackageSnapshot);
			}
		}
		if (bCaptured && bRequiredTargetClassChanged &&
			!ScriptAssetPackageFilename.IsEmpty() &&
			!JournalPaths.Contains(FPaths::ConvertRelativePathToFull(ScriptAssetPackageFilename)))
		{
			bCaptured = ClassOperationJournal::CaptureSnapshot(
				ScriptAssetPackageFilename,
				PackageSnapshot,
				JournalError);
			if (bCaptured)
			{
				JournalPaths.Add(FPaths::ConvertRelativePathToFull(ScriptAssetPackageFilename));
				JournalSnapshots.Add(PackageSnapshot);
			}
		}
		for (const FFinareExternalPublicationFile& ExternalFile :
		     Options.ExternalPublicationFiles)
		{
			FString ExternalPath;
			if (!ResolveExternalPublicationPath(ExternalFile.Path, ExternalPath, JournalError))
			{
				bCaptured = false;
				break;
			}
			if (JournalPaths.Contains(ExternalPath))
			{
				JournalError = FString::Printf(
					TEXT(
						"The native publication output path '%s' is duplicated or collides with the Blueprint package."),
					*ExternalPath);
				bCaptured = false;
				break;
			}
			IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
			if (PlatformFile.FileExists(*ExternalPath) && PlatformFile.IsReadOnly(*ExternalPath))
			{
				JournalError = FString::Printf(
					TEXT("The native publication output '%s' is read-only and cannot be overwritten."),
					*ExternalPath);
				bCaptured = false;
				break;
			}
			ClassOperationJournal::FSnapshot Snapshot;
			if (!ClassOperationJournal::CaptureSnapshot(
				ExternalPath,
				Snapshot,
				JournalError))
			{
				bCaptured = false;
				break;
			}
			JournalPaths.Add(ExternalPath);
			JournalSnapshots.Add(MoveTemp(Snapshot));
		}
		FGuid ParsedJournalTransactionId;
		const bool bHasJournalTransactionId = Options.JournalTransactionId.IsEmpty()
			                                      ? false
			                                      : FGuid::Parse(Options.JournalTransactionId,
			                                                     ParsedJournalTransactionId);
		if (!Options.JournalTransactionId.IsEmpty() && !bHasJournalTransactionId)
		{
			OutError = TEXT("The native publication journal transaction id is invalid.");
			DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
			FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
			return false;
		}
		const FString JournalTransactionId = bHasJournalTransactionId
			                                     ? Options.JournalTransactionId
			                                     : FGuid::NewGuid().ToString(EGuidFormats::Digits);
		if (!bCaptured ||
			!ClassOperationJournal::Begin(
				TEXT("parentChange"),
				JournalTransactionId,
				JournalSnapshots,
				JournalReceipt,
				JournalError))
		{
			OutError = FString::Printf(
				TEXT("Cannot begin the Blueprint parent change recovery journal: %s"),
				*JournalError);
			DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
			FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
			return false;
		}
		bJournalActive = true;
	}

	if (bTransactional)
	{
		if ((ParentPlan.bChanged && ParentPlan.RequestedParent == nullptr) ||
			!ParentTransaction.Begin(OutError, bRequiredTargetClassChanged ? &ScriptAsset : nullptr))
		{
			if (bJournalActive)
			{
				CloseJournal();
			}
			DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
			FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
			return false;
		}
		if (ParentPlan.bChanged &&
			!PrepareParentChange(Blueprint, *ParentPlan.RequestedParent, OutError))
		{
			FinishFailure();
			return false;
		}
		if (ParentPlan.bChanged &&
			Options.FailurePoint ==
			EFinareBlueprintClassMaterializerFailurePoint::AfterParentMutation)
		{
			OutError = TEXT("Injected parent mutation failure for Finare Blueprint transaction test.");
			FinishFailure();
			return false;
		}
	}

	const bool bApplied = ApplyPlan(
		Blueprint,
		Plan,
		OutError,
		ParentPlan.bChanged);
	if (!bApplied)
	{
		FinishFailure();
		return false;
	}
	if (ParentPlan.bChanged &&
		!RestoreParentDefaultOverrides(
			ParentDefaultOverrides,
			ReplacedObjects,
			OutError))
	{
		FinishFailure();
		return false;
	}
	if (bTransactional &&
		!RestoreManagedStateValueSnapshots(
			ManagedStateSnapshots,
			ReplacedObjects,
			false,
			OutError))
	{
		FinishFailure();
		return false;
	}
	if (bTransactional)
	{
		for (FScriptComponentOwnerSnapshot& ComponentSnapshot : ScriptComponentOwners)
		{
			if (!RestoreScriptComponentOwner(
				ComponentSnapshot,
				ReplacedObjects,
				false,
				OutError))
			{
				FinishFailure();
				return false;
			}
		}
	}
	FString RestoreError;
	if (!RestoreCollectionInstanceOverrides(
		CollectionInstanceOverrides,
		ReplacedObjects,
		false,
		RestoreError))
	{
		OutError = RestoreError;
		FinishFailure();
		return false;
	}
	if (bJournalActive)
	{
		FString JournalError;
		if (!ClassOperationJournal::Advance(
			JournalReceipt,
			ClassOperationJournal::EPhase::AssetsMutated,
			JournalError))
		{
			OutError = TEXT("Cannot advance the parent change recovery journal after Blueprint mutation: ") +
				JournalError;
			FinishFailure();
			return false;
		}
	}
	bSaveStarted = bTransactional;
	if (!SaveBlueprint(Blueprint, OutError))
	{
		FinishFailure();
		return false;
	}
	if (Options.FailurePoint ==
		EFinareBlueprintClassMaterializerFailurePoint::AfterPackageSave)
	{
		OutError = TEXT("Injected package publication failure for Finare Blueprint transaction test.");
		FinishFailure();
		return false;
	}
	if (bRequiredTargetClassChanged)
	{
		ScriptAsset.Modify();
		ScriptAsset.RequiredTargetClass =
			TSoftClassPtr<UObject>(RequiredTargetClassAfterParentChange);
		if (UPackage* Package = ScriptAsset.GetOutermost())
		{
			Package->SetDirtyFlag(true);
		}
		if (!SaveScriptAsset(ScriptAsset, OutError))
		{
			FinishFailure();
			return false;
		}
	}
	int32 ExternalPublicationWriteCount = 0;
	for (const FFinareExternalPublicationFile& ExternalFile :
	     Options.ExternalPublicationFiles)
	{
		if (!WriteExternalPublicationFile(ExternalFile, OutError))
		{
			FinishFailure();
			return false;
		}
		++ExternalPublicationWriteCount;
		if (Options.FailAfterExternalPublicationWrite != INDEX_NONE &&
			ExternalPublicationWriteCount == Options.FailAfterExternalPublicationWrite)
		{
			OutError = FString::Printf(
				TEXT("Injected external publication failure after %d external file writes."),
				ExternalPublicationWriteCount);
			FinishFailure();
			return false;
		}
	}
	if (bJournalActive)
	{
		FString JournalError;
		if (!ClassOperationJournal::Advance(
			JournalReceipt,
			ClassOperationJournal::EPhase::ExternalPublished,
			JournalError))
		{
			OutError = TEXT("Cannot finalize the parent change recovery journal: ") + JournalError;
			FinishFailure();
			return false;
		}
	}
	if (!ParentTransaction.Finalize(OutError))
	{
		FinishFailure();
		return false;
	}
	if (!CloseJournal())
	{
		FinishFailure();
		return false;
	}
	ParentTransaction.DiscardRollbackAbility();
	DestroyCollectionInstanceOverrides(CollectionInstanceOverrides);
	FCoreUObjectDelegates::OnObjectsReplaced.Remove(ReplacedObjectsHandle);
	return true;
}
