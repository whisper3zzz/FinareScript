#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool PrepareParentChange(UBlueprint& Blueprint, UClass& NewParent, FString& OutError)
	{
		UFinareAsset* ScriptAsset = nullptr;
		if (const UFinareBlueprint* UnifiedBlueprint = Cast<UFinareBlueprint>(&Blueprint))
		{
			ScriptAsset = UnifiedBlueprint->ScriptAsset.Get();
		}
		const bool bWasOrdinaryActor = IsOrdinaryActorParent(Blueprint.ParentClass);
		const bool bWillBeOrdinaryActor = IsOrdinaryActorParent(&NewParent);
		UFinareComponent* ExistingComponent = ScriptAsset != nullptr &&
			ScriptAsset->ScriptClassKind == EFinareClassKind::Actor
			? FindManagedScriptComponent(Blueprint.GeneratedClass)
			: nullptr;
		Blueprint.Modify();
		if (Blueprint.SimpleConstructionScript != nullptr)
		{
			Blueprint.SimpleConstructionScript->Modify();
			for (USCS_Node* Node : Blueprint.SimpleConstructionScript->GetAllNodes())
			{
				if (Node != nullptr)
				{
					Node->Modify();
				}
			}
		}
		if (ScriptAsset != nullptr &&
			ScriptAsset->ScriptClassKind == EFinareClassKind::Actor &&
			bWasOrdinaryActor && !bWillBeOrdinaryActor &&
			!RemoveOrdinaryActorScriptComponent(Blueprint, *ScriptAsset, OutError))
		{
			return false;
		}
		Blueprint.ParentClass = &NewParent;
		if (ScriptAsset != nullptr &&
			ScriptAsset->ScriptClassKind == EFinareClassKind::Actor &&
			bWillBeOrdinaryActor &&
			!EnsureOrdinaryActorScriptComponent(
				Blueprint,
				*ScriptAsset,
				ExistingComponent,
				OutError))
		{
			return false;
		}
		if (Blueprint.SimpleConstructionScript != nullptr)
		{
			Blueprint.SimpleConstructionScript->ValidateSceneRootNodes();
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(&Blueprint);
		if (UBlueprintGeneratedClass* GeneratedClass =
			Cast<UBlueprintGeneratedClass>(Blueprint.GeneratedClass))
		{
			GeneratedClass->PrepareToConformSparseClassData(NewParent.GetSparseClassDataStruct());
		}
		OutError.Reset();
		return true;
	}

	UClass* LoadExactParentClass(const FString& Path, FString& OutError)
	{
		UObject* Loaded = StaticLoadObject(UClass::StaticClass(), nullptr, *Path);
		UClass* Result = Cast<UClass>(Loaded);
		if (Result == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Finare class binding base '%s' could not be loaded exactly."),
				*Path);
			return nullptr;
		}
		if (!Result->GetPathName().Equals(Path, ESearchCase::CaseSensitive))
		{
			OutError = FString::Printf(
				TEXT("Finare class binding base '%s' resolved to '%s'; redirects are not accepted."),
				*Path,
				*Result->GetPathName());
			return nullptr;
		}
		return Result;
	}

	bool ValidateParentFamily(
		const UFinareAsset& ScriptAsset,
		UClass& ParentClass,
		FString& OutError)
	{
		if (ParentClass.HasAnyClassFlags(CLASS_Interface | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			OutError = FString::Printf(
				TEXT("Finare class binding base '%s' is an interface, deprecated class, or newer-version class."),
				*ParentClass.GetPathName());
			return false;
		}

		bool bFamilyMatches = false;
		bool bCarrierMatches = false;
		switch (ScriptAsset.ScriptClassKind)
		{
		case EFinareClassKind::Actor:
			bFamilyMatches = ParentClass.IsChildOf(AActor::StaticClass());
			bCarrierMatches = ParentClass.IsChildOf(AFinareActor::StaticClass()) ||
				IsOrdinaryActorParent(&ParentClass);
			break;
		case EFinareClassKind::ActorComponent:
			bFamilyMatches = ParentClass.IsChildOf(UActorComponent::StaticClass());
			// Managed execution uses an internal UFinareComponent sidecar; the
			// generated native component itself is the receiver.  Any legal UE
			// ActorComponent family is therefore valid here.
			bCarrierMatches = bFamilyMatches;
			break;
		case EFinareClassKind::Object:
			bFamilyMatches = ParentClass.IsChildOf(UObject::StaticClass()) &&
				!ParentClass.IsChildOf(AActor::StaticClass()) &&
				!ParentClass.IsChildOf(UActorComponent::StaticClass()) &&
				!ParentClass.IsChildOf(UBlueprintFunctionLibrary::StaticClass());
			// Ordinary UObject Script Classes use a World-owned internal
			// execution sidecar.  The receiver itself remains the generated
			// UObject, so no FinareObject carrier parent is required.
			bCarrierMatches = bFamilyMatches;
			break;
		case EFinareClassKind::BlueprintFunctionLibrary:
			bFamilyMatches = ParentClass.IsChildOf(UBlueprintFunctionLibrary::StaticClass());
			bCarrierMatches = bFamilyMatches;
			break;
		default:
			break;
		}
		if (!bFamilyMatches)
		{
			OutError = FString::Printf(
				TEXT("Finare class binding base '%s' is not compatible with class kind %d."),
				*ParentClass.GetPathName(),
				static_cast<int32>(ScriptAsset.ScriptClassKind));
			return false;
		}
		if (!bCarrierMatches)
		{
			OutError = FString::Printf(
				TEXT(
					"Finare class binding base '%s' requires composition: its behavior carrier is not compatible with class kind %d."),
				*ParentClass.GetPathName(),
				static_cast<int32>(ScriptAsset.ScriptClassKind));
			return false;
		}
		OutError.Reset();
		return true;
	}

	bool BuildParentChangePlan(
		UFinareAsset& ScriptAsset,
		UBlueprint& Blueprint,
		const TOptional<FFinareClassBindingDeclaration>& Binding,
		FParentChangePlan& OutPlan,
		FString& OutError)
	{
		OutPlan = FParentChangePlan();
		OutPlan.CurrentParent = Blueprint.ParentClass;
		if (!Binding.IsSet() || !Binding->BaseClassPath.IsSet())
		{
			OutError.Reset();
			return true;
		}

		const FString& RequestedPath = Binding->BaseClassPath.GetValue();
		UClass* RequestedParent = LoadExactParentClass(RequestedPath, OutError);
		if (RequestedParent == nullptr || !ValidateParentFamily(ScriptAsset, *RequestedParent, OutError))
		{
			return false;
		}
		if (RequestedParent == Blueprint.GeneratedClass ||
			(Blueprint.GeneratedClass != nullptr &&
				RequestedParent->IsChildOf(Blueprint.GeneratedClass)))
		{
			OutError = FString::Printf(
				TEXT("Finare class binding base '%s' would create a self or descendant cycle."),
				*RequestedPath);
			return false;
		}
		for (UClass* Cursor = RequestedParent; Cursor != nullptr; Cursor = Cursor->GetSuperClass())
		{
			const UFinareBlueprintGeneratedClass* ManagedParent =
				Cast<UFinareBlueprintGeneratedClass>(Cursor);
			if (ManagedParent != nullptr && ManagedParent->ManagedScriptAsset != nullptr &&
				ManagedParent->ManagedScriptAsset != &ScriptAsset)
			{
				OutError = FString::Printf(
					TEXT(
						"Finare class binding base '%s' has an unrelated managed-generated owner '%s' in its ancestry."),
					*RequestedPath,
					*Cursor->GetPathName());
				return false;
			}
		}

		if (Blueprint.ParentClass == nullptr ||
			!Blueprint.ParentClass->GetPathName().Equals(RequestedPath, ESearchCase::CaseSensitive))
		{
			OutPlan.RequestedParent = RequestedParent;
			OutPlan.bChanged = Blueprint.ParentClass != RequestedParent;
		}
		auto RejectActiveManagedInstances = [&Blueprint, &OutError]() -> bool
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
						(Blueprint.GeneratedClass != nullptr && ActiveClass->
							IsChildOf(Blueprint.GeneratedClass.Get()))))
				{
					OutError = FString::Printf(
						TEXT(
							"Cannot change parent of Blueprint '%s' while a managed instance is active; stop the affected World first."),
						*Blueprint.GetPathName());
					return false;
				}
			}
			return true;
		};
		if (OutPlan.bChanged && !RejectActiveManagedInstances())
		{
			return false;
		}
		OutError.Reset();
		return true;
	}

	bool ParseSemanticId(const FString& SemanticId, FGuid& OutId)
	{
		FString Digits = SemanticId;
		return Digits.RemoveFromStart(TEXT("us_")) &&
			Digits.Len() == 32 &&
			FGuid::ParseExact(Digits, EGuidFormats::Digits, OutId);
	}

	bool TryCanonicalEnumName(const UEnum* Enum, int64 Value, FString& OutName)
	{
		OutName.Reset();
		return Enum != nullptr && Enum->IsValidEnumValue(Value) &&
			Enum->FindAuthoredNameStringByValue(OutName, Value) && !OutName.IsEmpty();
	}

	bool IsBlueprintEnumValue(int64 Value)
	{
		// K2 exposes reflected UEnums as PC_Byte pins, including enum classes.
		return Value >= 0 && Value <= 255;
	}

	bool IsManagedState(const FBPVariableDescription& Variable)
	{
		return Variable.HasMetaData(ManagedStateKey) &&
			Variable.GetMetaData(ManagedStateKey) == TEXT("true");
	}

	int32 FindVariableByGuid(const UBlueprint& Blueprint, const FGuid& Id)
	{
		return Blueprint.NewVariables.IndexOfByPredicate(
			[&Id](const FBPVariableDescription& Variable)
			{
				return Variable.VarGuid == Id;
			});
	}

	int32 FindVariableByStateId(const UBlueprint& Blueprint, const FString& SemanticId)
	{
		return Blueprint.NewVariables.IndexOfByPredicate(
			[&SemanticId](const FBPVariableDescription& Variable)
			{
				return IsManagedState(Variable) &&
					Variable.HasMetaData(StateIdKey) &&
					Variable.GetMetaData(StateIdKey) == SemanticId;
			});
	}

	bool ValidateAddedStateNameConflicts(
		const UBlueprint& Blueprint,
		TConstArrayView<FStateDeclaration> Declarations,
		FString& OutError)
	{
		OutError.Reset();
		if (Blueprint.GeneratedClass == nullptr)
		{
			return true;
		}

		TArray<const FStateDeclaration*> AddedDeclarations;
		for (const FStateDeclaration& Declaration : Declarations)
		{
			int32 ExistingIndex = FindVariableByGuid(Blueprint, Declaration.Id);
			if (ExistingIndex == INDEX_NONE)
			{
				ExistingIndex = FindVariableByStateId(Blueprint, Declaration.SemanticId);
			}
			const bool bNameChanged = ExistingIndex != INDEX_NONE &&
				Blueprint.NewVariables[ExistingIndex].VarName != Declaration.Name;
			if (ExistingIndex == INDEX_NONE || bNameChanged)
			{
				AddedDeclarations.Add(&Declaration);
			}
		}
		if (AddedDeclarations.IsEmpty())
		{
			return true;
		}

		for (TObjectIterator<UBlueprint> It; It; ++It)
		{
			UBlueprint* Descendant = *It;
			UClass* DescendantClass = Descendant != nullptr
				                          ? Descendant->GeneratedClass
				                          : nullptr;
			if (Descendant == nullptr || DescendantClass == nullptr ||
				DescendantClass == Blueprint.GeneratedClass ||
				!DescendantClass->IsChildOf(Blueprint.GeneratedClass) ||
				DescendantClass->HasAnyClassFlags(CLASS_NewerVersionExists | CLASS_Deprecated) ||
				DescendantClass->ClassGeneratedBy != Descendant)
			{
				continue;
			}
			for (const FBPVariableDescription& Variable : Descendant->NewVariables)
			{
				if (IsManagedState(Variable))
				{
					continue;
				}
				for (const FStateDeclaration* Declaration : AddedDeclarations)
				{
					if (Variable.VarName == Declaration->Name)
					{
						OutError = FString::Printf(
							TEXT(
								"New state '%s' conflicts with user Blueprint variable '%s' on loaded descendant '%s'."),
							*Declaration->Name.ToString(),
							*Variable.VarName.ToString(),
							*Descendant->GetPathName());
						return false;
					}
				}
			}
		}
		return true;
	}

	bool ResolvePinType(
		const FString& TypeKind,
		const FString& MetadataName,
		FEdGraphPinType& OutType,
		const FFunctionValueTypeDeclaration* UnrealType)
	{
		OutType = FEdGraphPinType();
		if (TypeKind == TEXT("object") && UnrealType != nullptr &&
			(UnrealType->Kind == EFunctionValueTypeKind::Object || UnrealType->Kind == EFunctionValueTypeKind::Interface))
		{
			UClass* Class = LoadObject<UClass>(nullptr, *UnrealType->UnrealTypePath);
			const bool bInterface = UnrealType->Kind == EFunctionValueTypeKind::Interface;
			if (Class == nullptr || Class->GetPathName() != UnrealType->UnrealTypePath ||
				Class->GetName() != UnrealType->UnrealNativeName || Class->HasAnyClassFlags(CLASS_Interface) != bInterface)
				return false;
			OutType.PinCategory = bInterface ? UEdGraphSchema_K2::PC_Interface : UEdGraphSchema_K2::PC_Object;
			OutType.PinSubCategoryObject = Class;
			return true;
		}
		if (TypeKind == TEXT("boolean") && MetadataName == TEXT("System.Boolean"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
			return true;
		}
		if (TypeKind == TEXT("integer"))
		{
			if (MetadataName == TEXT("System.Byte"))
			{
				OutType.PinCategory = UEdGraphSchema_K2::PC_Byte;
				return true;
			}
			if (MetadataName == TEXT("System.Int32"))
			{
				OutType.PinCategory = UEdGraphSchema_K2::PC_Int;
				return true;
			}
			if (MetadataName == TEXT("System.Int64"))
			{
				OutType.PinCategory = UEdGraphSchema_K2::PC_Int64;
				return true;
			}
			return false;
		}
		if (TypeKind == TEXT("floatingPoint"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Real;
			if (MetadataName == TEXT("System.Single"))
			{
				OutType.PinSubCategory = UEdGraphSchema_K2::PC_Float;
				return true;
			}
			if (MetadataName == TEXT("System.Double"))
			{
				OutType.PinSubCategory = UEdGraphSchema_K2::PC_Double;
				return true;
			}
			return false;
		}
		if (TypeKind == TEXT("string") && MetadataName == TEXT("System.String"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_String;
			return true;
		}
		if (TypeKind == TEXT("name") &&
			MetadataName == TEXT("Finare.Unreal.UnrealName"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Name;
			return true;
		}
		if (TypeKind == TEXT("text") &&
			MetadataName == TEXT("Finare.Unreal.UnrealText"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Text;
			return true;
		}
		if (TypeKind == TEXT("object") &&
			MetadataName == TEXT("Finare.Unreal.UnrealObjectHandle"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Object;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		if (TypeKind == TEXT("class") &&
			MetadataName == TEXT("Finare.Unreal.UnrealClassHandle"))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Class;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		if (TypeKind == TEXT("softObject") &&
			MetadataName == TEXT("Finare.Unreal.UnrealSoftObjectHandle") &&
			(UnrealType == nullptr || UnrealType->Kind == EFunctionValueTypeKind::None))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_SoftObject;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		if (TypeKind == TEXT("softClass") &&
			MetadataName == TEXT("Finare.Unreal.UnrealSoftClassHandle") &&
			(UnrealType == nullptr || UnrealType->Kind == EFunctionValueTypeKind::None))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_SoftClass;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		if (TypeKind == TEXT("enum") && UnrealType != nullptr &&
			UnrealType->Kind == EFunctionValueTypeKind::Enum)
		{
			UEnum* Enum = LoadObject<UEnum>(nullptr, *UnrealType->UnrealTypePath);
			if (Enum == nullptr || Enum->GetPathName() != UnrealType->UnrealTypePath ||
				Enum->GetName() != UnrealType->UnrealNativeName)
			{
				return false;
			}
			OutType.PinCategory = UEdGraphSchema_K2::PC_Byte;
			OutType.PinSubCategoryObject = Enum;
			return true;
		}
		if (TypeKind == TEXT("struct") && UnrealType != nullptr &&
			UnrealType->Kind == EFunctionValueTypeKind::Struct &&
			(MetadataName == TEXT("Finare.Unreal.UnrealVector") ||
				MetadataName == TEXT("Finare.Unreal.UnrealRotator") ||
				MetadataName == TEXT("Finare.Unreal.UnrealTransform")) &&
			(MetadataName == TEXT("Finare.Unreal.UnrealVector")
				 ? UnrealType->UnrealTypePath == TEXT("/Script/CoreUObject.Vector")
				 : MetadataName == TEXT("Finare.Unreal.UnrealRotator")
				 ? UnrealType->UnrealTypePath == TEXT("/Script/CoreUObject.Rotator")
				 : UnrealType->UnrealTypePath == TEXT("/Script/CoreUObject.Transform")))
		{
			UScriptStruct* Struct = LoadObject<UScriptStruct>(
				nullptr,
				*UnrealType->UnrealTypePath);
			if (Struct == nullptr || Struct->GetName() != UnrealType->UnrealNativeName)
			{
				return false;
			}
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			OutType.PinSubCategoryObject = Struct;
			return true;
		}
		return false;
	}

	bool ResolveFunctionPinType(
		const FString& MetadataName,
		const FFunctionValueTypeDeclaration& ValueType,
		bool bAllowVoid,
		FEdGraphPinType& OutType,
		bool& bOutHasValue)
	{
		bOutHasValue = MetadataName != TEXT("System.Void");
		if (!bOutHasValue)
		{
			OutType = FEdGraphPinType();
			return bAllowVoid;
		}
		if (ValueType.Kind == EFunctionValueTypeKind::Array ||
			ValueType.Kind == EFunctionValueTypeKind::Set ||
			ValueType.Kind == EFunctionValueTypeKind::Map)
		{
			const bool bMap = ValueType.Kind == EFunctionValueTypeKind::Map;
			const FString Definition = bMap
				                           ? TEXT("System.Collections.Generic.IReadOnlyDictionary")
				                           : ValueType.Kind == EFunctionValueTypeKind::Array
				                           ? TEXT("System.Collections.Generic.IReadOnlyList")
				                           : TEXT("System.Collections.Generic.IReadOnlySet");
			if (ValueType.TypeArguments.Num() != (bMap ? 2 : 1) ||
				ValueType.ArgumentMetadataNames.Num() != ValueType.TypeArguments.Num() ||
				MetadataName != Definition + TEXT("<") +
				FString::Join(ValueType.ArgumentMetadataNames, TEXT(", ")) + TEXT(">"))
			{
				return false;
			}
			bool bHasElement = false;
			if (!ResolveFunctionPinType(ValueType.ArgumentMetadataNames[0], ValueType.TypeArguments[0],
			                            false, OutType, bHasElement) || !bHasElement || OutType.IsContainer() ||
				(ValueType.Kind != EFunctionValueTypeKind::Array &&
					!FBlueprintEditorUtils::HasGetTypeHash(OutType)))
			{
				return false;
			}
			OutType.ContainerType = bMap
				                        ? EPinContainerType::Map
				                        : ValueType.Kind == EFunctionValueTypeKind::Array
				                        ? EPinContainerType::Array
				                        : EPinContainerType::Set;
			if (bMap)
			{
				FEdGraphPinType MappedType;
				if (!ResolveFunctionPinType(ValueType.ArgumentMetadataNames[1], ValueType.TypeArguments[1],
				                            false, MappedType, bHasElement) || !bHasElement || MappedType.IsContainer())
				{
					return false;
				}
				OutType.PinValueType.TerminalCategory = MappedType.PinCategory;
				OutType.PinValueType.TerminalSubCategory = MappedType.PinSubCategory;
				OutType.PinValueType.TerminalSubCategoryObject = MappedType.PinSubCategoryObject;
			}
			return true;
		}
		if (ValueType.Kind == EFunctionValueTypeKind::Object || ValueType.Kind == EFunctionValueTypeKind::Interface)
			return ResolvePinType(TEXT("object"), MetadataName, OutType, &ValueType);
		if (ValueType.Kind == EFunctionValueTypeKind::Enum)
		{
			UEnum* Enum = LoadObject<UEnum>(nullptr, *ValueType.UnrealTypePath);
			if (Enum == nullptr || Enum->GetName() != ValueType.UnrealNativeName)
			{
				return false;
			}
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Byte;
			OutType.PinSubCategoryObject = Enum;
			return true;
		}
		if (ValueType.Kind == EFunctionValueTypeKind::Struct)
		{
			UScriptStruct* Struct = LoadObject<UScriptStruct>(nullptr, *ValueType.UnrealTypePath);
			if (Struct == nullptr)
			{
				return false;
			}
			for (const TArray<FName>& FieldPath : ValueType.StructFieldPaths)
			{
				const UStruct* Owner = Struct;
				const FProperty* Field = nullptr;
				for (int32 Index = 0; Index < FieldPath.Num(); ++Index)
				{
					if (Owner != nullptr)
					{
						Field = FindFProperty<FProperty>(Owner, FieldPath[Index]);
					}
					else if (const FArrayProperty* Array = CastField<FArrayProperty>(Field);
						Array && FieldPath[Index] == FName(TEXT("$element")))
					{
						Field = Array->Inner;
					}
					else if (const FSetProperty* Set = CastField<FSetProperty>(Field);
						Set && FieldPath[Index] == FName(TEXT("$element")))
					{
						Field = Set->ElementProp;
					}
					else if (const FMapProperty* Map = CastField<FMapProperty>(Field))
					{
						Field = FieldPath[Index] == FName(TEXT("$key"))
							        ? Map->KeyProp
							        : FieldPath[Index] == FName(TEXT("$value"))
							        ? Map->ValueProp
							        : nullptr;
					}
					else
					{
						Field = nullptr;
					}
					if (Field == nullptr)
					{
						return false;
					}
					if (Index + 1 < FieldPath.Num())
					{
						const FStructProperty* Nested = CastField<FStructProperty>(Field);
						Owner = Nested != nullptr ? Nested->Struct : nullptr;
					}
				}
			}
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			OutType.PinSubCategoryObject = Struct;
			return true;
		}
		FString TypeKind;
		if (MetadataName == TEXT("System.Boolean"))
		{
			TypeKind = TEXT("boolean");
		}
		else if (MetadataName == TEXT("System.Byte") ||
			MetadataName == TEXT("System.Int32") ||
			MetadataName == TEXT("System.Int64"))
		{
			TypeKind = TEXT("integer");
		}
		else if (MetadataName == TEXT("System.Single") ||
			MetadataName == TEXT("System.Double"))
		{
			TypeKind = TEXT("floatingPoint");
		}
		else if (MetadataName == TEXT("System.String"))
		{
			TypeKind = TEXT("string");
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealName"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Name;
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealText"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Text;
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealSoftObjectHandle") ||
			MetadataName == TEXT("Finare.Unreal.UnrealSoftClassHandle"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = MetadataName.EndsWith(TEXT("UnrealSoftClassHandle"))
				                      ? UEdGraphSchema_K2::PC_SoftClass
				                      : UEdGraphSchema_K2::PC_SoftObject;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealObjectHandle"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Object;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealClassHandle"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Class;
			OutType.PinSubCategoryObject = UObject::StaticClass();
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealVector"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			OutType.PinSubCategoryObject = TBaseStructure<FVector>::Get();
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealRotator"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			OutType.PinSubCategoryObject = TBaseStructure<FRotator>::Get();
			return true;
		}
		else if (MetadataName == TEXT("Finare.Unreal.UnrealTransform"))
		{
			OutType = FEdGraphPinType();
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			OutType.PinSubCategoryObject = TBaseStructure<FTransform>::Get();
			return true;
		}
		else
		{
			return false;
		}
		return ResolvePinType(TypeKind, MetadataName, OutType);
	}

	FEdGraphPinType MakeWorldContextPinType()
	{
		FEdGraphPinType Result;
		Result.PinCategory = UEdGraphSchema_K2::PC_Object;
		Result.PinSubCategoryObject = UObject::StaticClass();
		return Result;
	}

	FName MakeManagedFunctionInternalName(const FGuid& Id)
	{
		return FName(*FString::Printf(
			TEXT("USF_%s"),
			*Id.ToString(EGuidFormats::Digits).ToLower()));
	}

	const FName& EffectiveParameterName(const FFunctionParameterDeclaration& Parameter)
	{
		return Parameter.NativeName.IsNone() ? Parameter.Name : Parameter.NativeName;
	}

	const TCHAR* ParameterDirectionName(EFinareManagedParameterDirection Direction)
	{
		switch (Direction)
		{
		case EFinareManagedParameterDirection::Input: return TEXT("input");
		case EFinareManagedParameterDirection::Output: return TEXT("out");
		case EFinareManagedParameterDirection::InputOutput: return TEXT("ref");
		default: return TEXT("unknown");
		}
	}
}
