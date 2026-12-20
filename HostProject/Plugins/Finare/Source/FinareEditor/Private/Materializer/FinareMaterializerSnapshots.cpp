#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool ReadJsonNumberToken(const TSharedPtr<FJsonValue>& Value, FString& OutToken)
	{
		return Value.IsValid() && Value->Type == EJson::Number &&
			Value->TryGetString(OutToken) && !OutToken.IsEmpty();
	}

	bool IsJsonIntegerToken(const FString& Token)
	{
		int32 Start = Token.StartsWith(TEXT("-")) ? 1 : 0;
		if (Start == Token.Len() || (Token[Start] == TEXT('0') && Token.Len() > Start + 1))
		{
			return false;
		}
		for (int32 Index = Start; Index < Token.Len(); ++Index)
		{
			if (Token[Index] < TEXT('0') || Token[Index] > TEXT('9'))
			{
				return false;
			}
		}
		return true;
	}

	bool ParseJsonInt64(const TSharedPtr<FJsonValue>& Value, int64& OutValue)
	{
		FString Token;
		if (!ReadJsonNumberToken(Value, Token) || !IsJsonIntegerToken(Token))
		{
			return false;
		}
		const bool bNegative = Token.StartsWith(TEXT("-"));
		const int32 Start = bNegative ? 1 : 0;
		const uint64 Limit = bNegative ? static_cast<uint64>(MAX_int64) + 1ull : static_cast<uint64>(MAX_int64);
		uint64 Magnitude = 0;
		for (int32 Index = Start; Index < Token.Len(); ++Index)
		{
			const uint64 Digit = static_cast<uint64>(Token[Index] - TEXT('0'));
			if (Magnitude > (Limit - Digit) / 10ull)
			{
				return false;
			}
			Magnitude = Magnitude * 10ull + Digit;
		}
		if (bNegative && Magnitude == static_cast<uint64>(MAX_int64) + 1ull)
		{
			OutValue = MIN_int64;
		}
		else if (bNegative)
		{
			OutValue = -static_cast<int64>(Magnitude);
		}
		else
		{
			OutValue = static_cast<int64>(Magnitude);
		}
		return true;
	}

	bool ParseJsonDouble(const TSharedPtr<FJsonValue>& Value, double& OutValue)
	{
		FString Token;
		return ReadJsonNumberToken(Value, Token) && LexTryParseString(OutValue, *Token) &&
			FMath::IsFinite(OutValue);
	}

	bool CaptureParentDefaultOverrides(
		const UBlueprint& Blueprint,
		UClass* OriginalParent,
		UClass* RequestedParent,
		TArray<FParentDefaultOverrideSnapshot>& OutSnapshots,
		FString& OutError)
	{
		OutSnapshots.Reset();
		if (Blueprint.GeneratedClass == nullptr || OriginalParent == nullptr ||
			RequestedParent == nullptr)
		{
			OutError.Reset();
			return true;
		}

		TArray<UObject*> Objects;
		GetObjectsOfClass(Blueprint.GeneratedClass, Objects, true, RF_MirroredGarbage);
		for (UObject* Object : Objects)
		{
			if (Object == nullptr ||
				Object->HasAnyFlags(RF_BeginDestroyed | RF_FinishDestroyed | RF_MirroredGarbage) ||
				Object->GetClass() == nullptr ||
				!Object->GetClass()->IsChildOf(Blueprint.GeneratedClass))
			{
				continue;
			}
			UBlueprint* GeneratedBy = Cast<UBlueprint>(Object->GetClass()->ClassGeneratedBy);
			if (GeneratedBy == nullptr || GeneratedBy->GeneratedClass != Object->GetClass())
			{
				continue;
			}
			const bool bRootClassDefaultObject =
				Object == Blueprint.GeneratedClass->GetDefaultObject(false);
			const bool bDerivedClassDefaultObject =
				Object->HasAnyFlags(RF_ClassDefaultObject) && Object->GetClass() != Blueprint.GeneratedClass;
			if (!bRootClassDefaultObject && !bDerivedClassDefaultObject && Object->IsTemplate())
			{
				continue;
			}
			UObject* OldArchetype = Object->GetArchetype();
			if (OldArchetype == nullptr || OldArchetype == Object ||
				OldArchetype->GetClass() == nullptr)
			{
				continue;
			}

			for (TFieldIterator<FProperty> It(
				     OriginalParent,
				     EFieldIteratorFlags::IncludeSuper);
			     It;
			     ++It)
			{
				FProperty* OldProperty = *It;
				if (OldProperty == nullptr ||
					OldProperty->HasAnyPropertyFlags(CPF_Transient | CPF_EditConst) ||
					!OldProperty->HasAnyPropertyFlags(CPF_Edit))
				{
					continue;
				}
				FProperty* ObjectProperty = FindFProperty<FProperty>(
					Object->GetClass(),
					OldProperty->GetFName());
				FProperty* ArchetypeProperty = FindFProperty<FProperty>(
					OldArchetype->GetClass(),
					OldProperty->GetFName());
				if (ObjectProperty == nullptr || ArchetypeProperty == nullptr ||
					!ArePropertiesExactlyCompatible(ObjectProperty, ArchetypeProperty) ||
					!ArePropertiesExactlyCompatible(ObjectProperty, OldProperty))
				{
					continue;
				}

				const bool bFollowsArchetype = AreTypedPropertyValuesIdentical(
					ObjectProperty,
					Object,
					ArchetypeProperty,
					OldArchetype);
				FProperty* NewProperty = FindFProperty<FProperty>(
					RequestedParent,
					OldProperty->GetFName());
				if (NewProperty == nullptr ||
					!ArePropertiesExactlyCompatible(OldProperty, NewProperty))
				{
					if (!bFollowsArchetype)
					{
						OutError = FString::Printf(
							TEXT(
								"Inherited property '%s' has an explicit value on '%s' but the requested parent removed or changed its reflected type."),
							*OldProperty->GetName(),
							*Object->GetPathName());
						return false;
					}
					continue;
				}
				FParentDefaultOverrideSnapshot& Snapshot = OutSnapshots.AddDefaulted_GetRef();
				Snapshot.OldObject = Object;
				Snapshot.OldObjectRoot = TStrongObjectPtr<UObject>(Object);
				Snapshot.OldArchetypeRoot = TStrongObjectPtr<UObject>(OldArchetype);
				Snapshot.ObjectIdentity.Capture(Object);
				Snapshot.bFollowsArchetype = bFollowsArchetype;
				Snapshot.PropertyName = OldProperty->GetFName();
				if (bFollowsArchetype)
				{
					continue;
				}
				if (Snapshot.Value.AddProperty(CollectionSnapshotValueName, OldProperty) !=
					EPropertyBagAlterationResult::Success)
				{
					OutError = FString::Printf(
						TEXT("Inherited property '%s' on '%s' cannot be represented by a typed preservation snapshot."),
						*OldProperty->GetName(),
						*Object->GetPathName());
					return false;
				}
				const FPropertyBagPropertyDesc* SnapshotDesc =
					Snapshot.Value.FindPropertyDescByName(CollectionSnapshotValueName);
				if (SnapshotDesc == nullptr || SnapshotDesc->CachedProperty == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Inherited property '%s' produced an incomplete typed preservation snapshot."),
						*OldProperty->GetName());
					return false;
				}
				CopyTypedPropertyValue(
					SnapshotDesc->CachedProperty,
					Snapshot.Value.GetMutableValue().GetMemory(),
					OldProperty,
					Object);
			}
		}
		OutError.Reset();
		return true;
	}

	bool RestoreParentDefaultOverrides(
		TArray<FParentDefaultOverrideSnapshot>& Snapshots,
		const FCollectionReplacementMap& ReplacedObjects,
		FString& OutError)
	{
		const TMap<UObject*, UObject*> FlattenedReplacedObjects =
			FlattenReplacedObjects(ReplacedObjects);
		const auto ResolveSnapshotTarget =
			[&ReplacedObjects](FParentDefaultOverrideSnapshot& Snapshot, bool& bFoundReplacement)
		{
			UObject* NewObject = ResolveSnapshotObject(
				Snapshot.ObjectIdentity,
				Snapshot.OldObjectRoot.Get(),
				ReplacedObjects,
				bFoundReplacement);
			return NewObject;
		};
		const auto GetArchetypeDepth = [](UObject* Object)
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
		TArray<int32> SnapshotOrder;
		SnapshotOrder.Reserve(Snapshots.Num());
		for (int32 Index = 0; Index < Snapshots.Num(); ++Index)
		{
			SnapshotOrder.Add(Index);
		}
		SnapshotOrder.Sort(
			[&Snapshots, &ResolveSnapshotTarget, &GetArchetypeDepth](int32 Left, int32 Right)
			{
				bool bLeftReplaced = false;
				bool bRightReplaced = false;
				const int32 LeftDepth = GetArchetypeDepth(
					ResolveSnapshotTarget(Snapshots[Left], bLeftReplaced));
				const int32 RightDepth = GetArchetypeDepth(
					ResolveSnapshotTarget(Snapshots[Right], bRightReplaced));
				return LeftDepth == RightDepth ? Left < Right : LeftDepth < RightDepth;
			});
		for (const int32 SnapshotIndex : SnapshotOrder)
		{
			FParentDefaultOverrideSnapshot& Snapshot = Snapshots[SnapshotIndex];
			bool bFoundReplacement = false;
			UObject* NewObject = ResolveSnapshotTarget(Snapshot, bFoundReplacement);
			if (NewObject == nullptr ||
				NewObject->HasAnyFlags(RF_MirroredGarbage | RF_BeginDestroyed | RF_FinishDestroyed) ||
				NewObject->GetClass() == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Inherited property '%s' lost its snapshotted owner during Blueprint reinstancing."),
					*Snapshot.PropertyName.ToString());
				return false;
			}
			FProperty* NewProperty = FindFProperty<FProperty>(
				NewObject->GetClass(),
				Snapshot.PropertyName);
			if (NewProperty == nullptr)
			{
				if (Snapshot.bFollowsArchetype)
				{
					continue;
				}
				OutError = FString::Printf(
					TEXT("Inherited property '%s' could not be restored on '%s' after Blueprint reinstancing."),
					*Snapshot.PropertyName.ToString(),
					*NewObject->GetPathName());
				return false;
			}
			UObject* NewArchetype = NewObject->GetArchetype();
			FProperty* NewArchetypeProperty = NewArchetype != nullptr && NewArchetype != NewObject
				                                  ? FindFProperty<FProperty>(
					                                  NewArchetype->GetClass(), Snapshot.PropertyName)
				                                  : nullptr;
			if (NewArchetype == nullptr || NewArchetypeProperty == nullptr ||
				!ArePropertiesExactlyCompatible(NewProperty, NewArchetypeProperty))
			{
				OutError = FString::Printf(
					TEXT("Inherited property '%s' lost its immediate archetype on '%s' after Blueprint reinstancing."),
					*Snapshot.PropertyName.ToString(),
					*NewObject->GetPathName());
				return false;
			}
			void* NewValue = NewProperty->ContainerPtrToValuePtr<void>(NewObject);
			if (Snapshot.bFollowsArchetype)
			{
				CopyTypedPropertyValue(
					NewProperty,
					NewObject,
					NewArchetypeProperty,
					NewArchetype);
			}
			else
			{
				const FPropertyBagPropertyDesc* SnapshotDesc =
					Snapshot.Value.FindPropertyDescByName(CollectionSnapshotValueName);
				if (SnapshotDesc == nullptr || SnapshotDesc->CachedProperty == nullptr ||
					!ArePropertiesExactlyCompatible(NewProperty, SnapshotDesc->CachedProperty))
				{
					OutError = FString::Printf(
						TEXT("Inherited property '%s' changed reflected identity while restoring '%s'."),
						*Snapshot.PropertyName.ToString(),
						*NewObject->GetPathName());
					return false;
				}
				void* SnapshotValue = SnapshotDesc->CachedProperty->ContainerPtrToValuePtr<void>(
					Snapshot.Value.GetMutableValue().GetMemory());
				if (!ValidateSnapshotReplacementReferences(
					SnapshotDesc->CachedProperty,
					SnapshotValue,
					ReplacedObjects,
					FString::Printf(
						TEXT("inherited property '%s' on '%s'"),
						*Snapshot.PropertyName.ToString(),
						*NewObject->GetPathName()),
					OutError))
				{
					return false;
				}
				FArchiveReplaceObjectRef<UObject> ReplaceArchive(
					NewObject,
					FlattenedReplacedObjects,
					EArchiveReplaceObjectFlags::DelayStart);
				FStructuredArchiveFromArchive StructuredArchive(ReplaceArchive);
				SnapshotDesc->CachedProperty->SerializeItem(StructuredArchive.GetSlot(), SnapshotValue);
				CopyTypedPropertyValue(
					NewProperty,
					NewObject,
					SnapshotDesc->CachedProperty,
					Snapshot.Value.GetMutableValue().GetMemory());
			}
			if (const FSetProperty* SetProperty = CastField<FSetProperty>(NewProperty))
			{
				FScriptSetHelper SetHelper(SetProperty, NewValue);
				SetHelper.Rehash();
			}
			else if (const FMapProperty* MapProperty = CastField<FMapProperty>(NewProperty))
			{
				FScriptMapHelper MapHelper(MapProperty, NewValue);
				MapHelper.Rehash();
			}
		}
		OutError.Reset();
		return true;
	}

	UFinareComponent* FindManagedScriptComponent(UClass* GeneratedClass)
	{
		if (GeneratedClass == nullptr)
		{
			return nullptr;
		}
		if (AFinareActor* ActorDefaults =
			Cast<AFinareActor>(GeneratedClass->GetDefaultObject()))
		{
			return ActorDefaults->ScriptComponent;
		}
		if (Cast<UFinareComponent>(GeneratedClass->GetDefaultObject()) != nullptr)
		{
			return Cast<UFinareComponent>(GeneratedClass->GetDefaultObject());
		}

		// A managed Actor whose explicit parent is an ordinary AActor owns its
		// carrier through SCS.  The ordinary AActor CDO does not necessarily
		// instantiate SCS components, so use the exact generated SCS template as
		// the authoring owner.  Runtime instances resolve the same template via
		// their archetype.
		UBlueprintGeneratedClass* BlueprintGeneratedClass =
			Cast<UBlueprintGeneratedClass>(GeneratedClass);
		UActorComponent* ExpectedTemplate = nullptr;
		for (UBlueprintGeneratedClass* CurrentClass = BlueprintGeneratedClass;
			CurrentClass != nullptr && ExpectedTemplate == nullptr;
			CurrentClass = Cast<UBlueprintGeneratedClass>(CurrentClass->GetSuperClass()))
		{
			if (CurrentClass->SimpleConstructionScript == nullptr)
			{
				continue;
			}
			if (USCS_Node* Node = CurrentClass->SimpleConstructionScript->FindSCSNode(
				TEXT("UnifiedScript")))
			{
				ExpectedTemplate = Node->GetActualComponentTemplate(BlueprintGeneratedClass);
				if (ExpectedTemplate == nullptr)
				{
					ExpectedTemplate = Node->ComponentTemplate;
				}
			}
		}
		return Cast<UFinareComponent>(ExpectedTemplate);
	}

	UFinareComponent* FindManagedScriptComponentTemplate(UBlueprint& Blueprint)
	{
		UBlueprintGeneratedClass* GeneratedClass =
			Cast<UBlueprintGeneratedClass>(Blueprint.GeneratedClass);
		if (GeneratedClass == nullptr)
		{
			return nullptr;
		}
		for (UBlueprintGeneratedClass* CurrentClass = GeneratedClass;
			CurrentClass != nullptr;
			CurrentClass = Cast<UBlueprintGeneratedClass>(CurrentClass->GetSuperClass()))
		{
			if (CurrentClass->SimpleConstructionScript == nullptr)
			{
				continue;
			}
			USCS_Node* Node = CurrentClass->SimpleConstructionScript->FindSCSNode(
				TEXT("UnifiedScript"));
			if (Node != nullptr && Node->ComponentTemplate != nullptr)
			{
				if (UFinareComponent* Template = Cast<UFinareComponent>(
						Node->GetActualComponentTemplate(GeneratedClass)))
				{
					return Template;
				}
			}
		}
		return nullptr;
	}

	bool CopyScriptComponentConfiguration(
		const UFinareComponent& Source,
		UFinareComponent& Destination)
	{
		if (&Source == &Destination)
		{
			return true;
		}
		if (Source.GetClass() != Destination.GetClass())
		{
			return false;
		}
		for (TFieldIterator<FProperty> It(
				 Source.GetClass(),
				 EFieldIteratorFlags::IncludeSuper);
			 It;
			 ++It)
		{
			FProperty* Property = *It;
			if (Property == nullptr ||
				Property->HasAnyPropertyFlags(
					CPF_Transient | CPF_DuplicateTransient | CPF_EditConst) ||
				!Property->HasAnyPropertyFlags(CPF_Edit))
			{
				continue;
			}
			Property->CopyCompleteValue_InContainer(&Destination, &Source);
		}
		// Override IDs are persistent authoring metadata but intentionally are
		// not editable reflected properties.  Preserve them explicitly when the
		// legacy native carrier becomes an SCS template (or is restored).
		Destination.CopyScriptStateOverrideMetadata(Source);
		return true;
	}

	bool IsOrdinaryActorParent(const UClass* ParentClass)
	{
		return ParentClass != nullptr &&
			ParentClass->IsChildOf(AActor::StaticClass()) &&
			!ParentClass->IsChildOf(AFinareActor::StaticClass());
	}

	bool EnsureOrdinaryActorScriptComponent(
		UBlueprint& Blueprint,
		UFinareAsset& ScriptAsset,
		UFinareComponent* ExistingComponent,
		FString& OutError)
	{
		if (Blueprint.SimpleConstructionScript == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' has no SimpleConstructionScript for its managed Actor carrier."),
				*Blueprint.GetPathName());
			return false;
		}
		USCS_Node* Node = Blueprint.SimpleConstructionScript->FindSCSNode(
			TEXT("UnifiedScript"));
		bool bNewTemplate = false;
		UFinareComponent* Template = Node != nullptr
			                             ? Cast<UFinareComponent>(Node->ComponentTemplate)
			                             : nullptr;
		if (Node != nullptr && Template == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' already uses reserved SCS carrier name 'UnifiedScript' for a different component."),
				*Blueprint.GetPathName());
			return false;
		}
		if (Node == nullptr)
		{
			// A child Blueprint must override an inherited carrier through UE's
			// component handler.  A second local SCS node would shadow the parent
			// and make its template the wrong owner for this Script Asset.
			USCS_Node* InheritedNode = nullptr;
			for (UBlueprintGeneratedClass* CurrentClass =
					Cast<UBlueprintGeneratedClass>(Blueprint.GeneratedClass);
				CurrentClass != nullptr && InheritedNode == nullptr;
				CurrentClass = Cast<UBlueprintGeneratedClass>(CurrentClass->GetSuperClass()))
			{
				if (CurrentClass == Blueprint.GeneratedClass ||
					CurrentClass->SimpleConstructionScript == nullptr)
				{
					continue;
				}
				InheritedNode = CurrentClass->SimpleConstructionScript->FindSCSNode(
					TEXT("UnifiedScript"));
			}
			if (InheritedNode != nullptr)
			{
				UInheritableComponentHandler* Handler =
					Blueprint.GetInheritableComponentHandler(true);
				if (Handler == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Blueprint '%s' could not create its inherited SCS carrier override handler."),
						*Blueprint.GetPathName());
					return false;
				}
				const FComponentKey Key(InheritedNode);
				Handler->Modify();
				Template = Cast<UFinareComponent>(
					Handler->GetOverridenComponentTemplate(Key));
				if (Template == nullptr)
				{
					Template = Cast<UFinareComponent>(
						Handler->CreateOverridenComponentTemplate(Key));
					bNewTemplate = Template != nullptr;
				}
				if (Template == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Blueprint '%s' could not create its inherited SCS carrier override."),
						*Blueprint.GetPathName());
					return false;
				}
			}
			else
			{
				Node = Blueprint.SimpleConstructionScript->CreateNode(
					UFinareComponent::StaticClass(),
					TEXT("UnifiedScript"));
				if (Node == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Blueprint '%s' could not create its managed Actor SCS carrier."),
						*Blueprint.GetPathName());
					return false;
				}
				Blueprint.SimpleConstructionScript->AddNode(Node);
				if (Node->GetVariableName() != FName(TEXT("UnifiedScript")))
				{
					Blueprint.SimpleConstructionScript->RemoveNode(Node, false);
					OutError = FString::Printf(
						TEXT("Blueprint '%s' could not reserve the exact SCS carrier name 'UnifiedScript'; generated '%s' instead."),
						*Blueprint.GetPathName(),
						*Node->GetVariableName().ToString());
					return false;
				}
				Template = Cast<UFinareComponent>(Node->ComponentTemplate);
				bNewTemplate = Template != nullptr;
			}
		}
		if (Template == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' created an invalid managed Actor SCS carrier template."),
				*Blueprint.GetPathName());
			return false;
		}
		if (!bNewTemplate && Template->ScriptAsset.Get() != &ScriptAsset)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' SCS carrier 'UnifiedScript' is owned by another Script Asset."),
				*Blueprint.GetPathName());
			return false;
		}
		Template->Modify();
		if (ExistingComponent != nullptr && ExistingComponent != Template &&
			!CopyScriptComponentConfiguration(*ExistingComponent, *Template))
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' could not migrate its managed Actor carrier configuration into SCS."),
				*Blueprint.GetPathName());
			return false;
		}
		Template->ScriptAsset = &ScriptAsset;
		Blueprint.SimpleConstructionScript->ValidateSceneRootNodes();
		OutError.Reset();
		return true;
	}

	bool RemoveOrdinaryActorScriptComponent(
		UBlueprint& Blueprint,
		const UFinareAsset& ScriptAsset,
		FString& OutError)
	{
		if (Blueprint.SimpleConstructionScript == nullptr)
		{
			OutError.Reset();
			return true;
		}
		USCS_Node* Node = Blueprint.SimpleConstructionScript->FindSCSNode(
			TEXT("UnifiedScript"));
		if (Node != nullptr)
		{
			const UFinareComponent* Template = Cast<UFinareComponent>(Node->ComponentTemplate);
			if (Template == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Blueprint '%s' reserves SCS name 'UnifiedScript' for a non-Finare component."),
					*Blueprint.GetPathName());
				return false;
			}
			if (Template->ScriptAsset.Get() != &ScriptAsset)
			{
				OutError = FString::Printf(
					TEXT("Blueprint '%s' SCS carrier 'UnifiedScript' is owned by another Script Asset."),
					*Blueprint.GetPathName());
				return false;
			}
			Blueprint.SimpleConstructionScript->RemoveNode(Node, false);
			OutError.Reset();
			return true;
		}

		// An inherited carrier is represented by this Blueprint's override
		// record, if one exists.  Remove only that record and preserve the parent
		// SCS node for other generated classes.
		USCS_Node* InheritedNode = nullptr;
		for (UBlueprintGeneratedClass* CurrentClass =
				Cast<UBlueprintGeneratedClass>(Blueprint.GeneratedClass);
			CurrentClass != nullptr && InheritedNode == nullptr;
			CurrentClass = Cast<UBlueprintGeneratedClass>(CurrentClass->GetSuperClass()))
		{
			if (CurrentClass == Blueprint.GeneratedClass ||
				CurrentClass->SimpleConstructionScript == nullptr)
			{
				continue;
			}
			InheritedNode = CurrentClass->SimpleConstructionScript->FindSCSNode(
				TEXT("UnifiedScript"));
		}
		if (InheritedNode != nullptr)
		{
			if (UInheritableComponentHandler* Handler =
					Blueprint.GetInheritableComponentHandler(false))
			{
				const UFinareComponent* Template = Cast<UFinareComponent>(
					Handler->GetOverridenComponentTemplate(FComponentKey(InheritedNode)));
				if (Template != nullptr && Template->ScriptAsset.Get() != &ScriptAsset)
				{
					OutError = FString::Printf(
						TEXT("Blueprint '%s' inherited SCS carrier 'UnifiedScript' is owned by another Script Asset."),
						*Blueprint.GetPathName());
					return false;
				}
				Handler->Modify();
				Handler->RemoveOverridenComponentTemplate(FComponentKey(InheritedNode));
			}
		}
		OutError.Reset();
		return true;
	}

	bool ValidateScriptComponentIdentity(
		const UBlueprint& Blueprint,
		UFinareComponent* Component,
		const UClass* ExpectedComponentClass,
		FString& OutError)
	{
		UClass* GeneratedClass = Blueprint.GeneratedClass;
		UObject* CurrentCdo = GeneratedClass != nullptr
			                      ? GeneratedClass->GetDefaultObject(false)
			                      : nullptr;
		const bool bComponentIsClassDefaultObject = Component != nullptr && Component == CurrentCdo;
		const bool bClassIdentityMatches = bComponentIsClassDefaultObject
			                                   ? Component->GetClass() == GeneratedClass &&
			                                   GeneratedClass->ClassGeneratedBy == &Blueprint
			                                   : ExpectedComponentClass != nullptr &&
			                                   Component != nullptr && Component->GetClass() == ExpectedComponentClass;
		if (GeneratedClass == nullptr || CurrentCdo == nullptr || Component == nullptr ||
			!bClassIdentityMatches)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' could not resolve the exact managed ScriptComponent class identity."),
				*Blueprint.GetPathName());
			return false;
		}

		const bool bOrdinaryActor =
			GeneratedClass->GetSuperClass() != nullptr &&
			IsOrdinaryActorParent(GeneratedClass->GetSuperClass());
		const UFinareComponent* ExpectedTemplate = bOrdinaryActor
			? FindManagedScriptComponentTemplate(const_cast<UBlueprint&>(Blueprint))
			: nullptr;
		UObject* ExpectedOuter = bComponentIsClassDefaultObject
			                         ? GeneratedClass->GetOuter()
			                         : (bOrdinaryActor
				                         ? GeneratedClass
				                         : CurrentCdo);
		if (Component->GetOuter() != ExpectedOuter)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' changed the managed ScriptComponent outer from its CDO owner."),
				*Blueprint.GetPathName());
			return false;
		}

		// During preflight PrepareParentChange updates Blueprint.ParentClass before
		// the duplicate GeneratedClass is compiled.  The existing generated
		// hierarchy is therefore the only valid capture baseline; after compile
		// its SuperClass reflects the prospective parent for exact restore checks.
		UFinareComponent* ExpectedArchetype = bOrdinaryActor
			? (Blueprint.SimpleConstructionScript != nullptr &&
				Blueprint.SimpleConstructionScript->FindSCSNode(TEXT("UnifiedScript")) != nullptr
				? Component->GetClass()->GetDefaultObject<UFinareComponent>()
				: FindManagedScriptComponent(GeneratedClass->GetSuperClass()))
			: FindManagedScriptComponent(GeneratedClass->GetSuperClass());
		if (Component->GetArchetype() != ExpectedArchetype)
		{
			OutError = FString::Printf(
				TEXT("Blueprint '%s' changed the managed ScriptComponent immediate archetype identity."),
				*Blueprint.GetPathName());
			return false;
		}
		if (bOrdinaryActor)
		{
			if (ExpectedTemplate == nullptr || Component != ExpectedTemplate)
			{
				OutError = FString::Printf(
					TEXT("Blueprint '%s' changed the managed Actor SCS carrier template identity."),
					*Blueprint.GetPathName());
				return false;
			}
		}
		OutError.Reset();
		return true;
	}

	bool CaptureScriptComponentOwner(
		const UBlueprint& Blueprint,
		FScriptComponentOwnerSnapshot& OutSnapshot,
		FString& OutError)
	{
		OutSnapshot = FScriptComponentOwnerSnapshot();
		OutSnapshot.OwnerBlueprint.Reset(const_cast<UBlueprint*>(&Blueprint));
		UFinareComponent* Component = FindManagedScriptComponent(Blueprint.GeneratedClass);
		if (Component == nullptr)
		{
			OutError.Reset();
			return true;
		}
		// GetActualComponentTemplate returns the parent template when this
		// Blueprint has no inheritable-component override.  It is not owned by
		// this authoring object and must never be restored through the child.
		if (IsOrdinaryActorParent(Blueprint.GeneratedClass != nullptr
			? Blueprint.GeneratedClass->GetSuperClass()
			: nullptr) &&
			Component->GetOuter() != Blueprint.GeneratedClass)
		{
			OutError.Reset();
			return true;
		}
		OutSnapshot.bHadComponent = true;
		OutSnapshot.ComponentRoot.Reset(Component);
		OutSnapshot.ComponentClass.Reset(Component->GetClass());
		OutSnapshot.ScriptAsset.Reset(Component->ScriptAsset.Get());
		OutSnapshot.ScriptAssetPath = Component->ScriptAssetPath;
		Component->GetScriptStateOverrideMetadata(
			OutSnapshot.ScriptStateOverrideIds,
			OutSnapshot.bScriptStateOverrideBaselineInitialized);
		if (!ValidateScriptComponentIdentity(
			Blueprint,
			Component,
			OutSnapshot.ComponentClass.Get(),
			OutError))
		{
			return false;
		}
		UObject* OldArchetype = Component->GetArchetype();
		for (TFieldIterator<FProperty> It(
			     Component->GetClass(),
			     EFieldIteratorFlags::IncludeSuper);
		     It;
		     ++It)
		{
			FProperty* Property = *It;
			if (Property == nullptr ||
				Property->HasAnyPropertyFlags(CPF_Transient | CPF_EditConst) ||
				!Property->HasAnyPropertyFlags(CPF_Edit))
			{
				continue;
			}
			if (OutSnapshot.EditableValues.AddProperty(Property->GetFName(), Property) !=
				EPropertyBagAlterationResult::Success)
			{
				OutError = FString::Printf(
					TEXT(
						"Managed ScriptComponent property '%s' cannot be represented by a typed preservation snapshot."),
					*Property->GetName());
				return false;
			}
			const FPropertyBagPropertyDesc* SnapshotDesc =
				OutSnapshot.EditableValues.FindPropertyDescByName(Property->GetFName());
			if (SnapshotDesc == nullptr || SnapshotDesc->CachedProperty == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed ScriptComponent property '%s' produced an incomplete typed preservation snapshot."),
					*Property->GetName());
				return false;
			}
			FScriptComponentOwnerSnapshot::FEditablePropertySnapshot& PropertySnapshot =
				OutSnapshot.EditableProperties.AddDefaulted_GetRef();
			PropertySnapshot.PropertyName = Property->GetFName();
			const FProperty* ArchetypeProperty = OldArchetype != nullptr
				                                     ? FindFProperty<FProperty>(
					                                     OldArchetype->GetClass(), Property->GetFName())
				                                     : nullptr;
			PropertySnapshot.bFollowsArchetype = ArchetypeProperty != nullptr &&
				ArePropertiesExactlyCompatible(Property, ArchetypeProperty) &&
				AreTypedPropertyValuesIdentical(Property, Component, ArchetypeProperty, OldArchetype);
			CopyTypedPropertyValue(
				SnapshotDesc->CachedProperty,
				OutSnapshot.EditableValues.GetMutableValue().GetMemory(),
				Property,
				Component);
		}
		OutError.Reset();
		return true;
	}

	bool RestoreScriptComponentOwner(
		FScriptComponentOwnerSnapshot& Snapshot,
		const FCollectionReplacementMap& ReplacedObjects,
		const bool bRollback,
		FString& OutError)
	{
		if (!Snapshot.bHadComponent)
		{
			OutError.Reset();
			return true;
		}
		UBlueprint* Blueprint = Snapshot.OwnerBlueprint.Get();
		UFinareComponent* Component = Blueprint != nullptr
			                              ? FindManagedScriptComponent(Blueprint->GeneratedClass)
			                              : nullptr;
		if (Blueprint == nullptr)
		{
			OutError = TEXT("Blueprint parent change lost the managed ScriptComponent owner Blueprint.");
			return false;
		}
		if (Blueprint->GeneratedClass == nullptr ||
			Blueprint->GeneratedClass->GetSuperClass() != Blueprint->ParentClass.Get())
		{
			OutError = FString::Printf(
				TEXT(
					"Blueprint '%s' has not compiled its current ParentClass before managed ScriptComponent identity restore."),
				*Blueprint->GetPathName());
			return false;
		}
		if (IsOrdinaryActorParent(Blueprint->GeneratedClass->GetSuperClass()) &&
			Component != nullptr && Component->GetOuter() != Blueprint->GeneratedClass)
		{
			// Native subobjects had distinct child CDO values. After switching to
			// SCS, restore them into this child's override, not the parent template.
			UFinareAsset* Binding = Snapshot.ScriptAsset.Get();
			if (Binding == nullptr)
			{
				Binding = Component->ScriptAsset.Get();
			}
			Blueprint->Modify();
			if (Binding == nullptr || !EnsureOrdinaryActorScriptComponent(
				*Blueprint, *Binding, nullptr, OutError))
			{
				if (OutError.IsEmpty())
				{
					OutError = TEXT("Cannot restore a child SCS carrier without its behavior owner.");
				}
				return false;
			}
			Component = FindManagedScriptComponent(Blueprint->GeneratedClass);
		}
		if (!ValidateScriptComponentIdentity(
			*Blueprint,
			Component,
			Snapshot.ComponentClass.Get(),
			OutError))
		{
			return false;
		}
		UObject* CurrentArchetype = Component->GetArchetype();
		Component->Modify();
		const TMap<UObject*, UObject*> FlattenedReplacedObjects =
			FlattenReplacedObjects(ReplacedObjects);
		for (const FScriptComponentOwnerSnapshot::FEditablePropertySnapshot& PropertySnapshot :
		     Snapshot.EditableProperties)
		{
			const FName PropertyName = PropertySnapshot.PropertyName;
			FProperty* TargetProperty = FindFProperty<FProperty>(
				Component->GetClass(),
				PropertyName);
			const FPropertyBagPropertyDesc* SnapshotDesc =
				Snapshot.EditableValues.FindPropertyDescByName(PropertyName);
			if (TargetProperty == nullptr || SnapshotDesc == nullptr ||
				SnapshotDesc->CachedProperty == nullptr ||
				!ArePropertiesExactlyCompatible(TargetProperty, SnapshotDesc->CachedProperty))
			{
				OutError = FString::Printf(
					TEXT(
						"Managed ScriptComponent property '%s' changed reflected identity during Blueprint reinstancing."),
					*PropertyName.ToString());
				return false;
			}
			void* TargetValue = TargetProperty->ContainerPtrToValuePtr<void>(Component);
			if (!bRollback && PropertySnapshot.bFollowsArchetype)
			{
				FProperty* ArchetypeProperty = CurrentArchetype != nullptr
					                               ? FindFProperty<FProperty>(
						                               CurrentArchetype->GetClass(), PropertyName)
					                               : nullptr;
				if (ArchetypeProperty == nullptr ||
					!ArePropertiesExactlyCompatible(TargetProperty, ArchetypeProperty))
				{
					OutError = FString::Printf(
						TEXT(
							"Managed ScriptComponent follower property '%s' lost its immediate archetype value during Blueprint reinstancing."),
						*PropertyName.ToString());
					return false;
				}
				CopyTypedPropertyValue(
					TargetProperty,
					Component,
					ArchetypeProperty,
					CurrentArchetype);
			}
			else
			{
				void* SnapshotValue = SnapshotDesc->CachedProperty->ContainerPtrToValuePtr<void>(
					Snapshot.EditableValues.GetMutableValue().GetMemory());
				if (!ValidateSnapshotReplacementReferences(
					SnapshotDesc->CachedProperty,
					SnapshotValue,
					ReplacedObjects,
					FString::Printf(
						TEXT("managed ScriptComponent property '%s' on '%s'"),
						*PropertyName.ToString(),
						*Component->GetPathName()),
					OutError))
				{
					return false;
				}
				FArchiveReplaceObjectRef<UObject> ReplaceArchive(
					Component,
					FlattenedReplacedObjects,
					EArchiveReplaceObjectFlags::DelayStart);
				FStructuredArchiveFromArchive StructuredArchive(ReplaceArchive);
				SnapshotDesc->CachedProperty->SerializeItem(StructuredArchive.GetSlot(), SnapshotValue);
				CopyTypedPropertyValue(
					TargetProperty,
					Component,
					SnapshotDesc->CachedProperty,
					Snapshot.EditableValues.GetMutableValue().GetMemory());
			}
			if (const FSetProperty* SetProperty = CastField<FSetProperty>(TargetProperty))
			{
				FScriptSetHelper SetHelper(SetProperty, TargetValue);
				SetHelper.Rehash();
			}
			else if (const FMapProperty* MapProperty = CastField<FMapProperty>(TargetProperty))
			{
				FScriptMapHelper MapHelper(MapProperty, TargetValue);
				MapHelper.Rehash();
			}
		}
		Component->SetScriptStateOverrideMetadata(
			Snapshot.ScriptStateOverrideIds,
			Snapshot.bScriptStateOverrideBaselineInitialized);
		OutError.Reset();
		return true;
	}

	bool CaptureScriptComponentOwners(
		UBlueprint& Blueprint,
		TArray<FScriptComponentOwnerSnapshot>& OutSnapshots,
		FString& OutError)
	{
		OutSnapshots.Reset();
		if (!CaptureScriptComponentOwner(Blueprint, OutSnapshots.AddDefaulted_GetRef(), OutError))
		{
			OutSnapshots.Reset();
			return false;
		}
		const UClass* OriginalGeneratedClass = Blueprint.GeneratedClass;
		if (OriginalGeneratedClass != nullptr)
		{
			for (TObjectIterator<UBlueprint> It; It; ++It)
			{
				UBlueprint* Descendant = *It;
				if (Descendant != nullptr && Descendant != &Blueprint &&
					Descendant->GeneratedClass != nullptr &&
					Descendant->GeneratedClass->IsChildOf(OriginalGeneratedClass))
				{
					if (!CaptureScriptComponentOwner(
						*Descendant,
						OutSnapshots.AddDefaulted_GetRef(),
						OutError))
					{
						OutSnapshots.Reset();
						return false;
					}
				}
			}
		}
		auto GetBlueprintDepth = [](const UBlueprint* Candidate)
		{
			int32 Depth = 0;
			TSet<UClass*> Visited;
			for (UClass* ParentClass = Candidate != nullptr
				                           ? Candidate->ParentClass.Get()
				                           : nullptr;
			     ParentClass != nullptr && !Visited.Contains(ParentClass);
			)
			{
				Visited.Add(ParentClass);
				++Depth;
				const UBlueprint* ParentBlueprint = Cast<UBlueprint>(ParentClass->ClassGeneratedBy);
				ParentClass = ParentBlueprint != nullptr
					              ? ParentBlueprint->ParentClass.Get()
					              : nullptr;
			}
			return Depth;
		};
		OutSnapshots.Sort(
			[&GetBlueprintDepth](
			const FScriptComponentOwnerSnapshot& Left,
			const FScriptComponentOwnerSnapshot& Right)
			{
				const int32 LeftDepth = GetBlueprintDepth(Left.OwnerBlueprint.Get());
				const int32 RightDepth = GetBlueprintDepth(Right.OwnerBlueprint.Get());
				if (LeftDepth != RightDepth)
				{
					return LeftDepth < RightDepth;
				}
				return Left.OwnerBlueprint.Get() != nullptr &&
					Right.OwnerBlueprint.Get() != nullptr &&
					Left.OwnerBlueprint->GetPathName() < Right.OwnerBlueprint->GetPathName();
			});
		for (FScriptComponentOwnerSnapshot& Snapshot : OutSnapshots)
		{
			if (Snapshot.OwnerBlueprint.Get() != &Blueprint)
			{
				continue;
			}
			// The root managed owner is the persisted behavior binding.  Its
			// ScriptAsset fields remain explicit even when the old parent happens
			// to carry the same value; a new ordinary parent may legitimately
			// expose a null component asset.
			for (FScriptComponentOwnerSnapshot::FEditablePropertySnapshot& PropertySnapshot :
			     Snapshot.EditableProperties)
			{
				if (PropertySnapshot.PropertyName == TEXT("ScriptAsset") ||
					PropertySnapshot.PropertyName == TEXT("ScriptAssetPath"))
				{
					PropertySnapshot.bFollowsArchetype = false;
				}
			}
			break;
		}
		OutError.Reset();
		return true;
	}
}
