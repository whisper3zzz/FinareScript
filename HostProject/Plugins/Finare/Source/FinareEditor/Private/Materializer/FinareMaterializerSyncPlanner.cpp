#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool CanonicalCurrentDefault(
		const UBlueprint& Blueprint,
		const FBPVariableDescription& Variable,
		FString& OutValue,
		FString& OutError)
	{
		const UClass* GeneratedClass = Blueprint.GeneratedClass;
		const UObject* Cdo = GeneratedClass != nullptr
			                     ? GeneratedClass->GetDefaultObject(false)
			                     : nullptr;
		const FProperty* Property = GeneratedClass != nullptr
			                            ? FindFProperty<FProperty>(GeneratedClass, Variable.VarName)
			                            : nullptr;
		if (Cdo == nullptr || Property == nullptr)
		{
			OutValue = Variable.DefaultValue;
			return true;
		}

		if (CastField<FArrayProperty>(Property) != nullptr ||
			CastField<FSetProperty>(Property) != nullptr ||
			CastField<FMapProperty>(Property) != nullptr)
		{
			const void* Value = Property->ContainerPtrToValuePtr<void>(Cdo);
			Property->ExportTextItem_Direct(
				OutValue, Value, Value, const_cast<UObject*>(Cdo), PPF_Delimited);
			return true;
		}

		if (const FBoolProperty* Typed = CastField<FBoolProperty>(Property))
		{
			OutValue = Typed->GetPropertyValue_InContainer(Cdo) ? TEXT("true") : TEXT("false");
			return true;
		}
		if (const FEnumProperty* Typed = CastField<FEnumProperty>(Property))
		{
			const FNumericProperty* Underlying = Typed->GetUnderlyingProperty();
			const int64 Value = Underlying->GetSignedIntPropertyValue(
				Typed->ContainerPtrToValuePtr<void>(Cdo));
			if (!TryCanonicalEnumName(Typed->GetEnum(), Value, OutValue))
			{
				OutError = FString::Printf(
					TEXT("Generated enum state '%s' has no authored name for value %lld."),
					*Variable.VarName.ToString(),
					Value);
				return false;
			}
			return true;
		}
		if (const FByteProperty* Typed = CastField<FByteProperty>(Property))
		{
			if (Typed->IsEnum())
			{
				const int64 Value = static_cast<int64>(Typed->GetPropertyValue_InContainer(Cdo));
				if (!TryCanonicalEnumName(Typed->Enum, Value, OutValue))
				{
					OutError = FString::Printf(
						TEXT("Generated enum state '%s' has no authored name for value %lld."),
						*Variable.VarName.ToString(),
						Value);
					return false;
				}
				return true;
			}
			OutValue = LexToString(Typed->GetPropertyValue_InContainer(Cdo));
			return true;
		}
		if (const FIntProperty* Typed = CastField<FIntProperty>(Property))
		{
			OutValue = LexToString(Typed->GetPropertyValue_InContainer(Cdo));
			return true;
		}
		if (const FInt64Property* Typed = CastField<FInt64Property>(Property))
		{
			OutValue = LexToString(Typed->GetPropertyValue_InContainer(Cdo));
			return true;
		}
		if (const FFloatProperty* Typed = CastField<FFloatProperty>(Property))
		{
			OutValue = LexToString(Typed->GetPropertyValue_InContainer(Cdo));
			return true;
		}
		if (const FDoubleProperty* Typed = CastField<FDoubleProperty>(Property))
		{
			OutValue = LexToString(Typed->GetPropertyValue_InContainer(Cdo));
			return true;
		}
		if (const FStrProperty* Typed = CastField<FStrProperty>(Property))
		{
			OutValue = Typed->GetPropertyValue_InContainer(Cdo);
			return true;
		}
		if (const FNameProperty* Typed = CastField<FNameProperty>(Property))
		{
			OutValue = Typed->GetPropertyValue_InContainer(Cdo).ToString();
			return true;
		}
		if (const FTextProperty* Typed = CastField<FTextProperty>(Property))
		{
			OutValue = Typed->GetPropertyValue_InContainer(Cdo).ToString();
			return true;
		}
		if (const FSoftClassProperty* Typed = CastField<FSoftClassProperty>(Property))
		{
			const FString Path = Typed->GetPropertyValue_InContainer(Cdo).ToSoftObjectPath().ToString();
			OutValue = Path.IsEmpty() ? TEXT("None") : FString::Printf(TEXT("\"%s\""), *Path);
			return true;
		}
		if (const FSoftObjectProperty* Typed = CastField<FSoftObjectProperty>(Property))
		{
			const FString Path = Typed->GetPropertyValue_InContainer(Cdo).ToSoftObjectPath().ToString();
			OutValue = Path.IsEmpty() ? TEXT("None") : FString::Printf(TEXT("\"%s\""), *Path);
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FVector>::Get())
		{
			const FVector& Vector = *Typed->ContainerPtrToValuePtr<FVector>(Cdo);
			OutValue = FString::Printf(
				TEXT("(X=%s,Y=%s,Z=%s)"),
				*LexToString(Vector.X),
				*LexToString(Vector.Y),
				*LexToString(Vector.Z));
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FRotator>::Get())
		{
			const FRotator& Rotator = *Typed->ContainerPtrToValuePtr<FRotator>(Cdo);
			OutValue = FString::Printf(
				TEXT("(Pitch=%s,Yaw=%s,Roll=%s)"),
				*LexToString(Rotator.Pitch),
				*LexToString(Rotator.Yaw),
				*LexToString(Rotator.Roll));
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FTransform>::Get())
		{
			const FTransform& Transform = *Typed->ContainerPtrToValuePtr<FTransform>(Cdo);
			const FQuat& Rotation = Transform.GetRotation();
			const FVector& Translation = Transform.GetTranslation();
			const FVector& Scale = Transform.GetScale3D();
			const FRotator Rotator(Rotation);
			OutValue = FString::Printf(
				TEXT("%s,%s,%s|%s,%s,%s|%s,%s,%s"),
				*LexToString(Translation.X), *LexToString(Translation.Y),
				*LexToString(Translation.Z), *LexToString(Rotator.Pitch),
				*LexToString(Rotator.Yaw), *LexToString(Rotator.Roll),
				*LexToString(Scale.X), *LexToString(Scale.Y),
				*LexToString(Scale.Z));
			return true;
		}
		if (const FClassProperty* Typed = CastField<FClassProperty>(Property))
		{
			const UObject* Value = Typed->GetObjectPropertyValue_InContainer(Cdo);
			OutValue = Value != nullptr ? Value->GetPathName() : TEXT("None");
			return true;
		}
		if (const FObjectPropertyBase* Typed = CastField<FObjectPropertyBase>(Property))
		{
			const UObject* Value = Typed->GetObjectPropertyValue_InContainer(Cdo);
			OutValue = Value != nullptr ? Value->GetPathName() : TEXT("None");
			return true;
		}

		OutError = FString::Printf(
			TEXT("Generated state '%s' has unsupported reflected property '%s'."),
			*Variable.VarName.ToString(),
			*Property->GetClass()->GetName());
		return false;
	}

	bool ArePropertiesExactlyCompatible(
		const FProperty* Left,
		const FProperty* Right)
	{
		if (Left == nullptr || Right == nullptr ||
			Left->GetClass() != Right->GetClass() ||
			!Left->SameType(Right) ||
			Left->GetSize() != Right->GetSize())
		{
			return false;
		}
		if (const FObjectPropertyBase* LeftObject = CastField<FObjectPropertyBase>(Left))
		{
			const FObjectPropertyBase* RightObject = CastField<FObjectPropertyBase>(Right);
			return RightObject != nullptr &&
				LeftObject->PropertyClass == RightObject->PropertyClass;
		}
		if (const FStructProperty* LeftStruct = CastField<FStructProperty>(Left))
		{
			const FStructProperty* RightStruct = CastField<FStructProperty>(Right);
			return RightStruct != nullptr && LeftStruct->Struct == RightStruct->Struct;
		}
		if (const FEnumProperty* LeftEnum = CastField<FEnumProperty>(Left))
		{
			const FEnumProperty* RightEnum = CastField<FEnumProperty>(Right);
			return RightEnum != nullptr && LeftEnum->GetEnum() == RightEnum->GetEnum();
		}
		if (const FByteProperty* LeftByte = CastField<FByteProperty>(Left))
		{
			const FByteProperty* RightByte = CastField<FByteProperty>(Right);
			return RightByte != nullptr && LeftByte->Enum == RightByte->Enum;
		}
		if (const FArrayProperty* LeftArray = CastField<FArrayProperty>(Left))
		{
			const FArrayProperty* RightArray = CastField<FArrayProperty>(Right);
			return RightArray != nullptr &&
				ArePropertiesExactlyCompatible(LeftArray->Inner, RightArray->Inner);
		}
		if (const FSetProperty* LeftSet = CastField<FSetProperty>(Left))
		{
			const FSetProperty* RightSet = CastField<FSetProperty>(Right);
			return RightSet != nullptr &&
				ArePropertiesExactlyCompatible(LeftSet->ElementProp, RightSet->ElementProp);
		}
		if (const FMapProperty* LeftMap = CastField<FMapProperty>(Left))
		{
			const FMapProperty* RightMap = CastField<FMapProperty>(Right);
			return RightMap != nullptr &&
				ArePropertiesExactlyCompatible(LeftMap->KeyProp, RightMap->KeyProp) &&
				ArePropertiesExactlyCompatible(LeftMap->ValueProp, RightMap->ValueProp);
		}
		return true;
	}

	void CopyTypedPropertyValue(
		const FProperty* DestinationProperty,
		void* DestinationContainer,
		const FProperty* SourceProperty,
		const void* SourceContainer)
	{
		if (DestinationProperty == nullptr || DestinationContainer == nullptr ||
			SourceProperty == nullptr || SourceContainer == nullptr)
		{
			return;
		}
		const FBoolProperty* DestinationBool = CastField<FBoolProperty>(DestinationProperty);
		const FBoolProperty* SourceBool = CastField<FBoolProperty>(SourceProperty);
		if (DestinationBool != nullptr && SourceBool != nullptr &&
			DestinationProperty->ArrayDim == SourceProperty->ArrayDim)
		{
			for (int32 Index = 0; Index < DestinationProperty->ArrayDim; ++Index)
			{
				void* DestinationValue = DestinationProperty->ContainerPtrToValuePtr<void>(
					DestinationContainer,
					Index);
				const void* SourceValue = SourceProperty->ContainerPtrToValuePtr<void>(
					SourceContainer,
					Index);
				DestinationBool->SetPropertyValue(
					DestinationValue,
					SourceBool->GetPropertyValue(SourceValue));
			}
			return;
		}
		DestinationProperty->CopyCompleteValue(
			DestinationProperty->ContainerPtrToValuePtr<void>(DestinationContainer),
			SourceProperty->ContainerPtrToValuePtr<void>(SourceContainer));
	}

	bool AreTypedPropertyValuesIdentical(
		const FProperty* LeftProperty,
		const void* LeftContainer,
		const FProperty* RightProperty,
		const void* RightContainer)
	{
		if (LeftProperty == nullptr || LeftContainer == nullptr ||
			RightProperty == nullptr || RightContainer == nullptr ||
			!ArePropertiesExactlyCompatible(LeftProperty, RightProperty))
		{
			return false;
		}
		const FBoolProperty* LeftBool = CastField<FBoolProperty>(LeftProperty);
		const FBoolProperty* RightBool = CastField<FBoolProperty>(RightProperty);
		if (LeftBool != nullptr && RightBool != nullptr &&
			LeftProperty->ArrayDim == RightProperty->ArrayDim)
		{
			for (int32 Index = 0; Index < LeftProperty->ArrayDim; ++Index)
			{
				const void* LeftValue = LeftProperty->ContainerPtrToValuePtr<void>(
					LeftContainer,
					Index);
				const void* RightValue = RightProperty->ContainerPtrToValuePtr<void>(
					RightContainer,
					Index);
				if (LeftBool->GetPropertyValue(LeftValue) != RightBool->GetPropertyValue(RightValue))
				{
					return false;
				}
			}
			return true;
		}
		return LeftProperty->Identical(
			LeftProperty->ContainerPtrToValuePtr<void>(LeftContainer),
			RightProperty->ContainerPtrToValuePtr<void>(RightContainer),
			PPF_None);
	}

	bool IsCollectionProperty(const FProperty* Property)
	{
		return Property != nullptr &&
		(CastField<FArrayProperty>(Property) != nullptr ||
			CastField<FSetProperty>(Property) != nullptr ||
			CastField<FMapProperty>(Property) != nullptr);
	}

	bool ImportSerializedPropertyValue(
		const FProperty* Property,
		const FString& Text,
		void* OutValue)
	{
		if (Property == nullptr || OutValue == nullptr)
		{
			return false;
		}
		const TCHAR* End = Property->ImportText_Direct(
			*Text, OutValue, nullptr, PPF_None, nullptr);
		if (End == nullptr)
		{
			return false;
		}
		while (*End != TEXT('\0') && FChar::IsWhitespace(*End))
		{
			++End;
		}
		return *End == TEXT('\0');
	}

	bool SerializedPropertyValueEquals(
		const FProperty* Property,
		const FString& Left,
		const FString& Right,
		FString& OutError)
	{
		if (!IsCollectionProperty(Property))
		{
			return Left == Right;
		}
		void* LeftValue = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
		void* RightValue = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
		Property->InitializeValue(LeftValue);
		Property->InitializeValue(RightValue);
		const bool bLeftValid = ImportSerializedPropertyValue(Property, Left, LeftValue);
		const bool bRightValid = ImportSerializedPropertyValue(Property, Right, RightValue);
		const bool bEqual = bLeftValid && bRightValid && Property->Identical(LeftValue, RightValue, PPF_None);
		Property->DestroyValue(LeftValue);
		Property->DestroyValue(RightValue);
		FMemory::Free(LeftValue);
		FMemory::Free(RightValue);
		if (!bLeftValid || !bRightValid)
		{
			OutError = FString::Printf(
				TEXT("Generated collection property '%s' has an invalid canonical default."),
				*Property->GetName());
			return false;
		}
		return bEqual;
	}

	bool HasMetadataValue(
		const FBPVariableDescription& Variable,
		const FName& Key,
		const FString& Value)
	{
		return Variable.HasMetaData(Key) && Variable.GetMetaData(Key) == Value;
	}

	bool BuildPlan(
		const UBlueprint& Blueprint,
		const UClass* EffectiveParentClass,
		TConstArrayView<FStateDeclaration> Declarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError)
	{
		TMap<FGuid, int32> GeneratedById;
		TMap<FString, int32> GeneratedBySemanticId;
		TSet<FGuid> DesiredIds;
		for (const FStateDeclaration& Declaration : Declarations)
		{
			DesiredIds.Add(Declaration.Id);
		}

		for (int32 Index = 0; Index < Blueprint.NewVariables.Num(); ++Index)
		{
			const FBPVariableDescription& Variable = Blueprint.NewVariables[Index];
			if (!IsManagedState(Variable))
			{
				continue;
			}
			if (!Variable.HasMetaData(StateIdKey))
			{
				OutError = FString::Printf(
					TEXT("Generated Blueprint variable '%s' is missing UnifiedScript.StateId metadata."),
					*Variable.VarName.ToString());
				return false;
			}
			const FString SemanticId = Variable.GetMetaData(StateIdKey);
			FGuid StateId;
			if (!ParseSemanticId(SemanticId, StateId) ||
				GeneratedById.Contains(StateId) ||
				GeneratedBySemanticId.Contains(SemanticId))
			{
				OutError = FString::Printf(
					TEXT("Generated Blueprint variable '%s' has duplicate or invalid state identity '%s'."),
					*Variable.VarName.ToString(),
					*SemanticId);
				return false;
			}
			GeneratedById.Add(StateId, Index);
			GeneratedBySemanticId.Add(SemanticId, Index);
			if (!DesiredIds.Contains(StateId))
			{
				OutPlan.StaleGeneratedVariables.Add(Variable.VarName);
			}
		}

		for (const FStateDeclaration& Declaration : Declarations)
		{
			int32 ExistingIndex = FindVariableByGuid(Blueprint, Declaration.Id);
			const int32 MetadataIndex = FindVariableByStateId(Blueprint, Declaration.SemanticId);
			if (ExistingIndex != INDEX_NONE &&
				!IsManagedState(Blueprint.NewVariables[ExistingIndex]))
			{
				OutError = FString::Printf(
					TEXT("State '%s' semantic GUID collides with user Blueprint variable '%s'."),
					*Declaration.Name.ToString(),
					*Blueprint.NewVariables[ExistingIndex].VarName.ToString());
				return false;
			}
			if (ExistingIndex != INDEX_NONE && MetadataIndex != INDEX_NONE &&
				ExistingIndex != MetadataIndex)
			{
				OutError = FString::Printf(
					TEXT("State '%s' has conflicting Blueprint GUID and metadata owners."),
					*Declaration.Name.ToString());
				return false;
			}
			if (ExistingIndex == INDEX_NONE)
			{
				ExistingIndex = MetadataIndex;
			}

			const int32 NameIndex = Blueprint.NewVariables.IndexOfByPredicate(
				[&Declaration](const FBPVariableDescription& Variable)
				{
					return Variable.VarName == Declaration.Name;
				});
			if (NameIndex != INDEX_NONE && NameIndex != ExistingIndex)
			{
				const FBPVariableDescription& Owner = Blueprint.NewVariables[NameIndex];
				FGuid OwnerStateId;
				const bool bGeneratedOwner = IsManagedState(Owner) &&
					Owner.HasMetaData(StateIdKey) &&
					ParseSemanticId(Owner.GetMetaData(StateIdKey), OwnerStateId);
				if (!bGeneratedOwner || DesiredIds.Contains(OwnerStateId))
				{
					OutError = FString::Printf(
						TEXT("State '%s' collides with Blueprint variable '%s' owned by a different identity."),
						*Declaration.Name.ToString(),
						*Owner.VarName.ToString());
					return false;
				}
			}
			if (FindFProperty<FProperty>(EffectiveParentClass, Declaration.Name) != nullptr)
			{
				OutError = FString::Printf(
					TEXT("State '%s' masks a property declared by parent class '%s'."),
					*Declaration.Name.ToString(),
					*GetPathNameSafe(EffectiveParentClass));
				return false;
			}

			FPlannedState& Planned = OutPlan.States.AddDefaulted_GetRef();
			Planned.Declaration = Declaration;
			Planned.AppliedDefault = Declaration.DefaultValue;
			if (ExistingIndex == INDEX_NONE)
			{
				++OutResult.AddedPropertyCount;
				OutResult.bChanged = true;
				continue;
			}

			Planned.bExisting = true;
			const FBPVariableDescription& Existing = Blueprint.NewVariables[ExistingIndex];
			Planned.ExistingName = Existing.VarName;
			if (!Existing.HasMetaData(DeclarationDefaultKey))
			{
				OutError = FString::Printf(
					TEXT("Generated Blueprint variable '%s' is missing its previous declaration default."),
					*Existing.VarName.ToString());
				return false;
			}
			FString CurrentDefault;
			if (!CanonicalCurrentDefault(Blueprint, Existing, CurrentDefault, OutError))
			{
				return false;
			}
			const FString PreviousDeclarationDefault = Existing.GetMetaData(DeclarationDefaultKey);
			const FProperty* ExistingProperty = Blueprint.GeneratedClass != nullptr
				                                    ? FindFProperty<FProperty>(
					                                    Blueprint.GeneratedClass, Existing.VarName)
				                                    : nullptr;
			const bool bSameType = Existing.VarType == Declaration.PinType;
			bool bCurrentMatchesPrevious = CurrentDefault == PreviousDeclarationDefault;
			if (IsCollectionProperty(ExistingProperty))
			{
				bCurrentMatchesPrevious = SerializedPropertyValueEquals(
					ExistingProperty, CurrentDefault, PreviousDeclarationDefault, OutError);
				if (!OutError.IsEmpty())
				{
					return false;
				}
			}
			Planned.bPreserveDefaultOverride = !bCurrentMatchesPrevious;
			if (Planned.bPreserveDefaultOverride)
			{
				if (Existing.VarType != Declaration.PinType)
				{
					OutError = FString::Printf(
						TEXT(
							"State '%s' changes type while its Blueprint default is overridden. Reset the override or migrate it explicitly."),
						*Declaration.Name.ToString());
					return false;
				}
				Planned.AppliedDefault = CurrentDefault;
				++OutResult.PreservedDefaultOverrideCount;
			}

			const bool bRename = Existing.VarName != Declaration.Name;
			if (bRename)
			{
				++OutResult.RenamedPropertyCount;
				OutResult.bChanged = true;
			}
			const FString FriendlyName = FName::NameToDisplayString(
				Declaration.Name.ToString(),
				Declaration.PinType.PinCategory == UEdGraphSchema_K2::PC_Boolean);
			const bool bGuidChanged = Existing.VarGuid != Declaration.Id;
			const bool bTypeChanged = Existing.VarType != Declaration.PinType;
			const bool bFriendlyNameChanged = Existing.FriendlyName != FriendlyName;
			const bool bCategoryChanged = Existing.Category.ToString() != Declaration.Category;
			const bool bFlagsChanged = Existing.PropertyFlags != Declaration.PropertyFlags ||
				Existing.RepNotifyFunc != Declaration.RepNotifyFunc || Existing.ReplicationCondition != Declaration.
				ReplicationCondition;
			bool bDefaultChanged = CurrentDefault != Planned.AppliedDefault;
			if (bSameType && IsCollectionProperty(ExistingProperty))
			{
				bDefaultChanged = !SerializedPropertyValueEquals(
					ExistingProperty, CurrentDefault, Planned.AppliedDefault, OutError);
				if (!OutError.IsEmpty())
				{
					return false;
				}
			}
			const bool bMarkerChanged = !HasMetadataValue(Existing, ManagedStateKey, TEXT("true"));
			const bool bStateIdChanged =
				!HasMetadataValue(Existing, StateIdKey, Declaration.SemanticId);
			const bool bMetadataTypeChanged = !HasMetadataValue(
				Existing,
				TypeMetadataNameKey,
				Declaration.TypeMetadataName);
			bool bDeclarationDefaultChanged = !HasMetadataValue(
				Existing,
				DeclarationDefaultKey,
				Declaration.DefaultValue);
			if (bSameType && IsCollectionProperty(ExistingProperty))
			{
				bDeclarationDefaultChanged = !SerializedPropertyValueEquals(
					ExistingProperty, PreviousDeclarationDefault, Declaration.DefaultValue, OutError);
				if (!OutError.IsEmpty())
				{
					return false;
				}
			}
			const bool bUpdate = bGuidChanged || bTypeChanged || bFriendlyNameChanged ||
				bCategoryChanged || bFlagsChanged || bDefaultChanged || bMarkerChanged ||
				bStateIdChanged || bMetadataTypeChanged || bDeclarationDefaultChanged;
			if (bUpdate)
			{
				++OutResult.UpdatedPropertyCount;
				OutResult.bChanged = true;
			}
		}

		OutResult.DeclaredStateCount = Declarations.Num();
		OutResult.RemovedPropertyCount = OutPlan.StaleGeneratedVariables.Num();
		OutResult.bChanged |= !OutPlan.StaleGeneratedVariables.IsEmpty();
		return true;
	}

	bool BuildFunctionPlan(
		const UBlueprint& Blueprint,
		const UClass* EffectiveParentClass,
		TConstArrayView<FFunctionDeclaration> Declarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError)
	{
		TSet<FGuid> DesiredIds;
		for (const FFunctionDeclaration& Declaration : Declarations)
		{
			DesiredIds.Add(Declaration.Id);
		}

		TMap<FGuid, UEdGraph*> ExistingById;
		TArray<UEdGraph*> ExistingGraphs;
		ExistingGraphs.Reserve(
			Blueprint.FunctionGraphs.Num() + Blueprint.ImplementedInterfaces.Num() * 4);
		for (UEdGraph* Graph : Blueprint.FunctionGraphs)
		{
			ExistingGraphs.AddUnique(Graph);
		}
		for (const FBPInterfaceDescription& Interface : Blueprint.ImplementedInterfaces)
		{
			for (UEdGraph* Graph : Interface.Graphs)
			{
				ExistingGraphs.AddUnique(Graph);
			}
		}
		for (UEdGraph* Graph : ExistingGraphs)
		{
			if (Graph == nullptr || !IsManagedFunctionGraph(Blueprint, *Graph))
			{
				continue;
			}
			FGuid Id;
			if (!TryReadManagedFunctionGraphId(Blueprint, *Graph, Id) ||
				ExistingById.Contains(Id))
			{
				OutError = FString::Printf(
					TEXT(
						"Generated Blueprint function graph '%s' has duplicate or invalid UnifiedScript.FunctionId metadata."),
					*GetPathNameSafe(Graph));
				return false;
			}
			ExistingById.Add(Id, Graph);
			if (!DesiredIds.Contains(Id) && !IsInterfaceGraph(Blueprint, Graph))
			{
				OutPlan.StaleGeneratedFunctionIds.Add(Id);
			}
		}

		for (const FFunctionDeclaration& Declaration : Declarations)
		{
			if (Declaration.bInterfaceFunction &&
				!ValidateInterfaceFunctionSignature(Declaration, OutError))
			{
				return false;
			}
			UEdGraph* const* Existing = ExistingById.Find(Declaration.Id);
			if (Declaration.bBlueprintOverride &&
				FindUserOwnedOverrideEvent(
					Blueprint,
					Declaration.InternalName) != nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed Blueprint override '%s' collides with a user-owned override event '%s'."),
					*Declaration.ManagedName.ToString(),
					*Declaration.InternalName.ToString());
				return false;
			}
			UEdGraph* NameOwner = FindFunctionGraphByName(
				Blueprint,
				Declaration.InternalName);
			if (NameOwner != nullptr &&
				(Existing == nullptr || NameOwner != *Existing))
			{
				const bool bManagedNameOwner = IsManagedFunctionGraph(Blueprint, *NameOwner);
				FGuid NameOwnerId;
				const bool bStaleManagedNameOwner =
					bManagedNameOwner &&
					TryReadManagedFunctionGraphId(Blueprint, *NameOwner, NameOwnerId) &&
					OutPlan.StaleGeneratedFunctionIds.Contains(NameOwnerId);
				const bool bReplacingStaleManagedOverride =
					Declaration.bBlueprintOverride &&
					Existing == nullptr &&
					bStaleManagedNameOwner;
				// Duplicate projections carry the old managed graph until the
				// stale-ID removal below runs.  Replace it only when the graph is
				// still provably managed and its persisted ID is actually stale;
				// a same-named user graph or an untrusted binding remains a
				// collision.
				if (!bManagedNameOwner ||
					(Declaration.bBlueprintOverride && !bReplacingStaleManagedOverride))
				{
					OutError = FString::Printf(
						TEXT("Managed function '%s' collides with user-owned Blueprint graph '%s'."),
						*Declaration.ManagedName.ToString(),
						*NameOwner->GetName());
					return false;
				}
			}
			if (!Declaration.bInterfaceFunction && !Declaration.bBlueprintOverride &&
				EffectiveParentClass != nullptr &&
				EffectiveParentClass->FindFunctionByName(
					Declaration.InternalName,
					EIncludeSuperFlag::IncludeSuper) != nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed function '%s' collides with parent function '%s'."),
					*Declaration.ManagedName.ToString(),
					*Declaration.InternalName.ToString());
				return false;
			}

			FPlannedFunction& Planned = OutPlan.Functions.AddDefaulted_GetRef();
			Planned.Declaration = Declaration;
			Planned.bExisting = Existing != nullptr;
			Planned.bNeedsUpdate = Existing == nullptr ||
				!FunctionGraphMatches(Blueprint, **Existing, Declaration);
			if (!Planned.bExisting)
			{
				++OutResult.AddedFunctionCount;
			}
			else if (Planned.bNeedsUpdate)
			{
				++OutResult.UpdatedFunctionCount;
			}
			OutResult.bChanged |= Planned.bNeedsUpdate;
		}

		OutResult.DeclaredFunctionCount = Declarations.Num();
		OutResult.RemovedFunctionCount = OutPlan.StaleGeneratedFunctionIds.Num();
		OutResult.bChanged |= !OutPlan.StaleGeneratedFunctionIds.IsEmpty();
		return true;
	}

	bool BuildLifecyclePlan(
		const UBlueprint& Blueprint,
		TConstArrayView<FLifecycleDeclaration> Declarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError)
	{
		OutPlan.LifecycleBindings.Reset();
		for (const FLifecycleDeclaration& Declaration : Declarations)
		{
			FFinareManagedLifecycleBinding Binding;
			Binding.ManagedName = Declaration.ManagedName;
			Binding.HookId = Declaration.Id;
			OutPlan.LifecycleBindings.Add(Declaration.Kind, MoveTemp(Binding));
		}

		const UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
		if (!Declarations.IsEmpty() && GeneratedClass == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Generated Blueprint '%s' cannot persist managed lifecycle identities."),
				*Blueprint.GetPathName());
			return false;
		}

		bool bMatches = GeneratedClass != nullptr &&
			GeneratedClass->ManagedLifecycleBindings.Num() ==
			OutPlan.LifecycleBindings.Num();
		if (bMatches)
		{
			for (const TPair<
				     EFinareManagedLifecycleHookKind,
				     FFinareManagedLifecycleBinding>& Pair :
			     OutPlan.LifecycleBindings)
			{
				const FFinareManagedLifecycleBinding* Existing =
					GeneratedClass->ManagedLifecycleBindings.Find(Pair.Key);
				if (Existing == nullptr ||
					Existing->ManagedName != Pair.Value.ManagedName ||
					Existing->HookId != Pair.Value.HookId)
				{
					bMatches = false;
					break;
				}
			}
		}

		OutPlan.bLifecycleBindingsChanged = !bMatches;
		OutResult.DeclaredLifecycleHookCount = Declarations.Num();
		OutResult.UpdatedLifecycleHookCount = bMatches ? 0 : Declarations.Num();
		OutResult.bChanged |= !bMatches;
		return true;
	}

	bool InputBindingMatches(
		const FFinareManagedInputActionBinding& Left,
		const FFinareManagedInputActionBinding& Right)
	{
		return Left.ManagedName == Right.ManagedName &&
			Left.BindingId == Right.BindingId &&
			Left.ActionPath == Right.ActionPath &&
			Left.TriggerEvent == Right.TriggerEvent &&
			Left.ValueType == Right.ValueType &&
			Left.bConsumeInput == Right.bConsumeInput;
	}

	bool DelegateBindingMatches(
		const FFinareManagedDelegateBinding& Left,
		const FFinareManagedDelegateBinding& Right)
	{
		return Left.ManagedName == Right.ManagedName &&
			Left.BindingId == Right.BindingId &&
			Left.SourceTypePath == Right.SourceTypePath &&
			Left.EventPath == Right.EventPath &&
			Left.Source == Right.Source &&
			Left.SourceMember == Right.SourceMember;
	}

	bool InterfaceBindingMatches(
		const FFinareManagedInterfaceFunctionBinding& Left,
		const FFinareManagedInterfaceFunctionBinding& Right)
	{
		return Left.InterfacePath == Right.InterfacePath &&
			Left.FunctionName == Right.FunctionName &&
			Left.ManagedName == Right.ManagedName &&
			Left.BindingId == Right.BindingId &&
			Left.FunctionId == Right.FunctionId;
	}

	TArray<FFinareManagedInterfaceFunctionBinding> BindingsForInterface(
		const TArray<FFinareManagedInterfaceFunctionBinding>& Bindings,
		const FString& InterfacePath)
	{
		TArray<FFinareManagedInterfaceFunctionBinding> Result;
		for (const FFinareManagedInterfaceFunctionBinding& Binding : Bindings)
		{
			if (Binding.InterfacePath == InterfacePath)
			{
				Result.Add(Binding);
			}
		}
		return Result;
	}

	bool BuildGameplayBindingPlan(
		const UBlueprint& Blueprint,
		TConstArrayView<FInputActionDeclaration> InputDeclarations,
		TConstArrayView<FDelegateBindingDeclaration> DelegateDeclarations,
		TConstArrayView<FInterfaceFunctionDeclaration> InterfaceDeclarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError)
	{
		OutPlan.InputBindings.Reset();
		OutPlan.InputBindings.Reserve(InputDeclarations.Num());
		for (const FInputActionDeclaration& Declaration : InputDeclarations)
		{
			FFinareManagedInputActionBinding& Binding =
				OutPlan.InputBindings.AddDefaulted_GetRef();
			Binding.ManagedName = Declaration.ManagedName;
			Binding.BindingId = Declaration.BindingId;
			Binding.ActionPath = Declaration.ActionPath;
			Binding.TriggerEvent = Declaration.TriggerEvent;
			Binding.ValueType = Declaration.ValueType;
			Binding.bConsumeInput = Declaration.bConsumeInput;
		}

		OutPlan.DelegateBindings.Reset();
		OutPlan.DelegateBindings.Reserve(DelegateDeclarations.Num());
		for (const FDelegateBindingDeclaration& Declaration : DelegateDeclarations)
		{
			FFinareManagedDelegateBinding& Binding =
				OutPlan.DelegateBindings.AddDefaulted_GetRef();
			Binding.ManagedName = Declaration.ManagedName;
			Binding.BindingId = Declaration.BindingId;
			Binding.SourceTypePath = Declaration.SourceTypePath;
			Binding.EventPath = Declaration.EventPath;
			Binding.Source = Declaration.Source;
			Binding.SourceMember = Declaration.SourceMember;
		}

		OutPlan.InterfaceBindings.Reset();
		OutPlan.InterfaceBindings.Reserve(InterfaceDeclarations.Num());
		for (const FInterfaceFunctionDeclaration& Declaration : InterfaceDeclarations)
		{
			FFinareManagedInterfaceFunctionBinding& Binding =
				OutPlan.InterfaceBindings.AddDefaulted_GetRef();
			Binding.InterfacePath = Declaration.InterfacePath;
			Binding.FunctionName = Declaration.FunctionName;
			Binding.ManagedName = Declaration.ManagedName;
			Binding.BindingId = Declaration.BindingId;
			Binding.FunctionId = Declaration.FunctionId;
		}

		const UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
		if ((!InputDeclarations.IsEmpty() || !DelegateDeclarations.IsEmpty() ||
			!InterfaceDeclarations.IsEmpty()) && GeneratedClass == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Generated Blueprint '%s' cannot persist managed gameplay bindings."),
				*Blueprint.GetPathName());
			return false;
		}

		const TArray<FFinareManagedInputActionBinding> EmptyInputs;
		const TArray<FFinareManagedDelegateBinding> EmptyDelegates;
		const TArray<FFinareManagedInterfaceFunctionBinding> EmptyInterfaces;
		const TArray<FFinareManagedInputActionBinding>& PreviousInputs =
			GeneratedClass != nullptr
				? GeneratedClass->ManagedInputActionBindings
				: EmptyInputs;
		const TArray<FFinareManagedDelegateBinding>& PreviousDelegates =
			GeneratedClass != nullptr
				? GeneratedClass->ManagedDelegateBindings
				: EmptyDelegates;
		const TArray<FFinareManagedInterfaceFunctionBinding>& PreviousInterfaces =
			GeneratedClass != nullptr
				? GeneratedClass->ManagedInterfaceBindings
				: EmptyInterfaces;

		const bool bInputsMatch = BindingArraysMatch(
			PreviousInputs,
			OutPlan.InputBindings,
			InputBindingMatches);
		const bool bDelegatesMatch = BindingArraysMatch(
			PreviousDelegates,
			OutPlan.DelegateBindings,
			DelegateBindingMatches);
		const bool bInterfacesMatch = BindingArraysMatch(
			PreviousInterfaces,
			OutPlan.InterfaceBindings,
			InterfaceBindingMatches);

		TSet<FString> ExistingInterfacePaths;
		for (const FBPInterfaceDescription& Existing : Blueprint.ImplementedInterfaces)
		{
			if (const UClass* InterfaceClass = Existing.Interface.Get())
			{
				ExistingInterfacePaths.Add(InterfaceClass->GetPathName());
			}
		}
		TSet<FString> PreviousInterfacePaths;
		for (const FFinareManagedInterfaceFunctionBinding& Binding : PreviousInterfaces)
		{
			PreviousInterfacePaths.Add(Binding.InterfacePath);
		}
		TSet<FString> ExpectedInterfacePaths;
		for (const FFinareManagedInterfaceFunctionBinding& Binding :
		     OutPlan.InterfaceBindings)
		{
			ExpectedInterfacePaths.Add(Binding.InterfacePath);
		}

		TSet<FString> AllManagedInterfacePaths = PreviousInterfacePaths;
		AllManagedInterfacePaths.Append(ExpectedInterfacePaths);
		for (const FString& InterfacePath : AllManagedInterfacePaths)
		{
			const bool bWasGenerated = PreviousInterfacePaths.Contains(InterfacePath);
			const bool bExpected = ExpectedInterfacePaths.Contains(InterfacePath);
			const bool bExists = ExistingInterfacePaths.Contains(InterfacePath);
			if (bExpected && !bWasGenerated && bExists)
			{
				OutError = FString::Printf(
					TEXT("Managed interface '%s' collides with a user-owned Blueprint interface on '%s'."),
					*InterfacePath,
					*Blueprint.GetPathName());
				return false;
			}

			const TArray<FFinareManagedInterfaceFunctionBinding> PreviousForPath =
				BindingsForInterface(PreviousInterfaces, InterfacePath);
			const TArray<FFinareManagedInterfaceFunctionBinding> ExpectedForPath =
				BindingsForInterface(OutPlan.InterfaceBindings, InterfacePath);
			const bool bRouteMatches = BindingArraysMatch(
				PreviousForPath,
				ExpectedForPath,
				InterfaceBindingMatches);
			const bool bRefreshOwnedInterface =
				bWasGenerated && bExpected && !bRouteMatches;
			if (bExists && (bRefreshOwnedInterface || (bWasGenerated && !bExpected)))
			{
				OutPlan.InterfacePathsToRemove.Add(InterfacePath);
			}
			if (bExpected && (!bExists || bRefreshOwnedInterface))
			{
				OutPlan.InterfacePathsToAdd.Add(InterfacePath);
			}
		}
		OutPlan.InterfacePathsToRemove.Sort();
		OutPlan.InterfacePathsToAdd.Sort();

		OutPlan.bGameplayBindingsChanged = !bInputsMatch || !bDelegatesMatch ||
			!bInterfacesMatch || !OutPlan.InterfacePathsToRemove.IsEmpty() ||
			!OutPlan.InterfacePathsToAdd.IsEmpty();
		OutResult.DeclaredInputBindingCount = InputDeclarations.Num();
		OutResult.UpdatedInputBindingCount = bInputsMatch ? 0 : InputDeclarations.Num();
		OutResult.DeclaredDelegateBindingCount = DelegateDeclarations.Num();
		OutResult.UpdatedDelegateBindingCount =
			bDelegatesMatch ? 0 : DelegateDeclarations.Num();
		OutResult.DeclaredInterfaceBindingCount = InterfaceDeclarations.Num();
		OutResult.UpdatedInterfaceBindingCount =
			bInterfacesMatch ? 0 : InterfaceDeclarations.Num();
		for (FPlannedFunction& Planned : OutPlan.Functions)
		{
			if (!Planned.Declaration.bInterfaceFunction || Planned.bNeedsUpdate)
			{
				continue;
			}
			const bool bInterfaceWillBeRecreated =
				Planned.Declaration.InterfacePaths.ContainsByPredicate(
					[&OutPlan](const FString& InterfacePath)
					{
						return OutPlan.InterfacePathsToAdd.Contains(InterfacePath);
					});
			if (bInterfaceWillBeRecreated)
			{
				Planned.bNeedsUpdate = true;
				++OutResult.UpdatedFunctionCount;
			}
		}
		OutResult.bChanged |= OutPlan.bGameplayBindingsChanged;
		return true;
	}
}
