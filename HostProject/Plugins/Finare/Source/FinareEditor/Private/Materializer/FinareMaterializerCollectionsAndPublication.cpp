#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool IsCollectionPin(const FEdGraphPinType& PinType)
	{
		return PinType.IsArray() || PinType.IsSet() || PinType.IsMap();
	}

	bool CaptureCollectionInstanceOverrides(
		UBlueprint& Blueprint,
		const FSyncPlan& Plan,
		TArray<FCollectionInstanceOverrideSnapshot>& OutSnapshots,
		FString& OutError)
	{
		OutSnapshots.Reset();
		OutError.Reset();
		UClass* OldClass = Blueprint.GeneratedClass;
		if (OldClass == nullptr)
		{
			return true;
		}
		UObject* OldCdo = OldClass->GetDefaultObject(false);
		if (OldCdo == nullptr)
		{
			return true;
		}

		TArray<UObject*> Instances;
		GetObjectsOfClass(OldClass, Instances, true, RF_MirroredGarbage);
		for (const FPlannedState& Planned : Plan.States)
		{
			const bool bNewCollection = IsCollectionPin(Planned.Declaration.PinType);
			const FName OldPropertyName = Planned.bExisting
				                              ? Planned.ExistingName
				                              : Planned.Declaration.Name;
			FProperty* Property = FindStateProperty(
				OldClass,
				Planned.Declaration.Id,
				OldPropertyName);
			if (Property == nullptr)
			{
				if (Planned.bExisting)
				{
					OutError = FString::Printf(
						TEXT("Collection state '%s' lost its existing property '%s' before instance preservation."),
						*Planned.Declaration.Name.ToString(),
						*OldPropertyName.ToString());
					return false;
				}
				continue;
			}
			const bool bOldCollection = IsCollectionProperty(Property);
			if (!bNewCollection && !bOldCollection)
			{
				continue;
			}
			const FBPVariableDescription* ExistingVariable = nullptr;
			for (const FBPVariableDescription& Variable : Blueprint.NewVariables)
			{
				if (Variable.VarName == OldPropertyName ||
					(Variable.HasMetaData(StateIdKey) &&
						Variable.GetMetaData(StateIdKey) == Planned.Declaration.SemanticId))
				{
					ExistingVariable = &Variable;
					break;
				}
			}
			const bool bExistingPinCompatible = ExistingVariable != nullptr &&
				ExistingVariable->VarType == Planned.Declaration.PinType;
			for (UObject* Instance : Instances)
			{
				if (Instance == nullptr || Instance == OldCdo ||
					Instance->HasAnyFlags(RF_BeginDestroyed | RF_FinishDestroyed | RF_MirroredGarbage) ||
					!Property->HasAnyPropertyFlags(CPF_Edit))
				{
					continue;
				}
				UClass* InstanceClass = Instance->GetClass();
				if (InstanceClass == nullptr || !InstanceClass->IsChildOf(OldClass) ||
					InstanceClass->HasAnyClassFlags(CLASS_NewerVersionExists | CLASS_Deprecated))
				{
					continue;
				}
				// GetObjectsOfClass(includeDerived=true) also sees skeleton,
				// reinstanced, and other transient generated classes.  Only a
				// class whose Blueprint still points back to this exact generated
				// class represents a live persisted CDO/instance that can carry
				// user defaults.
				UBlueprint* GeneratedBy = Cast<UBlueprint>(InstanceClass->ClassGeneratedBy);
				if (GeneratedBy == nullptr || GeneratedBy->GeneratedClass != InstanceClass)
				{
					continue;
				}
				const bool bDerivedClassDefaultObject =
					Instance->HasAnyFlags(RF_ClassDefaultObject) && InstanceClass != OldClass;
				if (!bDerivedClassDefaultObject && Instance->IsTemplate())
				{
					continue;
				}

				UObject* OldArchetype = Instance->GetArchetype();
				FProperty* ArchetypeProperty = nullptr;
				if (OldArchetype != nullptr && OldArchetype != Instance &&
					OldArchetype->GetClass() != nullptr)
				{
					ArchetypeProperty = FindStateProperty(
						OldArchetype->GetClass(),
						Planned.Declaration.Id,
						OldPropertyName);
				}
				const bool bFollowsArchetype = ArchetypeProperty != nullptr &&
					AreTypedPropertyValuesIdentical(
						Property,
						Instance,
						ArchetypeProperty,
						OldArchetype);
				if (bFollowsArchetype && !bNewCollection)
				{
					continue;
				}
				if (!bFollowsArchetype && (!bNewCollection || !bExistingPinCompatible))
				{
					OutError = FString::Printf(
						TEXT(
							"Collection state '%s' has a whole-value instance override on '%s' but its existing Blueprint pin type is incompatible with the new declaration."),
						*Planned.Declaration.Name.ToString(),
						*Instance->GetPathName());
					return false;
				}
				FCollectionInstanceOverrideSnapshot& Snapshot = OutSnapshots.AddDefaulted_GetRef();
				Snapshot.OldObject = Instance;
				Snapshot.OldObjectRoot = TStrongObjectPtr<UObject>(Instance);
				Snapshot.OldArchetypeRoot = TStrongObjectPtr<UObject>(OldArchetype);
				Snapshot.ObjectIdentity.Capture(Instance);
				Snapshot.bFollowsArchetype = bFollowsArchetype;
				Snapshot.OldPropertyName = OldPropertyName;
				Snapshot.NewPropertyName = Planned.Declaration.Name;
				Snapshot.StateId = Planned.Declaration.Id;
				if (bFollowsArchetype)
				{
					continue;
				}
				if (Snapshot.Value.AddProperty(CollectionSnapshotValueName, Property) !=
					EPropertyBagAlterationResult::Success)
				{
					OutError = FString::Printf(
						TEXT("Collection state '%s' could not own its existing property value."),
						*Planned.Declaration.Name.ToString());
					return false;
				}
				const FPropertyBagPropertyDesc* SnapshotDesc =
					Snapshot.Value.FindPropertyDescByName(CollectionSnapshotValueName);
				if (SnapshotDesc == nullptr || SnapshotDesc->CachedProperty == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Collection state '%s' produced an incomplete override snapshot."),
						*Planned.Declaration.Name.ToString());
					return false;
				}
				CopyTypedPropertyValue(
					SnapshotDesc->CachedProperty,
					Snapshot.Value.GetMutableValue().GetMemory(),
					Property,
					Instance);
			}
		}
		return true;
	}

	bool RestoreCollectionInstanceOverrides(
		TArray<FCollectionInstanceOverrideSnapshot>& Snapshots,
		const FCollectionReplacementMap& ReplacedObjects,
		const bool bRollback,
		FString& OutError)
	{
		struct FRestoreTarget
		{
			FCollectionInstanceOverrideSnapshot* Snapshot = nullptr;
			UObject* Object = nullptr;
			FProperty* Property = nullptr;
			const FProperty* SnapshotProperty = nullptr;
			UObject* Archetype = nullptr;
			const FProperty* ArchetypeProperty = nullptr;
			bool bFollowsArchetype = false;
		};

		TArray<FRestoreTarget> Targets;
		const auto DescribeResolvedObject = [](UObject* Object)
		{
			if (Object == nullptr)
			{
				return FString(TEXT("<null>"));
			}
			const UClass* ObjectClass = Object->GetClass();
			return ObjectClass != nullptr
				       ? FString::Printf(
					       TEXT("%s [%s]"),
					       *Object->GetPathName(),
					       *ObjectClass->GetPathName())
				       : FString::Printf(TEXT("%s [<null-class>]"), *Object->GetPathName());
		};
		for (FCollectionInstanceOverrideSnapshot& Snapshot : Snapshots)
		{
			if (Snapshot.OldObject == nullptr ||
				Snapshot.ObjectIdentity.Key == FObjectKey())
			{
				OutError = TEXT(
					"Collection state override lost its captured owner identity before Blueprint reinstancing.");
				return false;
			}
			if (!Snapshot.bFollowsArchetype && !Snapshot.Value.IsValid())
			{
				OutError = FString::Printf(
					TEXT("Collection state override '%s' lost its typed value before Blueprint reinstancing."),
					*Snapshot.OldPropertyName.ToString());
				return false;
			}
			bool bFoundReplacement = false;
			bool bExplicitNull = false;
			UObject* NewObject = ResolveSnapshotObject(
				Snapshot.ObjectIdentity,
				Snapshot.OldObjectRoot.Get(),
				ReplacedObjects,
				bFoundReplacement,
				&bExplicitNull);
			bool bTerminalFoundReplacement = false;
			bool bTerminalExplicitNull = false;
			UObject* TerminalObject = ResolveReplacedObject(
				Snapshot.ObjectIdentity.Key,
				ReplacedObjects,
				bTerminalFoundReplacement,
				&bTerminalExplicitNull);
			if (!bTerminalFoundReplacement && NewObject != nullptr)
			{
				TerminalObject = NewObject;
			}
			UBlueprint* OwnerBlueprint = Snapshot.ObjectIdentity.OwnerBlueprint.Get();
			UClass* CurrentGeneratedClass = OwnerBlueprint != nullptr
				                                ? OwnerBlueprint->GeneratedClass.Get()
				                                : nullptr;
			const FString OwnerBlueprintPath = OwnerBlueprint != nullptr
				                                   ? OwnerBlueprint->GetPathName()
				                                   : TEXT("<none>");
			const FString CurrentGeneratedClassDescription =
				DescribeResolvedObject(CurrentGeneratedClass);
			const FString TerminalDescription = DescribeResolvedObject(TerminalObject);
			const FReplacementChainDiagnostics ChainDiagnostics = InspectReplacementChain(
				Snapshot.ObjectIdentity.Key,
				ReplacedObjects);
			const TCHAR* ChainState = ChainDiagnostics.bSelfEdge
				                          ? TEXT("self-edge")
				                          : ChainDiagnostics.bCycle
				                          ? TEXT("cycle")
				                          : ChainDiagnostics.bFoundReplacement
				                          ? TEXT("chain")
				                          : TEXT("none");
			if (bExplicitNull)
			{
				OutError = FString::Printf(
					TEXT(
						"Collection state override '%s' lost captured owner '%s' because the engine published an explicit null replacement; terminal=%s; bFoundReplacement=%s; replacementChain=%s; ownerBlueprint='%s'; currentGeneratedClass=%s."),
					*Snapshot.OldPropertyName.ToString(),
					Snapshot.ObjectIdentity.CapturedObjectPath.IsEmpty()
						? TEXT("<unknown>")
						: *Snapshot.ObjectIdentity.CapturedObjectPath,
					*TerminalDescription,
					bFoundReplacement ? TEXT("true") : TEXT("false"),
					ChainState,
					*OwnerBlueprintPath,
					*CurrentGeneratedClassDescription);
				return false;
			}
			if (NewObject == nullptr || NewObject->HasAnyFlags(RF_MirroredGarbage) ||
				NewObject->GetClass() == nullptr)
			{
				OutError = FString::Printf(
					TEXT(
						"Collection state override '%s' lost captured owner '%s' or failed replacement identity during Blueprint reinstancing; terminal=%s; bFoundReplacement=%s; replacementChain=%s; ownerBlueprint='%s'; currentGeneratedClass=%s."),
					*Snapshot.OldPropertyName.ToString(),
					Snapshot.ObjectIdentity.CapturedObjectPath.IsEmpty()
						? TEXT("<unknown>")
						: *Snapshot.ObjectIdentity.CapturedObjectPath,
					*TerminalDescription,
					bFoundReplacement ? TEXT("true") : TEXT("false"),
					ChainState,
					*OwnerBlueprintPath,
					*CurrentGeneratedClassDescription);
				return false;
			}
			const FName TargetName = bRollback
				                         ? Snapshot.OldPropertyName
				                         : Snapshot.NewPropertyName;
			FProperty* NewProperty = FindStateProperty(
				NewObject->GetClass(),
				Snapshot.StateId,
				TargetName);
			if (NewProperty == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Collection state override '%s' could not be restored on '%s' after Blueprint reinstancing."),
					*TargetName.ToString(),
					*NewObject->GetPathName());
				return false;
			}
			if (Snapshot.bFollowsArchetype)
			{
				UObject* NewArchetype = NewObject->GetArchetype();
				FProperty* NewArchetypeProperty = NewArchetype != nullptr
					                                  ? FindStateProperty(
						                                  NewArchetype->GetClass(), Snapshot.StateId, TargetName)
					                                  : nullptr;
				if (NewArchetype == nullptr || NewArchetype == NewObject ||
					NewArchetype->HasAnyFlags(RF_MirroredGarbage | RF_BeginDestroyed | RF_FinishDestroyed) ||
					NewArchetypeProperty == nullptr ||
					!NewProperty->SameType(NewArchetypeProperty) ||
					NewProperty->GetSize() != NewArchetypeProperty->GetSize())
				{
					OutError = FString::Printf(
						TEXT(
							"Collection state follower '%s' could not resolve its final archetype on '%s' after Blueprint reinstancing."),
						*TargetName.ToString(),
						*NewObject->GetPathName());
					return false;
				}
				Targets.Add({
					&Snapshot,
					NewObject,
					NewProperty,
					nullptr,
					NewArchetype,
					NewArchetypeProperty,
					true
				});
				continue;
			}
			const FPropertyBagPropertyDesc* SnapshotDesc =
				Snapshot.Value.FindPropertyDescByName(CollectionSnapshotValueName);
			if (SnapshotDesc == nullptr || SnapshotDesc->CachedProperty == nullptr ||
				!NewProperty->SameType(SnapshotDesc->CachedProperty) ||
				NewProperty->GetSize() != SnapshotDesc->CachedProperty->GetSize())
			{
				OutError = FString::Printf(
					TEXT("Collection state override '%s' could not be restored on '%s' after Blueprint reinstancing."),
					*TargetName.ToString(),
					*NewObject->GetPathName());
				return false;
			}
			Targets.Add({&Snapshot, NewObject, NewProperty, SnapshotDesc->CachedProperty, nullptr, nullptr, false});
		}

		auto GetArchetypeDepth = [](UObject* Object)
		{
			int32 Depth = 0;
			TSet<UObject*> Visited;
			for (UObject* Current = Object != nullptr ? Object->GetArchetype() : nullptr;
			     Current != nullptr && !Visited.Contains(Current) && Depth < 256;
			     Current = Current->GetArchetype())
			{
				Visited.Add(Current);
				++Depth;
			}
			return Depth;
		};
		const auto IsArchetypeOf = [](UObject* Candidate, UObject* Object)
		{
			TSet<UObject*> Visited;
			for (UObject* Current = Object != nullptr ? Object->GetArchetype() : nullptr;
			     Current != nullptr && !Visited.Contains(Current);
			     Current = Current->GetArchetype())
			{
				if (Current == Candidate)
				{
					return true;
				}
				Visited.Add(Current);
			}
			return false;
		};
		Targets.Sort([&GetArchetypeDepth, &IsArchetypeOf](const FRestoreTarget& Left, const FRestoreTarget& Right)
		{
			if (IsArchetypeOf(Left.Object, Right.Object))
			{
				return true;
			}
			if (IsArchetypeOf(Right.Object, Left.Object))
			{
				return false;
			}
			return GetArchetypeDepth(Left.Object) < GetArchetypeDepth(Right.Object);
		});

		const TMap<UObject*, UObject*> FlattenedReplacedObjects =
			FlattenReplacedObjects(ReplacedObjects);
		TArray<TStrongObjectPtr<UPackage>> DerivedPackagesToDirty;
		const auto QueueDerivedPackageDirty = [&DerivedPackagesToDirty](UObject* Object)
		{
			if (Object == nullptr || !Object->HasAnyFlags(RF_ClassDefaultObject) ||
				Object->GetClass() == nullptr || Object->GetClass()->ClassGeneratedBy == nullptr)
			{
				return;
			}
			UPackage* Package = Object->GetOutermost();
			if (Package == nullptr)
			{
				return;
			}
			for (const TStrongObjectPtr<UPackage>& Existing : DerivedPackagesToDirty)
			{
				if (Existing.Get() == Package)
				{
					return;
				}
			}
			DerivedPackagesToDirty.Emplace(Package);
		};
		for (const FRestoreTarget& Target : Targets)
		{
			if (Target.Object == nullptr ||
				Target.Object->HasAnyFlags(RF_MirroredGarbage | RF_BeginDestroyed | RF_FinishDestroyed))
			{
				OutError = FString::Printf(
					TEXT("Collection state override '%s' lost its resolved owner before restore."),
					*Target.Snapshot->OldPropertyName.ToString());
				return false;
			}
			FCollectionInstanceOverrideSnapshot& Snapshot = *Target.Snapshot;
			bool bValueChanged = false;
			if (Target.bFollowsArchetype)
			{
				if (Target.Archetype == nullptr ||
					Target.Archetype->HasAnyFlags(RF_MirroredGarbage | RF_BeginDestroyed | RF_FinishDestroyed))
				{
					OutError = FString::Printf(
						TEXT("Collection state follower '%s' lost its final archetype before restore."),
						*Snapshot.NewPropertyName.ToString());
					return false;
				}
				bValueChanged = !AreTypedPropertyValuesIdentical(
					Target.Property,
					Target.Object,
					Target.ArchetypeProperty,
					Target.Archetype);
				CopyTypedPropertyValue(
					Target.Property,
					Target.Object,
					Target.ArchetypeProperty,
					Target.Archetype);
			}
			else
			{
				void* SnapshotValue = Target.SnapshotProperty->ContainerPtrToValuePtr<void>(
					Snapshot.Value.GetMutableValue().GetMemory());

				// Object/Class leaves need the same old-to-new mapping that Blueprint
				// reinstancing used for the containing instance.  Soft references are
				// handled by the archive as well and remain unloaded.
				if (!ValidateSnapshotReplacementReferences(
					Target.SnapshotProperty,
					SnapshotValue,
					ReplacedObjects,
					FString::Printf(
						TEXT("collection state '%s' on '%s'"),
						*Snapshot.NewPropertyName.ToString(),
						*Target.Object->GetPathName()),
					OutError))
				{
					return false;
				}
				FArchiveReplaceObjectRef<UObject> ReplaceArchive(
					Target.Object,
					FlattenedReplacedObjects,
					EArchiveReplaceObjectFlags::DelayStart);
				FStructuredArchiveFromArchive StructuredArchive(ReplaceArchive);
				Target.SnapshotProperty->SerializeItem(StructuredArchive.GetSlot(), SnapshotValue);
				bValueChanged = !AreTypedPropertyValuesIdentical(
					Target.Property,
					Target.Object,
					Target.SnapshotProperty,
					Snapshot.Value.GetMutableValue().GetMemory());
				CopyTypedPropertyValue(
					Target.Property,
					Target.Object,
					Target.SnapshotProperty,
					Snapshot.Value.GetMutableValue().GetMemory());
			}

			if (const FSetProperty* SetProperty = CastField<FSetProperty>(Target.Property))
			{
				FScriptSetHelper SetHelper(
					SetProperty,
					SetProperty->ContainerPtrToValuePtr<void>(Target.Object));
				SetHelper.Rehash();
			}
			else if (const FMapProperty* MapProperty = CastField<FMapProperty>(Target.Property))
			{
				FScriptMapHelper MapHelper(
					MapProperty,
					MapProperty->ContainerPtrToValuePtr<void>(Target.Object));
				MapHelper.Rehash();
			}

			if (!bRollback && bValueChanged)
			{
				QueueDerivedPackageDirty(Target.Object);
			}
		}
		if (!bRollback)
		{
			for (const TStrongObjectPtr<UPackage>& Package : DerivedPackagesToDirty)
			{
				if (Package.IsValid())
				{
					Package->SetDirtyFlag(true);
				}
			}
		}
		return true;
	}

	void DestroyCollectionInstanceOverrides(
		TArray<FCollectionInstanceOverrideSnapshot>& Snapshots)
	{
		for (FCollectionInstanceOverrideSnapshot& Snapshot : Snapshots)
		{
			// The property descriptor and storage are owned by the independent
			// bag, so their destruction remains valid after Blueprint has freed
			// the old class FFields.
			Snapshot.Value.Reset();
			Snapshot.OldObject = nullptr;
			Snapshot.OldPropertyName = NAME_None;
			Snapshot.NewPropertyName = NAME_None;
			Snapshot.StateId.Invalidate();
			Snapshot.OldObjectRoot.Reset();
			Snapshot.OldArchetypeRoot.Reset();
		}
		Snapshots.Reset();
	}

	FString ResolveConfiguredPath(const FString& ConfiguredPath)
	{
		FString Result = ConfiguredPath;
		Result.TrimStartAndEndInline();
		Result.ReplaceInline(TEXT("{ProjectDir}"), *FPaths::ProjectDir(), ESearchCase::IgnoreCase);
		if (const TSharedPtr<IPlugin> Plugin =
			IPluginManager::Get().FindPlugin(TEXT("Finare")))
		{
			Result.ReplaceInline(
				TEXT("{PluginDir}"),
				*Plugin->GetBaseDir(),
				ESearchCase::IgnoreCase);
		}
		Result = FPaths::ConvertRelativePathToFull(Result);
		FPaths::NormalizeFilename(Result);
		return Result;
	}

	bool SaveBlueprint(UBlueprint& Blueprint, FString& OutError)
	{
		UPackage* Package = Blueprint.GetOutermost();
		if (Package == nullptr || Package == GetTransientPackage() ||
			Package->GetName().StartsWith(TEXT("/Engine/Transient")))
		{
			return true;
		}

		const FString PackageName = Package->GetName();
		const FString Filename = FPackageName::LongPackageNameToFilename(
			PackageName,
			FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		FSavePackageArgs SaveArguments;
		SaveArguments.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArguments.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, &Blueprint, *Filename, SaveArguments))
		{
			OutError = FString::Printf(
				TEXT("Failed to save generated Blueprint '%s' to '%s'."),
				*Blueprint.GetPathName(),
				*Filename);
			return false;
		}
		return true;
	}

	bool BuildDeploymentParentCandidate(
		const UFinareAsset& ScriptAsset,
		const FString& RequiredTargetClassPath,
		FString& OutPath,
		TArray<uint8>& OutContent,
		FString& OutError,
		const TArray<FFinareExternalPublicationFile>* ExistingCandidates)
	{
		OutPath.Reset();
		OutContent.Reset();
		OutError.Reset();
		const FString OnboardingPath = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(
				FPaths::ProjectConfigDir(),
				TEXT("Finare.onboarding.json")));
		FString OnboardingJson;
		if (!FFileHelper::LoadFileToString(OnboardingJson, *OnboardingPath))
		{
			if (!IFileManager::Get().FileExists(*OnboardingPath))
			{
				return true;
			}
			OutError = FString::Printf(TEXT("Cannot read onboarding configuration '%s'."), *OnboardingPath);
			return false;
		}
		TSharedPtr<FJsonObject> Onboarding;
		const TSharedRef<TJsonReader<>> OnboardingReader =
			TJsonReaderFactory<>::Create(OnboardingJson);
		const TSharedPtr<FJsonObject>* Deployment = nullptr;
		FString Manifest;
		if (!FJsonSerializer::Deserialize(OnboardingReader, Onboarding) || !Onboarding.IsValid())
		{
			OutError = FString::Printf(TEXT("Invalid onboarding JSON '%s'."), *OnboardingPath);
			return false;
		}
		if (!Onboarding->TryGetObjectField(TEXT("deployment"), Deployment) ||
			Deployment == nullptr ||
			!(*Deployment)->TryGetStringField(TEXT("manifest"), Manifest) ||
			Manifest.IsEmpty())
		{
			return true;
		}
		OutPath = FPaths::ConvertRelativePathToFull(FPaths::GetPath(OnboardingPath), Manifest);
		FPaths::CollapseRelativeDirectories(OutPath);
		FPaths::NormalizeFilename(OutPath);

		FString DeploymentJson;
		bool bLoadedCandidate = false;
		if (ExistingCandidates != nullptr)
		{
			for (const FFinareExternalPublicationFile& ExistingCandidate : *ExistingCandidates)
			{
				FString ExistingPath = FPaths::ConvertRelativePathToFull(ExistingCandidate.Path);
				FPaths::NormalizeFilename(ExistingPath);
				if (!ExistingPath.Equals(OutPath, ESearchCase::IgnoreCase))
				{
					continue;
				}
				if (bLoadedCandidate)
				{
					OutError = FString::Printf(TEXT("Duplicate deployment publication path '%s'."), *OutPath);
					return false;
				}
				if (ExistingCandidate.Content.IsEmpty())
				{
					OutError = FString::Printf(
						TEXT("The prepared deployment candidate '%s' is not valid UTF-8 JSON."),
						*OutPath);
					return false;
				}
				FFileHelper::BufferToString(
					DeploymentJson,
					ExistingCandidate.Content.GetData(),
					ExistingCandidate.Content.Num());
				if (DeploymentJson.IsEmpty())
				{
					OutError = FString::Printf(
						TEXT("The prepared deployment candidate '%s' is not valid UTF-8 JSON."),
						*OutPath);
					return false;
				}
				bLoadedCandidate = true;
			}
		}
		if (!bLoadedCandidate && !FFileHelper::LoadFileToString(DeploymentJson, *OutPath))
		{
			if (!IFileManager::Get().FileExists(*OutPath))
			{
				OutPath.Reset();
				return true;
			}
			OutError = FString::Printf(
				TEXT("Cannot read deployment manifest '%s' while synchronizing the Actor parent."),
				*OutPath);
			return false;
		}
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(DeploymentJson);
		const TArray<TSharedPtr<FJsonValue>>* Scripts = nullptr;
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() ||
			!Root->TryGetArrayField(TEXT("scripts"), Scripts) || Scripts == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Deployment manifest '%s' has no valid scripts array."),
				*OutPath);
			return false;
		}

		const FString ExpectedAssetPath = ScriptAsset.GetOutermost() != nullptr
			? ScriptAsset.GetOutermost()->GetName()
			: FString();
		const FString ExpectedTypeName = ScriptAsset.ScriptTypeName;
		const FString ExpectedDeclarationAssetPath = ScriptAsset.DeclarationAssetPath;
		const FString ExpectedScriptClassId = TEXT("us_") +
			ScriptAsset.ScriptClassId.ToString(EGuidFormats::Digits).ToLower();
		const FString ExpectedGeneratedClassPath = ScriptAsset.GeneratedClassPath.ToString();
		TSharedPtr<FJsonObject> Match;
		bool bIdentityMismatch = false;
		bool bPackageEntryFound = false;
		for (const TSharedPtr<FJsonValue>& Value : *Scripts)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			FString AssetPath;
			FString TypeName;
			FString DeclarationAssetPath;
			if (Entry.IsValid() && Entry->TryGetStringField(TEXT("assetPath"), AssetPath) &&
				AssetPath == ExpectedAssetPath)
			{
				if (bPackageEntryFound)
				{
					OutError = FString::Printf(TEXT("Deployment manifest '%s' duplicates package '%s'."),
						*OutPath, *ExpectedAssetPath);
					return false;
				}
				bPackageEntryFound = true;
				if (!Entry->TryGetStringField(TEXT("typeName"), TypeName) ||
					TypeName != ExpectedTypeName ||
					!Entry->TryGetStringField(TEXT("declarationAssetPath"), DeclarationAssetPath) ||
					DeclarationAssetPath != ExpectedDeclarationAssetPath)
				{
					bIdentityMismatch = true;
					continue;
				}
				FString ExistingClassId;
				FString ExistingGeneratedClassPath;
				const bool bHasClassId = Entry->TryGetStringField(TEXT("scriptClassId"), ExistingClassId);
				const bool bHasGeneratedClassPath = Entry->TryGetStringField(
					TEXT("generatedClassPath"), ExistingGeneratedClassPath);
				if ((bHasClassId && ExistingClassId != ExpectedScriptClassId) ||
					(bHasGeneratedClassPath && ExistingGeneratedClassPath != ExpectedGeneratedClassPath))
				{
					bIdentityMismatch = true;
					continue;
				}
				if (Match.IsValid())
				{
					OutError = FString::Printf(
						TEXT("Deployment manifest '%s' contains duplicate entries for '%s' (%s)."),
						*OutPath,
						*ExpectedAssetPath,
						*ExpectedTypeName);
					return false;
				}
				Match = Entry;
			}
		}
		if (!Match.IsValid())
		{
			if (!bPackageEntryFound)
			{
				OutPath.Reset();
				return true;
			}
			if (bIdentityMismatch)
			{
				OutError = FString::Printf(
					TEXT("Deployment manifest '%s' has no stable identity match for Script Asset '%s' (%s)."),
					*OutPath,
					*ExpectedAssetPath,
					*ExpectedTypeName);
			}
			else
			{
				OutError = FString::Printf(
					TEXT("Deployment manifest '%s' has no entry for Script Asset '%s' (%s)."),
					*OutPath,
					*ExpectedAssetPath,
					*ExpectedTypeName);
			}
			return false;
		}
		FString ExistingRequiredTargetClass;
		if (Match->TryGetStringField(TEXT("requiredTargetClass"), ExistingRequiredTargetClass) &&
			ExistingRequiredTargetClass == RequiredTargetClassPath)
		{
			OutPath.Reset();
			return true;
		}
		Match->SetStringField(TEXT("requiredTargetClass"), RequiredTargetClassPath);

		FString CandidateJson;
		const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&CandidateJson);
		if (!FJsonSerializer::Serialize(Root.ToSharedRef(), Writer))
		{
			OutError = FString::Printf(
				TEXT("Deployment manifest '%s' could not be serialized after the Actor parent update."),
				*OutPath);
			return false;
		}
		CandidateJson.AppendChar(TEXT('\n'));
		FTCHARToUTF8 Utf8(*CandidateJson);
		OutContent.Append(
			reinterpret_cast<const uint8*>(Utf8.Get()),
			Utf8.Length());
		return true;
	}

	bool SaveScriptAsset(UFinareAsset& ScriptAsset, FString& OutError)
	{
		UPackage* Package = ScriptAsset.GetOutermost();
		if (Package == nullptr || Package == GetTransientPackage() ||
			Package->GetName().StartsWith(TEXT("/Engine/Transient")))
		{
			return true;
		}

		const FString PackageName = Package->GetName();
		const FString Filename = FPackageName::LongPackageNameToFilename(
			PackageName,
			FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		FSavePackageArgs SaveArguments;
		SaveArguments.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArguments.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, &ScriptAsset, *Filename, SaveArguments))
		{
			OutError = FString::Printf(
				TEXT("Failed to save Finare Script Asset '%s' to '%s'."),
				*ScriptAsset.GetPathName(),
				*Filename);
			return false;
		}
		return true;
	}

	bool ResolveExternalPublicationPath(
		const FString& InputPath,
		FString& OutPath,
		FString& OutError)
	{
		if (InputPath.IsEmpty() || FPaths::IsRelative(InputPath))
		{
			OutError = FString::Printf(
				TEXT("The native publication output path '%s' must be a non-empty absolute path."),
				*InputPath);
			return false;
		}

		OutPath = FPaths::ConvertRelativePathToFull(InputPath);
		FPaths::NormalizeFilename(OutPath);
		if (OutPath.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("The native publication output path '%s' is invalid."),
				*InputPath);
			return false;
		}
		return true;
	}

	bool WriteExternalPublicationFile(
		const FFinareExternalPublicationFile& File,
		FString& OutError)
	{
		FString AbsolutePath;
		if (!ResolveExternalPublicationPath(File.Path, AbsolutePath, OutError))
		{
			return false;
		}
		IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
		if (PlatformFile.FileExists(*AbsolutePath) && PlatformFile.IsReadOnly(*AbsolutePath))
		{
			OutError = FString::Printf(
				TEXT("The native publication output '%s' is read-only and cannot be overwritten."),
				*AbsolutePath);
			return false;
		}

		const FString TemporaryPath = FString::Printf(
			TEXT("%s.finare-publication.%s.tmp"),
			*AbsolutePath,
			*FGuid::NewGuid().ToString(EGuidFormats::Digits));
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(AbsolutePath), true);
		if (!FFileHelper::SaveArrayToFile(File.Content, *TemporaryPath))
		{
			IFileManager::Get().Delete(*TemporaryPath, false, true);
			OutError = FString::Printf(
				TEXT("Cannot write prepared native publication '%s'."),
				*AbsolutePath);
			return false;
		}
		if (!IFileManager::Get().Move(*AbsolutePath, *TemporaryPath, true, false, false, true))
		{
			IFileManager::Get().Delete(*TemporaryPath, false, true);
			OutError = FString::Printf(
				TEXT("Cannot publish prepared native output '%s'."),
				*AbsolutePath);
			return false;
		}
		return true;
	}
}
