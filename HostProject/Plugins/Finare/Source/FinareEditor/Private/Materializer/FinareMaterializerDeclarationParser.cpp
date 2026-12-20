#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool ParseDeclaration(
		UFinareAsset& ScriptAsset,
		const UBlueprint& Blueprint,
		const UClass* ProspectiveParentClass,
		const FString& DeclarationJson,
		TArray<FStateDeclaration>& OutStates,
		TArray<FFunctionDeclaration>& OutFunctions,
		TArray<FLifecycleDeclaration>& OutLifecycleHooks,
		TArray<FInputActionDeclaration>& OutInputBindings,
		TArray<FDelegateBindingDeclaration>& OutDelegateBindings,
		TArray<FInterfaceFunctionDeclaration>& OutInterfaceBindings,
		TOptional<FFinareClassBindingDeclaration>& OutClassBinding,
		FString& OutError)
	{
		OutClassBinding.Reset();
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(DeclarationJson);
		if (!FJsonSerializer::Deserialize(
			Reader, Root, FJsonSerializer::EFlags::StoreNumbersAsStrings) || !Root.IsValid())
		{
			OutError = FString::Printf(
				TEXT("Script Class declaration JSON is invalid: %s"),
				*Reader->GetErrorMessage());
			return false;
		}

		FString ParsedSchema;
		const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
		if (!Root->TryGetStringField(TEXT("schemaVersion"), ParsedSchema) ||
			(!ParsedSchema.Equals(LegacySchemaVersion, ESearchCase::CaseSensitive) &&
				!ParsedSchema.Equals(OverrideSchemaVersion, ESearchCase::CaseSensitive) &&
				!ParsedSchema.Equals(ClassBindingSchemaVersion, ESearchCase::CaseSensitive)) ||
			!Root->TryGetArrayField(TEXT("assets"), Assets) || Assets == nullptr ||
			Assets->IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Script Class declaration requires schema '%s', '%s', or '%s' and a non-empty assets array."),
				LegacySchemaVersion,
				OverrideSchemaVersion,
				ClassBindingSchemaVersion);
			return false;
		}

		if (!ValidateFinareClassBindingsJson(*Assets, ParsedSchema, OutError))
		{
			return false;
		}

		if (ParsedSchema.Equals(LegacySchemaVersion, ESearchCase::CaseSensitive))
		{
			for (const TSharedPtr<FJsonValue>& AssetValue : *Assets)
			{
				const TSharedPtr<FJsonObject> Asset = AssetValue.IsValid()
					                                      ? AssetValue->AsObject()
					                                      : nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
				if (!Asset.IsValid() ||
					!Asset->TryGetArrayField(TEXT("functions"), Functions) ||
					Functions == nullptr)
				{
					continue;
				}
				for (const TSharedPtr<FJsonValue>& FunctionValue : *Functions)
				{
					const TSharedPtr<FJsonObject> Function = FunctionValue.IsValid()
						                                         ? FunctionValue->AsObject()
						                                         : nullptr;
					const TSharedPtr<FJsonObject>* BlueprintEvent = nullptr;
					const TSharedPtr<FJsonObject>* Override = nullptr;
					if (Function.IsValid() &&
						Function->TryGetObjectField(TEXT("blueprintEvent"), BlueprintEvent) &&
						BlueprintEvent != nullptr && BlueprintEvent->IsValid() &&
						(*BlueprintEvent)->TryGetObjectField(TEXT("override"), Override) &&
						Override != nullptr && Override->IsValid())
					{
						OutError = FString::Printf(
							TEXT(
								"Script Class declaration schema '%s' cannot contain Blueprint override metadata; use '%s'."),
							LegacySchemaVersion,
							OverrideSchemaVersion);
						return false;
					}
				}
			}
		}

		FString RequestedAssetPath = ScriptAsset.DeclarationAssetPath;
		RequestedAssetPath.TrimStartAndEndInline();
		TSharedPtr<FJsonObject> SelectedAsset;
		FString SelectedAssetPath;
		for (const TSharedPtr<FJsonValue>& AssetValue : *Assets)
		{
			const TSharedPtr<FJsonObject> Candidate = AssetValue.IsValid()
				                                          ? AssetValue->AsObject()
				                                          : nullptr;
			FString CandidatePath;
			if (!Candidate.IsValid() ||
				!Candidate->TryGetStringField(TEXT("assetPath"), CandidatePath))
			{
				OutError = TEXT("Script Class declaration contains an asset without assetPath.");
				return false;
			}
			if ((RequestedAssetPath.IsEmpty() && Assets->Num() == 1) ||
				CandidatePath == RequestedAssetPath)
			{
				SelectedAsset = Candidate;
				SelectedAssetPath = CandidatePath;
				break;
			}
		}
		if (!SelectedAsset.IsValid())
		{
			OutError = FString::Printf(
				TEXT("Script Class declaration does not contain assetPath '%s'."),
				*RequestedAssetPath);
			return false;
		}

		FString AssetIdText;
		FString QualifiedName;
		FGuid AssetId;
		if (!ReadRequiredString(SelectedAsset, TEXT("id"), AssetIdText, OutError) ||
			!ParseSemanticId(AssetIdText, AssetId) ||
			!ReadRequiredString(SelectedAsset, TEXT("qualifiedName"), QualifiedName, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Script Class declaration has an invalid class identity.");
			}
			return false;
		}
		if (!ScriptAsset.ValidateDeclarationIdentity(AssetId, QualifiedName, OutError))
		{
			return false;
		}
		TOptional<FFinareClassBindingDeclaration> ClassBinding;
		if (!FFinareClassBindingDeclaration::ReadJson(
			SelectedAsset, ClassBinding, OutError))
		{
			return false;
		}
		// The existing generated owner must remain valid before a prospective
		// parent is considered.  BaseClassPath is deliberately validated in the
		// parent-change plan below; validating it against the old owner here
		// would reject the very reparent operation this materializer owns.
		TOptional<FFinareClassBindingDeclaration> ExistingOwnerBinding = ClassBinding;
		if (ExistingOwnerBinding.IsSet())
		{
			ExistingOwnerBinding->BaseClassPath.Reset();
		}
		if (!ScriptAsset.ValidateDeclarationClassBinding(ExistingOwnerBinding, OutError))
		{
			return false;
		}
		OutClassBinding = MoveTemp(ClassBinding);

		const TArray<TSharedPtr<FJsonValue>>* States = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
		if (!SelectedAsset->TryGetArrayField(TEXT("states"), States) || States == nullptr ||
			!SelectedAsset->TryGetArrayField(TEXT("functions"), Functions) || Functions == nullptr)
		{
			OutError = TEXT("Script Class declaration requires states and functions arrays.");
			return false;
		}
		if (ScriptAsset.ScriptClassKind == EFinareClassKind::BlueprintFunctionLibrary &&
			!States->IsEmpty())
		{
			OutError = TEXT("BlueprintFunctionLibrary Script Classes cannot declare instance state.");
			return false;
		}

		FInstancedPropertyBag CollectionDefaults;
		bool bCollectionDefaultsMaterialized = false;

		TMap<FGuid, FName> InterfaceFunctionNames;
		if (!ParseGameplayBindings(
			ScriptAsset.ScriptClassKind,
			*Functions,
			OutInputBindings,
			OutDelegateBindings,
			OutInterfaceBindings,
			InterfaceFunctionNames,
			OutError))
		{
			return false;
		}

		const bool bGameplayLifecycle =
			ScriptAsset.ScriptClassKind == EFinareClassKind::Actor ||
			ScriptAsset.ScriptClassKind == EFinareClassKind::ActorComponent;
		TSet<FGuid> SeenIds;
		TSet<FName> SeenNames;
		OutStates.Reset();
		OutStates.Reserve(States->Num());
		for (const TSharedPtr<FJsonValue>& StateValue : *States)
		{
			const TSharedPtr<FJsonObject> State = StateValue.IsValid()
				                                      ? StateValue->AsObject()
				                                      : nullptr;
			FString SemanticId;
			FString Name;
			FString TypeKind;
			FString MetadataName;
			if (!ReadRequiredString(State, TEXT("id"), SemanticId, OutError) ||
				!ReadRequiredString(State, TEXT("name"), Name, OutError) ||
				!ReadRequiredString(State, TEXT("typeKind"), TypeKind, OutError) ||
				!ReadRequiredString(State, TEXT("typeMetadataName"), MetadataName, OutError))
			{
				return false;
			}

			FStateDeclaration Declaration;
			Declaration.SemanticId = SemanticId;
			Declaration.Name = FName(*Name);
			Declaration.TypeMetadataName = MetadataName;
			FFunctionValueTypeDeclaration StateUnrealType;
			if (!ParseSemanticId(SemanticId, Declaration.Id) ||
				Declaration.Name.IsNone() || SeenIds.Contains(Declaration.Id) ||
				SeenNames.Contains(Declaration.Name))
			{
				OutError = FString::Printf(
					TEXT("Script Class declaration has duplicate or invalid state '%s' (%s)."),
					*Name,
					*SemanticId);
				return false;
			}
			if (!ParseFunctionValueType(
				State,
				TEXT("unrealType"),
				StateUnrealType,
				OutError))
			{
				OutError = FString::Printf(
					TEXT(
						"State '%s' uses unsupported Blueprint state type '%s' (%s). Reviewed types are bool, byte, int, long, float, double, string, FName, FText, UObject/UClass handles, and FVector."),
					*Name,
					*TypeKind,
					*MetadataName);
				return false;
			}
			bool bHasStateValue = false;
			const bool bResolvedStateType =
			(StateUnrealType.Kind == EFunctionValueTypeKind::Array ||
				StateUnrealType.Kind == EFunctionValueTypeKind::Set ||
				StateUnrealType.Kind == EFunctionValueTypeKind::Map)
				? ResolveFunctionPinType(
					MetadataName,
					StateUnrealType,
					false,
					Declaration.PinType,
					bHasStateValue) && bHasStateValue
				: ResolvePinType(
					TypeKind,
					MetadataName,
					Declaration.PinType,
					&StateUnrealType);
			if (!bResolvedStateType)
			{
				OutError = FString::Printf(
					TEXT(
						"State '%s' uses unsupported Blueprint state type '%s' (%s). Reviewed types are bool, byte, int, long, float, double, string, FName, FText, UObject/UClass handles, and flat collections."),
					*Name,
					*TypeKind,
					*MetadataName);
				return false;
			}
			const bool bCollectionState =
				StateUnrealType.Kind == EFunctionValueTypeKind::Array ||
				StateUnrealType.Kind == EFunctionValueTypeKind::Set ||
				StateUnrealType.Kind == EFunctionValueTypeKind::Map;
			if (bCollectionState)
			{
				if (!bCollectionDefaultsMaterialized)
				{
					FString CollectionAssetPath;
					if (!FFinareDeclarationMaterializer::MaterializeJson(
						DeclarationJson,
						SelectedAssetPath,
						FInstancedPropertyBag(),
						CollectionDefaults,
						CollectionAssetPath,
						OutError))
					{
						return false;
					}
					bCollectionDefaultsMaterialized = true;
				}
				const FPropertyBagPropertyDesc* CollectionDesc =
					CollectionDefaults.FindPropertyDescByID(Declaration.Id);
				if (CollectionDesc == nullptr)
				{
					OutError = FString::Printf(
						TEXT("State '%s' collection default did not materialize."), *Name);
					return false;
				}
				const TValueOrError<FString, EPropertyBagResult> Serialized =
					CollectionDefaults.GetValueSerializedString(CollectionDesc->Name);
				if (!Serialized.IsValid())
				{
					OutError = FString::Printf(
						TEXT("State '%s' collection default could not be exported."), *Name);
					return false;
				}
				Declaration.DefaultValue = Serialized.GetValue();
			}
			else if (!ReadCanonicalDefault(
				Name,
				TypeKind,
				MetadataName,
				&StateUnrealType,
				State->TryGetField(TEXT("defaultValue")),
				Declaration.DefaultValue,
				OutError))
			{
				return false;
			}

			const TSharedPtr<FJsonObject>* Exposure = nullptr;
			bool bInstanceEditable = false;
			bool bSaveGame = false;
			bool bReplicated = false;
			if (!State->TryGetObjectField(TEXT("exposure"), Exposure) || Exposure == nullptr ||
				!(*Exposure)->TryGetBoolField(TEXT("instanceEditable"), bInstanceEditable) ||
				!(*Exposure)->TryGetBoolField(TEXT("saveGame"), bSaveGame) ||
				!(*Exposure)->TryGetBoolField(TEXT("replicated"), bReplicated))
			{
				OutError = FString::Printf(
					TEXT("State '%s' requires complete exposure metadata."),
					*Name);
				return false;
			}
			const TSharedPtr<FJsonValue> CategoryValue = (*Exposure)->TryGetField(TEXT("category"));
			if (CategoryValue.IsValid() && !CategoryValue->IsNull())
			{
				if (CategoryValue->Type != EJson::String)
				{
					OutError = FString::Printf(TEXT("State '%s' category must be a string or null."), *Name);
					return false;
				}
				Declaration.Category = CategoryValue->AsString();
				Declaration.Category.TrimStartAndEndInline();
				if (Declaration.Category.IsEmpty())
				{
					OutError = FString::Printf(TEXT("State '%s' category cannot be blank."), *Name);
					return false;
				}
			}
			if (Declaration.Category.IsEmpty())
			{
				Declaration.Category = DefaultCategory;
			}

			Declaration.PropertyFlags = CPF_Edit | CPF_BlueprintVisible | CPF_DisableEditOnInstance;
			if (bInstanceEditable)
			{
				Declaration.PropertyFlags &= ~static_cast<uint64>(CPF_DisableEditOnInstance);
			}
			if (bSaveGame)
			{
				Declaration.PropertyFlags |= CPF_SaveGame;
			}
			if (bReplicated)
			{
				Declaration.PropertyFlags |= CPF_Net;
			}
			FString Condition = TEXT("none");
			if ((*Exposure)->HasField(TEXT("replicationCondition")) &&
				!(*Exposure)->TryGetStringField(TEXT("replicationCondition"), Condition))
			{
				OutError = TEXT("State replicationCondition must be a named condition.");
				return false;
			}
			if (Condition == TEXT("none"))
			{
				Declaration.ReplicationCondition = COND_None;
			}
			else if (Condition == TEXT("initialOnly"))
			{
				Declaration.ReplicationCondition = COND_InitialOnly;
			}
			else if (Condition == TEXT("ownerOnly"))
			{
				Declaration.ReplicationCondition = COND_OwnerOnly;
			}
			else if (Condition == TEXT("skipOwner"))
			{
				Declaration.ReplicationCondition = COND_SkipOwner;
			}
			else if (Condition == TEXT("initialOrOwner"))
			{
				Declaration.ReplicationCondition = COND_InitialOrOwner;
			}
			else
			{
				OutError = TEXT("Unsupported state replication condition.");
				return false;
			}
			if ((!bReplicated && Declaration.ReplicationCondition != COND_None) || (bReplicated && !bGameplayLifecycle))
			{
				OutError = TEXT(
					"Replicated state requires an Actor/ActorComponent; conditions require replicated state.");
				return false;
			}

			SeenIds.Add(Declaration.Id);
			SeenNames.Add(Declaration.Name);
			OutStates.Add(MoveTemp(Declaration));
		}

		OutLifecycleHooks.Reset();
		const TArray<TSharedPtr<FJsonValue>>* LifecycleHooks = nullptr;
		if (SelectedAsset->HasField(TEXT("lifecycleHooks")) &&
			(!SelectedAsset->TryGetArrayField(TEXT("lifecycleHooks"), LifecycleHooks) ||
				LifecycleHooks == nullptr))
		{
			OutError = TEXT("Script Class lifecycleHooks must be an array.");
			return false;
		}
		if (LifecycleHooks != nullptr && !LifecycleHooks->IsEmpty() && !bGameplayLifecycle)
		{
			OutError = TEXT("Only Actor and ActorComponent Script Classes can declare gameplay lifecycle hooks.");
			return false;
		}
		TSet<FGuid> SeenLifecycleIds;
		TSet<EFinareManagedLifecycleHookKind> SeenLifecycleKinds;
		if (LifecycleHooks != nullptr)
		{
			OutLifecycleHooks.Reserve(LifecycleHooks->Num());
			for (const TSharedPtr<FJsonValue>& HookValue : *LifecycleHooks)
			{
				const TSharedPtr<FJsonObject> Hook = HookValue.IsValid()
					                                     ? HookValue->AsObject()
					                                     : nullptr;
				FString SemanticId;
				FString Kind;
				FString ManagedName;
				if (!ReadRequiredString(Hook, TEXT("id"), SemanticId, OutError) ||
					!ReadRequiredString(Hook, TEXT("kind"), Kind, OutError) ||
					!ReadRequiredString(Hook, TEXT("managedName"), ManagedName, OutError))
				{
					return false;
				}

				FLifecycleDeclaration Declaration;
				FString ExpectedName;
				if (Kind == TEXT("beginPlay"))
				{
					Declaration.Kind = EFinareManagedLifecycleHookKind::BeginPlay;
					ExpectedName = TEXT("OnBeginPlay");
				}
				else if (Kind == TEXT("tick"))
				{
					Declaration.Kind = EFinareManagedLifecycleHookKind::Tick;
					ExpectedName = TEXT("OnTick");
				}
				else if (Kind == TEXT("endPlay"))
				{
					Declaration.Kind = EFinareManagedLifecycleHookKind::EndPlay;
					ExpectedName = TEXT("OnEndPlay");
				}
				else
				{
					OutError = FString::Printf(
						TEXT("Lifecycle hook '%s' has an unsupported kind '%s'."),
						*ManagedName,
						*Kind);
					return false;
				}
				Declaration.ManagedName = FName(*ManagedName);
				if (!ParseSemanticId(SemanticId, Declaration.Id) ||
					Declaration.ManagedName.IsNone() || ManagedName != ExpectedName ||
					SeenLifecycleIds.Contains(Declaration.Id) ||
					SeenLifecycleKinds.Contains(Declaration.Kind))
				{
					OutError = FString::Printf(
						TEXT("Lifecycle hook '%s' has an invalid, duplicate, or mismatched stable identity."),
						*ManagedName);
					return false;
				}
				SeenLifecycleIds.Add(Declaration.Id);
				SeenLifecycleKinds.Add(Declaration.Kind);
				OutLifecycleHooks.Add(MoveTemp(Declaration));
			}
		}

		OutFunctions.Reset();
		const bool bStaticLibrary =
			ScriptAsset.ScriptClassKind == EFinareClassKind::BlueprintFunctionLibrary;
		if (ScriptAsset.ScriptClassKind != EFinareClassKind::Actor &&
			ScriptAsset.ScriptClassKind != EFinareClassKind::ActorComponent &&
			ScriptAsset.ScriptClassKind != EFinareClassKind::Object &&
			!bStaticLibrary)
		{
			return true;
		}

		TSet<FGuid> SeenFunctionIds;
		TSet<FName> SeenFunctionNames;
		TSet<FName> SeenInternalFunctionNames;
		OutFunctions.Reserve(Functions->Num());
		for (const TSharedPtr<FJsonValue>& FunctionValue : *Functions)
		{
			const TSharedPtr<FJsonObject> Function = FunctionValue.IsValid()
				                                         ? FunctionValue->AsObject()
				                                         : nullptr;
			FString SemanticId;
			FString Name;
			FString ReturnType;
			bool bIsStatic = false;
			bool bIsPublic = false;
			bool bIsEvent = false;
			const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
			if (!ReadRequiredString(Function, TEXT("id"), SemanticId, OutError) ||
				!ReadRequiredString(Function, TEXT("name"), Name, OutError) ||
				!ReadRequiredString(
					Function,
					TEXT("returnTypeMetadataName"),
					ReturnType,
					OutError) ||
				!Function->TryGetBoolField(TEXT("isStatic"), bIsStatic) ||
				!Function->TryGetBoolField(TEXT("isPublic"), bIsPublic) ||
				!Function->TryGetBoolField(TEXT("isEvent"), bIsEvent) ||
				!Function->TryGetArrayField(TEXT("parameters"), Parameters) ||
				Parameters == nullptr)
			{
				if (OutError.IsEmpty())
				{
					OutError = FString::Printf(
						TEXT(
							"Function '%s' requires isStatic, isPublic, isEvent, and parameters. Rebuild its Declaration IR with the current SDK."),
						*Name);
				}
				return false;
			}
			if (!bIsPublic || bIsEvent)
			{
				const TSharedPtr<FJsonObject>* InvalidBlueprintEvent = nullptr;
				const TSharedPtr<FJsonObject>* InvalidOverride = nullptr;
				if (Function.IsValid() &&
					Function->TryGetObjectField(TEXT("blueprintEvent"), InvalidBlueprintEvent) &&
					InvalidBlueprintEvent != nullptr && InvalidBlueprintEvent->IsValid() &&
					(*InvalidBlueprintEvent)->TryGetObjectField(TEXT("override"), InvalidOverride) &&
					InvalidOverride != nullptr && InvalidOverride->IsValid())
				{
					OutError = FString::Printf(
						TEXT(
							"Blueprint override '%s' must be a public instance method and cannot be an event declaration."),
						*Name);
					return false;
				}
				continue;
			}

			const TSharedPtr<FJsonObject>* BlueprintEvent = nullptr;
			const TSharedPtr<FJsonObject>* BlueprintOverride = nullptr;
			FString BlueprintOverrideDeclaringTypePath;
			FString BlueprintOverrideFunctionNameText;
			FName BlueprintOverrideFunctionName;
			bool bBlueprintOverride = false;
			if (Function->HasField(TEXT("blueprintEvent")))
			{
				FString SuperMode;
				if (!Function->TryGetObjectField(TEXT("blueprintEvent"), BlueprintEvent) ||
					BlueprintEvent == nullptr || !BlueprintEvent->IsValid() ||
					!ReadRequiredString(*BlueprintEvent, TEXT("superMode"), SuperMode, OutError) ||
					SuperMode != TEXT("explicit"))
				{
					OutError = FString::Printf(
						TEXT("Blueprint event '%s' requires superMode 'explicit'."),
						*Name);
					return false;
				}
				if (!bGameplayLifecycle || bIsStatic)
				{
					OutError = FString::Printf(
						TEXT("Blueprint event '%s' must be an Actor or ActorComponent instance method."),
						*Name);
					return false;
				}
				if ((*BlueprintEvent)->HasField(TEXT("override")))
				{
					if ((!ParsedSchema.Equals(OverrideSchemaVersion, ESearchCase::CaseSensitive) &&
							!ParsedSchema.Equals(ClassBindingSchemaVersion, ESearchCase::CaseSensitive)) ||
						!(*BlueprintEvent)->TryGetObjectField(
							TEXT("override"),
							BlueprintOverride) ||
						BlueprintOverride == nullptr ||
						!BlueprintOverride->IsValid() ||
						!ReadRequiredString(
							*BlueprintOverride,
							TEXT("declaringTypePath"),
							BlueprintOverrideDeclaringTypePath,
							OutError))
					{
						OutError = FString::Printf(
							TEXT(
								"Blueprint override '%s' requires schema '%s' or '%s' and declaringTypePath/functionName metadata."),
							*Name,
							OverrideSchemaVersion,
							ClassBindingSchemaVersion);
						return false;
					}
					if (!ReadRequiredString(
						*BlueprintOverride,
						TEXT("functionName"),
						BlueprintOverrideFunctionNameText,
						OutError))
					{
						return false;
					}
					BlueprintOverrideFunctionName = FName(*BlueprintOverrideFunctionNameText);
					if (BlueprintOverrideFunctionName.IsNone())
					{
						OutError = FString::Printf(
							TEXT("Blueprint override '%s' has an invalid functionName."),
							*Name);
						return false;
					}
					bBlueprintOverride = true;
				}
			}
			if (bIsStatic != bStaticLibrary)
			{
				OutError = bStaticLibrary
					           ? FString::Printf(
						           TEXT(
							           "Function '%s' is not static. BlueprintFunctionLibrary Script Classes own only static managed methods."),
						           *Name)
					           : FString::Printf(
						           TEXT(
							           "Function '%s' is static. Actor and ActorComponent Script Classes expose instance managed methods; create a BlueprintFunctionLibrary Script Class for static calls."),
						           *Name);
				return false;
			}
			if (Parameters->Num() > 4)
			{
				OutError = FString::Printf(
					TEXT("Function '%s' has %d parameters; the fixed managed function ABI v1 supports at most four."),
					*Name,
					Parameters->Num());
				return false;
			}

			FFunctionDeclaration Declaration;
			Declaration.SemanticId = SemanticId;
			Declaration.ManagedName = FName(*Name);
			Declaration.ManagedNameText = Name;
			Declaration.ReturnTypeMetadataName = ReturnType;
			Declaration.bIsStatic = bIsStatic;
			Declaration.bBlueprintEvent = BlueprintEvent != nullptr;
			Declaration.bBlueprintOverride = bBlueprintOverride;
			Declaration.BlueprintOverrideDeclaringTypePath =
				BlueprintOverrideDeclaringTypePath;
			Declaration.BlueprintOverrideFunctionNameText =
				BlueprintOverrideFunctionNameText;
			Declaration.BlueprintOverrideFunctionName =
				BlueprintOverrideFunctionName;
			if (Function->HasField(TEXT("rpc")))
			{
				const TSharedPtr<FJsonObject>* Rpc = nullptr;
				FString Target;
				if (!Function->TryGetObjectField(TEXT("rpc"), Rpc) || Rpc == nullptr || !Rpc->IsValid() ||
					!(*Rpc)->TryGetStringField(TEXT("target"), Target) || !(*Rpc)->TryGetBoolField(
						TEXT("reliable"), Declaration.bReliable))
				{
					OutError = TEXT("RPC requires a target and explicit reliability.");
					return false;
				}
				if (Target == TEXT("server"))
				{
					Declaration.RpcTarget = EFinareRpcTarget::Server;
				}
				else if (Target == TEXT("client"))
				{
					Declaration.RpcTarget = EFinareRpcTarget::Client;
				}
				else if (Target == TEXT("multicast"))
				{
					Declaration.RpcTarget = EFinareRpcTarget::Multicast;
				}
				else
				{
					OutError = TEXT("Unsupported RPC target.");
					return false;
				}
			}
			if (Function->HasField(TEXT("repNotifyProperty")))
			{
				FString Property;
				if (!Function->TryGetStringField(TEXT("repNotifyProperty"), Property) || Property.IsEmpty())
				{
					OutError = TEXT("RepNotify requires an exact property name.");
					return false;
				}
				Declaration.RepNotifyProperty = FName(*Property);
			}
			if (!ParseSemanticId(SemanticId, Declaration.Id) ||
				Declaration.ManagedName.IsNone() ||
				SeenFunctionIds.Contains(Declaration.Id) ||
				SeenFunctionNames.Contains(Declaration.ManagedName))
			{
				OutError = FString::Printf(
					TEXT(
						"Script Class declaration has duplicate, overloaded, or invalid callable function '%s' (%s). Blueprint-callable managed overloads require distinct names."),
					*Name,
					*SemanticId);
				return false;
			}
			if (const FName* InterfaceFunctionName =
				InterfaceFunctionNames.Find(Declaration.Id))
			{
				Declaration.bInterfaceFunction = true;
				Declaration.InternalName = *InterfaceFunctionName;
				for (const FInterfaceFunctionDeclaration& Interface : OutInterfaceBindings)
				{
					if (Interface.FunctionId == Declaration.Id)
					{
						Declaration.InterfacePaths.AddUnique(Interface.InterfacePath);
					}
				}
			}
			else if (Declaration.bBlueprintOverride)
			{
				Declaration.InternalName = Declaration.BlueprintOverrideFunctionName;
			}
			else
			{
				Declaration.InternalName = MakeManagedFunctionInternalName(Declaration.Id);
			}
			if (SeenInternalFunctionNames.Contains(Declaration.InternalName))
			{
				OutError = FString::Printf(
					TEXT("Script Class declaration maps multiple managed methods to inherited Blueprint event '%s'."),
					*Declaration.InternalName.ToString());
				return false;
			}
			if (Declaration.bBlueprintOverride)
			{
				UFunction* NativeOverrideFunction = nullptr;
				if (!ResolveBlueprintOverrideFunction(
						Blueprint,
						Declaration,
						NativeOverrideFunction,
						OutError,
						ProspectiveParentClass) ||
					NativeOverrideFunction == nullptr)
				{
					return false;
				}
			}
			if (!ParseFunctionValueType(
					Function,
					TEXT("returnUnrealType"),
					Declaration.ReturnValueType,
					OutError) ||
				!ResolveFunctionPinType(
					ReturnType,
					Declaration.ReturnValueType,
					true,
					Declaration.ReturnPinType,
					Declaration.bHasReturnValue))
			{
				OutError = FString::Printf(
					TEXT(
						"Function '%s' has unsupported return type '%s'. %s Use reviewed values, array/set/map, or Soft References; K2 forbids direct nested containers and requires hashable set elements/map keys."),
					*Name,
					*ReturnType,
					*OutError);
				return false;
			}

			TSet<FGuid> SeenParameterIds;
			TSet<FName> SeenParameterNames;
			Declaration.Parameters.Reserve(Parameters->Num());
			for (const TSharedPtr<FJsonValue>& ParameterValue : *Parameters)
			{
				const TSharedPtr<FJsonObject> Parameter = ParameterValue.IsValid()
					                                          ? ParameterValue->AsObject()
					                                          : nullptr;
				FString ParameterId;
				FString ParameterName;
				FString ParameterType;
				if (!ReadRequiredString(Parameter, TEXT("id"), ParameterId, OutError) ||
					!ReadRequiredString(Parameter, TEXT("name"), ParameterName, OutError) ||
					!ReadRequiredString(
						Parameter,
						TEXT("typeMetadataName"),
						ParameterType,
						OutError))
				{
					return false;
				}
				FFunctionParameterDeclaration ParameterDeclaration;
				ParameterDeclaration.Name = FName(*ParameterName);
				ParameterDeclaration.TypeMetadataName = ParameterType;
				FString ParameterDirection = TEXT("input");
				if (Parameter->HasField(TEXT("direction")) &&
					!Parameter->TryGetStringField(
						TEXT("direction"),
						ParameterDirection))
				{
					OutError = FString::Printf(
						TEXT("Function '%s' parameter '%s' has an invalid direction."),
						*Name,
						*ParameterName);
					return false;
				}
				if (ParameterDirection == TEXT("output"))
				{
					ParameterDeclaration.Direction =
						EFinareManagedParameterDirection::Output;
				}
				else if (ParameterDirection == TEXT("inputOutput"))
				{
					ParameterDeclaration.Direction =
						EFinareManagedParameterDirection::InputOutput;
				}
				else if (ParameterDirection != TEXT("input"))
				{
					OutError = FString::Printf(
						TEXT("Function '%s' parameter '%s' uses unsupported direction '%s'."),
						*Name,
						*ParameterName,
						*ParameterDirection);
					return false;
				}
				bool bHasParameterValue = false;
				if (!ParseSemanticId(ParameterId, ParameterDeclaration.Id) ||
					ParameterDeclaration.Name.IsNone() ||
					SeenParameterIds.Contains(ParameterDeclaration.Id) ||
					SeenParameterNames.Contains(ParameterDeclaration.Name) ||
					!ParseFunctionValueType(
						Parameter,
						TEXT("unrealType"),
						ParameterDeclaration.ValueType,
						OutError) ||
					!ResolveFunctionPinType(
						ParameterType,
						ParameterDeclaration.ValueType,
						false,
						ParameterDeclaration.PinType,
						bHasParameterValue) ||
					!bHasParameterValue)
				{
					OutError = FString::Printf(
						TEXT(
							"Function '%s' has duplicate, invalid, or unsupported parameter '%s' of type '%s'. %s Use reviewed values, array/set/map, or Soft References; K2 forbids direct nested containers and requires hashable set elements/map keys."),
						*Name,
						*ParameterName,
						*ParameterType,
						*OutError);
					return false;
				}
				ParameterDeclaration.PinType.bIsReference =
					ParameterDeclaration.Direction ==
					EFinareManagedParameterDirection::InputOutput;
				SeenParameterIds.Add(ParameterDeclaration.Id);
				SeenParameterNames.Add(ParameterDeclaration.Name);
				Declaration.Parameters.Add(MoveTemp(ParameterDeclaration));
			}

			if (Declaration.bBlueprintOverride)
			{
				const bool bHasConflictingBinding =
					Declaration.RpcTarget != EFinareRpcTarget::None ||
					!Declaration.RepNotifyProperty.IsNone() ||
					InterfaceFunctionNames.Contains(Declaration.Id) ||
					OutInputBindings.ContainsByPredicate(
						[&Declaration](const FInputActionDeclaration& Binding)
						{
							return Binding.ManagedName == Declaration.ManagedName;
						}) ||
					OutDelegateBindings.ContainsByPredicate(
						[&Declaration](const FDelegateBindingDeclaration& Binding)
						{
							return Binding.ManagedName == Declaration.ManagedName;
						});
				if (bHasConflictingBinding)
				{
					OutError = FString::Printf(
						TEXT(
							"Blueprint override '%s' cannot own Input, Delegate, Interface, RPC, or RepNotify bindings."),
						*Declaration.ManagedName.ToString());
					return false;
				}

				UFunction* NativeOverrideFunction = nullptr;
				if (!ResolveBlueprintOverrideFunction(
						Blueprint,
						Declaration,
						NativeOverrideFunction,
						OutError,
						ProspectiveParentClass) ||
					NativeOverrideFunction == nullptr ||
					!ValidateBlueprintOverrideSignature(
						*NativeOverrideFunction,
						Declaration,
						OutError))
				{
					return false;
				}
			}

			if (Declaration.RpcTarget != EFinareRpcTarget::None || !Declaration.RepNotifyProperty.IsNone())
			{
				if (!bGameplayLifecycle || Declaration.bIsStatic || Declaration.bHasReturnValue ||
					Declaration.bBlueprintEvent || Declaration.bInterfaceFunction ||
					(Declaration.RpcTarget != EFinareRpcTarget::None && !Declaration.RepNotifyProperty.IsNone()) ||
					Declaration.Parameters.ContainsByPredicate([](const FFunctionParameterDeclaration& P)
					{
						return P.Direction != EFinareManagedParameterDirection::Input;
					}) ||
					OutInputBindings.ContainsByPredicate([&](const FInputActionDeclaration& B)
					{
						return B.ManagedName == Declaration.ManagedName;
					}) ||
					OutDelegateBindings.ContainsByPredicate([&](const FDelegateBindingDeclaration& B)
					{
						return B.ManagedName == Declaration.ManagedName;
					}))
				{
					OutError = TEXT(
						"RPC/RepNotify must be instance void input-only gameplay methods without other bindings.");
					return false;
				}
			}
			if (Declaration.RpcTarget != EFinareRpcTarget::None &&
				(Declaration.Parameters.Num() > 4 || Declaration.Parameters.ContainsByPredicate(
					[](const FFunctionParameterDeclaration& P)
					{
						const FEdGraphPinType& Pin = P.PinType;
						if (Pin.IsContainer() || Pin.PinCategory == UEdGraphSchema_K2::PC_SoftObject || Pin.PinCategory
							== UEdGraphSchema_K2::PC_SoftClass)
						{
							return true;
						}
						const UObject* Type = Pin.PinSubCategoryObject.Get();
						return Pin.PinCategory == UEdGraphSchema_K2::PC_Struct &&
							Type != TBaseStructure<FVector>::Get() && Type != TBaseStructure<FRotator>::Get() && Type !=
							TBaseStructure<FTransform>::Get();
					})))
			{
				OutError = TEXT(
					"RPC supports 0-4 scalar/common-value inputs; collections, Soft References and complex structures are not supported RPC payloads yet.");
				return false;
			}
			SeenFunctionIds.Add(Declaration.Id);
			SeenFunctionNames.Add(Declaration.ManagedName);
			SeenInternalFunctionNames.Add(Declaration.InternalName);
			OutFunctions.Add(MoveTemp(Declaration));
		}
		for (const FFunctionDeclaration& Function : OutFunctions)
		{
			if (Function.RepNotifyProperty.IsNone())
			{
				continue;
			}
			FStateDeclaration* State = OutStates.FindByPredicate([&](const FStateDeclaration& S)
			{
				return S.Name == Function.RepNotifyProperty;
			});
			if (State == nullptr || !(State->PropertyFlags & CPF_Net) || !State->RepNotifyFunc.IsNone() ||
				Function.Parameters.Num() > 1 || (Function.Parameters.Num() == 1 &&
					(Function.Parameters[0].TypeMetadataName != State->TypeMetadataName || Function.Parameters[0].
						PinType != State->PinType)))
			{
				OutError = TEXT(
					"RepNotify needs one replicated property and zero parameters or its exact previous-value type.");
				return false;
			}
			State->RepNotifyFunc = Function.InternalName;
			State->PropertyFlags |= CPF_RepNotify;
		}
		return true;
	}

	bool ReadSelectedClassBinding(
		UFinareAsset& ScriptAsset,
		const FString& DeclarationJson,
		TOptional<FFinareClassBindingDeclaration>& OutBinding,
		FString& OutError)
	{
		OutBinding.Reset();
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(DeclarationJson);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			OutError = FString::Printf(
				TEXT("Script Class declaration JSON is invalid: %s"),
				*Reader->GetErrorMessage());
			return false;
		}
		FString Schema;
		const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
		if (!Root->TryGetStringField(TEXT("schemaVersion"), Schema) ||
			!Root->TryGetArrayField(TEXT("assets"), Assets) || Assets == nullptr || Assets->IsEmpty() ||
			!ValidateFinareClassBindingsJson(*Assets, Schema, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Script Class declaration has no valid assets array for parent planning.");
			}
			return false;
		}
		FString RequestedAssetPath = ScriptAsset.DeclarationAssetPath;
		RequestedAssetPath.TrimStartAndEndInline();
		TSharedPtr<FJsonObject> Selected;
		for (const TSharedPtr<FJsonValue>& AssetValue : *Assets)
		{
			const TSharedPtr<FJsonObject> Candidate = AssetValue.IsValid()
				                                          ? AssetValue->AsObject()
				                                          : nullptr;
			FString CandidatePath;
			if (Candidate.IsValid() && Candidate->TryGetStringField(TEXT("assetPath"), CandidatePath) &&
				((RequestedAssetPath.IsEmpty() && Assets->Num() == 1) || CandidatePath == RequestedAssetPath))
			{
				Selected = Candidate;
				break;
			}
		}
		if (!Selected.IsValid())
		{
			OutError = FString::Printf(
				TEXT("Script Class declaration does not contain assetPath '%s' for parent planning."),
				*RequestedAssetPath);
			return false;
		}
		return FFinareClassBindingDeclaration::ReadJson(Selected, OutBinding, OutError);
	}
}
