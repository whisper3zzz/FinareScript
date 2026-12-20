#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	UObject* ResolveReplacedObject(
		const FObjectKey& OldObjectKey,
		const FCollectionReplacementMap& ReplacedObjects,
		bool& bFoundReplacement,
		bool* bExplicitNull)
	{
		bFoundReplacement = false;
		if (bExplicitNull != nullptr)
		{
			*bExplicitNull = false;
		}
		FObjectKey CurrentKey = OldObjectKey;
		TSet<FObjectKey> Visited;
		while (true)
		{
			if (Visited.Contains(CurrentKey))
			{
				return nullptr;
			}
			Visited.Add(CurrentKey);
			const FCollectionReplacementTarget* Next = ReplacedObjects.Find(CurrentKey);
			if (Next == nullptr)
			{
				return CurrentKey.ResolveObjectPtrEvenIfUnreachable();
			}
			bFoundReplacement = true;
			if (Next->bExplicitNull)
			{
				if (bExplicitNull != nullptr)
				{
					*bExplicitNull = true;
				}
				return nullptr;
			}
			if (Next->Identity == FObjectKey())
			{
				return nullptr;
			}
			// A reinstance can publish A->B and then retire B before publishing
			// B->C.  Continue through B by stable object identity so a recycled
			// address can never select an unrelated replacement entry.
			CurrentKey = Next->Identity;
		}
	}

	FReplacementChainDiagnostics InspectReplacementChain(
		const FObjectKey& OldObjectKey,
		const FCollectionReplacementMap& ReplacedObjects)
	{
		FReplacementChainDiagnostics Diagnostics;
		FObjectKey CurrentKey = OldObjectKey;
		TSet<FObjectKey> Visited;
		while (true)
		{
			if (Visited.Contains(CurrentKey))
			{
				Diagnostics.bCycle = true;
				return Diagnostics;
			}
			Visited.Add(CurrentKey);
			const FCollectionReplacementTarget* Next = ReplacedObjects.Find(CurrentKey);
			if (Next == nullptr)
			{
				return Diagnostics;
			}
			Diagnostics.bFoundReplacement = true;
			if (Next->bExplicitNull || Next->Identity == FObjectKey())
			{
				return Diagnostics;
			}
			if (Next->Identity == CurrentKey)
			{
				Diagnostics.bSelfEdge = true;
				return Diagnostics;
			}
			if (Visited.Contains(Next->Identity))
			{
				Diagnostics.bCycle = true;
				return Diagnostics;
			}
			CurrentKey = Next->Identity;
		}
	}

	UObject* ResolveSnapshotObject(
		FSnapshotObjectIdentity& Identity,
		UObject* OldObjectRoot,
		const FCollectionReplacementMap& ReplacedObjects,
		bool& bFoundReplacement,
		bool* bExplicitNull)
	{
		bFoundReplacement = false;
		if (bExplicitNull != nullptr)
		{
			*bExplicitNull = false;
		}
		if (Identity.bClassDefaultObject && Identity.OwnerBlueprint.IsValid())
		{
			UClass* CurrentGeneratedClass = Identity.OwnerBlueprint->GeneratedClass.Get();
			UObject* CurrentCdo = CurrentGeneratedClass != nullptr
				                      ? CurrentGeneratedClass->GetDefaultObject(false)
				                      : nullptr;
			if (CurrentCdo == nullptr || CurrentCdo->GetClass() != CurrentGeneratedClass ||
				CurrentGeneratedClass->ClassGeneratedBy != Identity.OwnerBlueprint.Get())
			{
				return nullptr;
			}
			// A CDO's owner Blueprint is the stable authoring identity.  Do not
			// resolve it through a raw replacement address that may now belong to
			// a component or another reinstanced object.
			bFoundReplacement = CurrentCdo != Identity.Key.ResolveObjectPtrEvenIfUnreachable();
			return CurrentCdo;
		}

		UObject* NewObject = ResolveReplacedObject(
			Identity.Key,
			ReplacedObjects,
			bFoundReplacement,
			bExplicitNull);
		if (NewObject == nullptr && !bFoundReplacement)
		{
			NewObject = OldObjectRoot;
		}
		if (NewObject == nullptr)
		{
			return nullptr;
		}
		if (Identity.OwnerBlueprint.IsValid())
		{
			UClass* CurrentGeneratedClass = Identity.OwnerBlueprint->GeneratedClass.Get();
			if (CurrentGeneratedClass == nullptr || NewObject->GetClass() != CurrentGeneratedClass ||
				CurrentGeneratedClass->ClassGeneratedBy != Identity.OwnerBlueprint.Get())
			{
				return nullptr;
			}
		}
		else if (Identity.ExpectedClass.IsValid() &&
			NewObject->GetClass() != Identity.ExpectedClass.Get())
		{
			return nullptr;
		}
		return NewObject;
	}

	bool ValidateSnapshotReplacementReferences(
		const FProperty* SnapshotProperty,
		void* SnapshotContainer,
		const FCollectionReplacementMap& ReplacedObjects,
		const FString& SnapshotDescription,
		FString& OutError)
	{
		if (SnapshotProperty == nullptr || SnapshotContainer == nullptr)
		{
			OutError.Reset();
			return true;
		}

		FSnapshotObjectReferenceCollector Collector;
		FStructuredArchiveFromArchive StructuredArchive(Collector);
		SnapshotProperty->SerializeItem(StructuredArchive.GetSlot(), SnapshotContainer);
		for (const FObjectKey& ReferencedKey : Collector.ReferencedKeys)
		{
			bool bFoundReplacement = false;
			bool bExplicitNull = false;
			UObject* FinalObject = ResolveReplacedObject(
				ReferencedKey,
				ReplacedObjects,
				bFoundReplacement,
				&bExplicitNull);
			if (bExplicitNull)
			{
				OutError = FString::Printf(
					TEXT(
						"Snapshot '%s' contains an intentional object reference whose owner was explicitly destroyed without an authorized replacement."),
					*SnapshotDescription);
				return false;
			}
			if (FinalObject == nullptr)
			{
				OutError = FString::Printf(
					TEXT(
						"Snapshot '%s' contains an object reference whose replacement identity has no live terminal object."),
					*SnapshotDescription);
				return false;
			}
			if (FinalObject->HasAnyFlags(RF_MirroredGarbage | RF_BeginDestroyed | RF_FinishDestroyed))
			{
				OutError = FString::Printf(
					TEXT(
						"Snapshot '%s' contains an object reference whose replacement terminal is destroyed or garbage."),
					*SnapshotDescription);
				return false;
			}
		}
		OutError.Reset();
		return true;
	}

	TMap<UObject*, UObject*> FlattenReplacedObjects(
		const FCollectionReplacementMap& ReplacedObjects)
	{
		TMap<UObject*, UObject*> Flattened;
		for (const TPair<FObjectKey, FCollectionReplacementTarget>& Pair : ReplacedObjects)
		{
			UObject* OldObject = Pair.Key.ResolveObjectPtrEvenIfUnreachable();
			if (OldObject == nullptr || FObjectKey(OldObject) != Pair.Key)
			{
				// The original object is gone and no GC rooted snapshot can still
				// require an archive replacement for this key.
				continue;
			}
			bool bFoundReplacement = false;
			bool bExplicitNull = false;
			UObject* FinalObject = ResolveReplacedObject(
				Pair.Key,
				ReplacedObjects,
				bFoundReplacement,
				&bExplicitNull);
			if (!bFoundReplacement)
			{
				continue;
			}
			if (FinalObject != nullptr &&
				!FinalObject->HasAnyFlags(RF_MirroredGarbage | RF_BeginDestroyed | RF_FinishDestroyed) &&
				FObjectKey(FinalObject) != FObjectKey())
			{
				// Unreachable objects can still participate in UE's replacement
				// semantics, but destroyed or mirrored-garbage terminals are no
				// longer valid values to write into a snapshot.  Actual snapshot
				// references to one are rejected by the validator above.
				Flattened.Add(OldObject, FinalObject);
			}
			else if (bExplicitNull)
			{
				// An explicit old->nullptr publication is different from a chain
				// whose terminal object disappeared; only the former clears refs.
				Flattened.Add(OldObject, nullptr);
			}
		}
		return Flattened;
	}

	FProperty* FindStateProperty(
		UClass* Class,
		const FGuid& StateId,
		FName FallbackName)
	{
		if (Class == nullptr)
		{
			return nullptr;
		}
		for (TFieldIterator<FProperty> It(Class); It; ++It)
		{
			FGuid PropertyStateId;
			if (It->HasMetaData(StateIdKey) &&
				ParseSemanticId(It->GetMetaData(StateIdKey), PropertyStateId) &&
				PropertyStateId == StateId)
			{
				return *It;
			}
		}
		return Class->FindPropertyByName(FallbackName);
	}

	bool CaptureManagedStateValueSnapshots(
		const UBlueprint& Blueprint,
		const FSyncPlan& Plan,
		TArray<FManagedStateValueSnapshot>& OutSnapshots,
		FString& OutError)
	{
		OutSnapshots.Reset();
		if (Blueprint.GeneratedClass == nullptr)
		{
			OutError.Reset();
			return true;
		}

		struct FManagedVariableToSnapshot
		{
			FGuid StateId;
			FName OldPropertyName;
			FName NewPropertyName;
			bool bRestoreOnSuccess = true;
		};

		TMap<FGuid, const FPlannedState*> PlannedStatesById;
		for (const FPlannedState& Planned : Plan.States)
		{
			PlannedStatesById.Add(Planned.Declaration.Id, &Planned);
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

			// GetObjectsOfClass(includeDerived=true) includes live instances and
			// CDOs for every generated class below the selected owner.  Walk the
			// object's actual generated-class chain back to the selected owner,
			// reading each declaration owner's NewVariables.  This includes
			// inherited selected-owner fields on a descendant object while still
			// keeping a descendant's own state on its original name.
			TArray<FManagedVariableToSnapshot> ManagedVariables;
			TSet<FGuid> SeenStateIds;
			for (UClass* DeclaringClass = Object->GetClass();
			     DeclaringClass != nullptr;
			     DeclaringClass = DeclaringClass->GetSuperClass())
			{
				const UBlueprint* DeclaringBlueprint = Cast<UBlueprint>(
					DeclaringClass->ClassGeneratedBy);
				if (DeclaringBlueprint == nullptr)
				{
					if (DeclaringClass == Blueprint.GeneratedClass)
					{
						break;
					}
					continue;
				}
				for (const FBPVariableDescription& Variable : DeclaringBlueprint->NewVariables)
				{
					if (!IsManagedState(Variable) || !Variable.HasMetaData(StateIdKey))
					{
						continue;
					}
					FGuid StateId;
					if (!ParseSemanticId(Variable.GetMetaData(StateIdKey), StateId) ||
						SeenStateIds.Contains(StateId))
					{
						continue;
					}
					SeenStateIds.Add(StateId);
					FManagedVariableToSnapshot& ManagedVariable = ManagedVariables.AddDefaulted_GetRef();
					ManagedVariable.StateId = StateId;
					ManagedVariable.OldPropertyName = Variable.VarName;
					ManagedVariable.NewPropertyName = Variable.VarName;
					if (DeclaringBlueprint == &Blueprint)
					{
						if (const FPlannedState* const* Planned = PlannedStatesById.Find(StateId))
						{
							ManagedVariable.NewPropertyName = (*Planned)->Declaration.Name;
							if (Object == Blueprint.GeneratedClass->GetDefaultObject(false))
							{
								ManagedVariable.bRestoreOnSuccess = (*Planned)->bPreserveDefaultOverride;
							}
						}
						else
						{
							// A removed selected-owner state is restored for
							// rollback but has no success target in the candidate
							// class.
							ManagedVariable.NewPropertyName = NAME_None;
						}
					}
				}
				if (DeclaringClass == Blueprint.GeneratedClass)
				{
					break;
				}
			}
			UObject* OldArchetype = Object->GetArchetype();
			for (const FManagedVariableToSnapshot& Variable : ManagedVariables)
			{
				FProperty* OldProperty = FindStateProperty(
					Object->GetClass(),
					Variable.StateId,
					Variable.OldPropertyName);
				if (OldProperty == nullptr || OldProperty->HasAnyPropertyFlags(CPF_Transient))
				{
					OutError = FString::Printf(
						TEXT("Managed state '%s' lost its reflected property on '%s' before typed preservation."),
						*Variable.OldPropertyName.ToString(),
						*Object->GetPathName());
					return false;
				}
				FProperty* ArchetypeProperty = OldArchetype != nullptr && OldArchetype != Object
					                               ? FindStateProperty(OldArchetype->GetClass(), Variable.StateId,
					                                                   Variable.OldPropertyName)
					                               : nullptr;
				if (ArchetypeProperty != nullptr &&
					!ArePropertiesExactlyCompatible(OldProperty, ArchetypeProperty))
				{
					OutError = FString::Printf(
						TEXT("Managed state '%s' has an incompatible immediate archetype on '%s'."),
						*Variable.OldPropertyName.ToString(),
						*Object->GetPathName());
					return false;
				}
				const bool bFollowsArchetype = ArchetypeProperty != nullptr &&
					AreTypedPropertyValuesIdentical(
						OldProperty,
						Object,
						ArchetypeProperty,
						OldArchetype);
				FManagedStateValueSnapshot& Snapshot = OutSnapshots.AddDefaulted_GetRef();
				Snapshot.OldObject = Object;
				Snapshot.OldObjectRoot = TStrongObjectPtr<UObject>(Object);
				Snapshot.OldArchetypeRoot = TStrongObjectPtr<UObject>(OldArchetype);
				Snapshot.ObjectIdentity.Capture(Object);
				Snapshot.bFollowsArchetype = bFollowsArchetype;
				Snapshot.StateId = Variable.StateId;
				Snapshot.OldPropertyName = Variable.OldPropertyName;
				Snapshot.NewPropertyName = Variable.NewPropertyName;
				Snapshot.bRestoreOnSuccess = Variable.bRestoreOnSuccess;
				if (bFollowsArchetype)
				{
					continue;
				}
				if (Snapshot.Value.AddProperty(CollectionSnapshotValueName, OldProperty) !=
					EPropertyBagAlterationResult::Success)
				{
					OutError = FString::Printf(
						TEXT("Managed state '%s' on '%s' cannot be represented by a typed preservation snapshot."),
						*Variable.OldPropertyName.ToString(),
						*Object->GetPathName());
					return false;
				}
				const FPropertyBagPropertyDesc* SnapshotDesc =
					Snapshot.Value.FindPropertyDescByName(CollectionSnapshotValueName);
				if (SnapshotDesc == nullptr || SnapshotDesc->CachedProperty == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Managed state '%s' produced an incomplete typed preservation snapshot."),
						*Variable.OldPropertyName.ToString());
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

	bool RestoreManagedStateValueSnapshots(
		TArray<FManagedStateValueSnapshot>& Snapshots,
		const FCollectionReplacementMap& ReplacedObjects,
		const bool bRollback,
		FString& OutError)
	{
		const TMap<UObject*, UObject*> FlattenedReplacedObjects =
			FlattenReplacedObjects(ReplacedObjects);
		TArray<int32> SnapshotOrder;
		SnapshotOrder.Reserve(Snapshots.Num());
		for (int32 Index = 0; Index < Snapshots.Num(); ++Index)
		{
			SnapshotOrder.Add(Index);
		}
		const auto ResolveSnapshotTarget =
			[&ReplacedObjects](FManagedStateValueSnapshot& Snapshot, bool& bFoundReplacement)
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
			FManagedStateValueSnapshot& Snapshot = Snapshots[SnapshotIndex];
			const FName TargetName = bRollback
				                         ? Snapshot.OldPropertyName
				                         : Snapshot.NewPropertyName;
			if (TargetName.IsNone() || (!bRollback && !Snapshot.bRestoreOnSuccess &&
				!Snapshot.bFollowsArchetype))
			{
				continue;
			}
			bool bFoundReplacement = false;
			UObject* NewObject = ResolveSnapshotTarget(Snapshot, bFoundReplacement);
			if (NewObject == nullptr || NewObject->HasAnyFlags(RF_MirroredGarbage) ||
				NewObject->GetClass() == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed state '%s' lost its snapshotted owner during Blueprint reinstancing."),
					*TargetName.ToString());
				return false;
			}
			FProperty* NewProperty = FindStateProperty(
				NewObject->GetClass(),
				Snapshot.StateId,
				TargetName);
			if (NewProperty == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed state '%s' could not be restored on '%s' after Blueprint reinstancing."),
					*TargetName.ToString(),
					*NewObject->GetPathName());
				return false;
			}
			void* NewValue = NewProperty->ContainerPtrToValuePtr<void>(NewObject);
			if (Snapshot.bFollowsArchetype)
			{
				UObject* NewArchetype = NewObject->GetArchetype();
				FProperty* NewArchetypeProperty = NewArchetype != nullptr && NewArchetype != NewObject
					                                  ? FindStateProperty(
						                                  NewArchetype->GetClass(), Snapshot.StateId, TargetName)
					                                  : nullptr;
				if (NewArchetype == nullptr || NewArchetypeProperty == nullptr ||
					!ArePropertiesExactlyCompatible(NewProperty, NewArchetypeProperty))
				{
					OutError = FString::Printf(
						TEXT(
							"Managed state follower '%s' lost its immediate archetype on '%s' after Blueprint reinstancing."),
						*TargetName.ToString(),
						*NewObject->GetPathName());
					return false;
				}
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
						TEXT("Managed state '%s' changed reflected identity while restoring '%s'."),
						*Snapshot.OldPropertyName.ToString(),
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
						TEXT("managed state '%s' on '%s'"),
						*Snapshot.OldPropertyName.ToString(),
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
}
