#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	FName MakeTemporaryName(const UBlueprint& Blueprint, const FGuid& Id)
	{
		FString Base = FString::Printf(
			TEXT("__Finare_%s"),
			*Id.ToString(EGuidFormats::Digits).Left(12));
		FName Candidate(*Base);
		int32 Suffix = 1;
		while (Blueprint.NewVariables.ContainsByPredicate(
				[&Candidate](const FBPVariableDescription& Variable)
				{
					return Variable.VarName == Candidate;
				}) ||
			FindFProperty<FProperty>(Blueprint.ParentClass, Candidate) != nullptr)
		{
			Candidate = FName(*FString::Printf(TEXT("%s_%d"), *Base, Suffix++));
		}
		return Candidate;
	}

	bool ConfigureFunctionGraph(
		UBlueprint& Blueprint,
		const FFunctionDeclaration& Declaration,
		UEdGraph*& InOutGraph,
		FString& OutError)
	{
		bool bCreated = InOutGraph == nullptr;
		UFunction* OverrideFunction = nullptr;
		if (Declaration.bBlueprintOverride &&
			(!ResolveBlueprintOverrideFunction(
					Blueprint,
					Declaration,
					OverrideFunction,
					OutError) ||
				OverrideFunction == nullptr))
		{
			return false;
		}
		if (Declaration.bBlueprintOverride && !bCreated &&
			(InOutGraph->GetFName() != Declaration.InternalName ||
				!OverrideFunctionGraphSignatureMatches(
					Blueprint,
					*InOutGraph,
					Declaration)))
		{
			// This graph is product-owned (BuildFunctionPlan rejected every
			// user-owned graph/event collision). Recreate it from the newly
			// resolved native signature so retargeting an override remains a
			// valid transactional source update.
			FBlueprintEditorUtils::RemoveGraph(
				&Blueprint,
				InOutGraph,
				EGraphRemoveFlags::MarkTransient);
			InOutGraph = nullptr;
			bCreated = true;
		}
		if (InOutGraph == nullptr)
		{
			InOutGraph = FBlueprintEditorUtils::CreateNewGraph(
				&Blueprint,
				Declaration.InternalName,
				UEdGraph::StaticClass(),
				UEdGraphSchema_K2::StaticClass());
			if (InOutGraph == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Unreal could not create generated Blueprint function '%s'."),
					*Declaration.ManagedName.ToString());
				return false;
			}
			if (Declaration.bBlueprintOverride)
			{
				FBlueprintEditorUtils::AddFunctionGraph<UClass>(
					&Blueprint,
					InOutGraph,
					false,
					OverrideFunction->GetOuterUClass());
			}
			else
			{
				FBlueprintEditorUtils::AddFunctionGraph<UFunction>(
					&Blueprint,
					InOutGraph,
					true,
					nullptr);
			}
		}
		if (Declaration.bBlueprintOverride)
		{
			InOutGraph->Modify();
			InOutGraph->GraphGuid = Declaration.Id;
			TArray<UK2Node_FunctionEntry*> EntryNodes;
			TArray<UK2Node_FunctionResult*> ResultNodes;
			InOutGraph->GetNodesOfClass(EntryNodes);
			InOutGraph->GetNodesOfClass(ResultNodes);
			if (EntryNodes.Num() != 1)
			{
				OutError = FString::Printf(
					TEXT("Inherited Blueprint event '%s' requires one function entry node."),
					*Declaration.InternalName.ToString());
				return false;
			}
			UK2Node_FunctionEntry* Entry = EntryNodes[0];
			Entry->Modify();
			TArray<UK2Node_CallParentFunction*> ParentCalls;
			InOutGraph->GetNodesOfClass(ParentCalls);
			for (UK2Node_CallParentFunction* ParentCall : ParentCalls)
			{
				if (ParentCall != nullptr)
				{
					ParentCall->BreakAllNodeLinks();
					InOutGraph->RemoveNode(ParentCall);
				}
			}
			for (UK2Node_FunctionResult* Result : ResultNodes)
			{
				if (Result != nullptr)
				{
					Result->Modify();
					Result->BreakAllNodeLinks();
				}
			}
			Entry->BreakAllNodeLinks();
			if (ResultNodes.Num() == 1)
			{
				UEdGraphPin* ThenPin = Entry->FindPin(
					UEdGraphSchema_K2::PN_Then,
					EGPD_Output);
				UEdGraphPin* ExecutePin = ResultNodes[0]->FindPin(
					UEdGraphSchema_K2::PN_Execute,
					EGPD_Input);
				if (ThenPin == nullptr || ExecutePin == nullptr ||
					!GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(
						ThenPin,
						ExecutePin))
				{
					OutError = FString::Printf(
						TEXT("Inherited Blueprint event '%s' could not create an empty managed body."),
						*Declaration.InternalName.ToString());
					return false;
				}
			}
			int32 ExtraFlags = FUNC_Public | FUNC_BlueprintCallable |
				FUNC_Event | FUNC_BlueprintEvent;
			if (OverrideFunction->HasAnyFunctionFlags(FUNC_Const))
			{
				ExtraFlags |= FUNC_Const;
			}
			Entry->CustomGeneratedFunctionName = Declaration.InternalName;
			Entry->SetExtraFlags(ExtraFlags);
			Entry->MetaData.Category = FText::FromString(DefaultCategory);
			Entry->MetaData.ToolTip = FText::FromString(FString::Printf(
				TEXT("Managed Blueprint override %s"),
				*Declaration.ManagedName.ToString()));
			Entry->MetaData.SetMetaData(ManagedFunctionKey, FString(TEXT("true")));
			Entry->MetaData.SetMetaData(FunctionIdKey, FString(Declaration.SemanticId));
			Entry->MetaData.SetMetaData(
				ManagedFunctionNameKey,
				FString(Declaration.ManagedNameText));
			Entry->MetaData.SetMetaData(
				TEXT("DisplayName"),
				FString(Declaration.ManagedNameText));
			Entry->MetaData.SetMetaData(BlueprintEventKey, FString(TEXT("true")));
			Entry->MetaData.SetMetaData(BlueprintEventSuperModeKey, FString(TEXT("explicit")));
			Entry->MetaData.SetMetaData(
				BlueprintOverrideDeclaringTypePathKey,
				Declaration.BlueprintOverrideDeclaringTypePath);
			Entry->MetaData.SetMetaData(
				BlueprintOverrideFunctionNameKey,
				Declaration.BlueprintOverrideFunctionNameText);
			return true;
		}

		InOutGraph->Modify();
		InOutGraph->GraphGuid = Declaration.Id;
		TArray<UK2Node_FunctionEntry*> EntryNodes;
		TArray<UK2Node_FunctionResult*> ResultNodes;
		InOutGraph->GetNodesOfClass(EntryNodes);
		InOutGraph->GetNodesOfClass(ResultNodes);
		if (EntryNodes.Num() == 1 && ResultNodes.IsEmpty())
		{
			if (UK2Node_FunctionResult* CreatedResult =
				FBlueprintEditorUtils::FindOrCreateFunctionResultNode(EntryNodes[0]))
			{
				ResultNodes.Add(CreatedResult);
			}
		}
		if (EntryNodes.Num() != 1 || ResultNodes.Num() != 1)
		{
			OutError = FString::Printf(
				TEXT("Generated Blueprint function '%s' requires one entry and one result node."),
				*Declaration.ManagedName.ToString());
			return false;
		}

		UK2Node_FunctionEntry* Entry = EntryNodes[0];
		UK2Node_FunctionResult* Result = ResultNodes[0];
		Entry->Modify();
		Result->Modify();
		Entry->CustomGeneratedFunctionName = Declaration.InternalName;
		Entry->SetExtraFlags(
			FUNC_Public | FUNC_BlueprintCallable | FinareRpcFlags(Declaration.RpcTarget, Declaration.bReliable) |
			(Declaration.bIsStatic ? FUNC_Static : FUNC_None) |
			(Declaration.bBlueprintEvent
				 ? static_cast<int32>(FUNC_Event | FUNC_BlueprintEvent)
				 : FUNC_None));
		Entry->MetaData.Category = FText::FromString(DefaultCategory);
		Entry->MetaData.ToolTip = FText::FromString(FString::Printf(
			TEXT("Managed Script Class method %s"),
			*Declaration.ManagedName.ToString()));
		Entry->MetaData.SetMetaData(ManagedFunctionKey, FString(TEXT("true")));
		Entry->MetaData.SetMetaData(FunctionIdKey, FString(Declaration.SemanticId));
		Entry->MetaData.SetMetaData(
			ManagedFunctionNameKey,
			FString(Declaration.ManagedNameText));
		Entry->MetaData.SetMetaData(
			TEXT("DisplayName"),
			FString(Declaration.ManagedNameText));
		Entry->MetaData.SetMetaData(
			BlueprintEventKey,
			FString(Declaration.bBlueprintEvent ? TEXT("true") : TEXT("false")));
		Entry->MetaData.SetMetaData(
			BlueprintEventSuperModeKey,
			FString(Declaration.bBlueprintEvent ? TEXT("explicit") : TEXT("none")));
		Entry->MetaData.RemoveMetaData(BlueprintOverrideDeclaringTypePathKey);
		Entry->MetaData.RemoveMetaData(BlueprintOverrideFunctionNameKey);
		if (Declaration.bIsStatic)
		{
			Entry->MetaData.SetMetaData(
				TEXT("WorldContext"),
				FString(WorldContextObjectName.ToString()));
			Entry->MetaData.SetMetaData(
				TEXT("DefaultToSelf"),
				FString(WorldContextObjectName.ToString()));
		}
		else
		{
			Entry->MetaData.RemoveMetaData(TEXT("WorldContext"));
			Entry->MetaData.RemoveMetaData(TEXT("DefaultToSelf"));
		}

		if (!bCreated && FunctionGraphSignatureMatches(*InOutGraph, Declaration))
		{
			return true;
		}

		const TArray<TSharedPtr<FUserPinInfo>> PreviousEntryPins = Entry->UserDefinedPins;
		for (const TSharedPtr<FUserPinInfo>& Pin : PreviousEntryPins)
		{
			Entry->RemoveUserDefinedPin(Pin);
		}
		const TArray<TSharedPtr<FUserPinInfo>> PreviousResultPins = Result->UserDefinedPins;
		for (const TSharedPtr<FUserPinInfo>& Pin : PreviousResultPins)
		{
			Result->RemoveUserDefinedPin(Pin);
		}
		if (Declaration.bIsStatic &&
			Entry->CreateUserDefinedPin(
				WorldContextObjectName,
				MakeWorldContextPinType(),
				EGPD_Output,
				false) == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Unreal could not create WorldContextObject for managed static function '%s'."),
				*Declaration.ManagedName.ToString());
			return false;
		}
		for (const FFunctionParameterDeclaration& Parameter : Declaration.Parameters)
		{
			UK2Node_EditablePinBase* PinOwner = Parameter.Direction ==
			                                    EFinareManagedParameterDirection::Output
				                                    ? static_cast<UK2Node_EditablePinBase*>(Result)
				                                    : static_cast<UK2Node_EditablePinBase*>(Entry);
			const EEdGraphPinDirection PinDirection = Parameter.Direction ==
			                                          EFinareManagedParameterDirection::Output
				                                          ? EGPD_Input
				                                          : EGPD_Output;
			if (PinOwner->CreateUserDefinedPin(
				Parameter.Name,
				Parameter.PinType,
				PinDirection,
				false) == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Unreal could not create parameter '%s' for managed function '%s'."),
					*Parameter.Name.ToString(),
					*Declaration.ManagedName.ToString());
				return false;
			}
		}
		if (Declaration.bHasReturnValue &&
			Result->CreateUserDefinedPin(
				UEdGraphSchema_K2::PN_ReturnValue,
				Declaration.ReturnPinType,
				EGPD_Input,
				false) == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Unreal could not create the return pin for managed function '%s'."),
				*Declaration.ManagedName.ToString());
			return false;
		}
		Entry->ReconstructNode();
		Result->ReconstructNode();
		Entry->BreakAllNodeLinks();
		Result->BreakAllNodeLinks();
		UEdGraphPin* ThenPin = Entry->FindPin(UEdGraphSchema_K2::PN_Then, EGPD_Output);
		UEdGraphPin* ExecutePin = Result->FindPin(UEdGraphSchema_K2::PN_Execute, EGPD_Input);
		const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
		if (ThenPin == nullptr || ExecutePin == nullptr ||
			!Schema->TryCreateConnection(ThenPin, ExecutePin))
		{
			OutError = FString::Printf(
				TEXT("Unreal could not connect generated function '%s' entry to its result."),
				*Declaration.ManagedName.ToString());
			return false;
		}
		return true;
	}

	bool ApplyPlan(
		UBlueprint& Blueprint,
		const FSyncPlan& Plan,
		FString& OutError,
		const bool bCombinedParentChange)
	{
		FScopedBlueprintStructuralSuppression StructuralSuppression(
			Blueprint,
			bCombinedParentChange);
		Blueprint.Modify();
		for (const FName& StaleName : Plan.StaleGeneratedVariables)
		{
			FBlueprintEditorUtils::RemoveMemberVariable(&Blueprint, StaleName);
		}
		for (const FGuid& StaleFunctionId : Plan.StaleGeneratedFunctionIds)
		{
			UEdGraph* StaleGraph = FindManagedFunctionGraphById(
				Blueprint,
				StaleFunctionId);
			if (StaleGraph != nullptr)
			{
				FBlueprintEditorUtils::RemoveGraph(
					&Blueprint,
					StaleGraph,
					EGraphRemoveFlags::MarkTransient);
			}
		}

		for (const FString& InterfacePath : Plan.InterfacePathsToRemove)
		{
			UClass* InterfaceClass = LoadObject<UClass>(nullptr, *InterfacePath);
			if (InterfaceClass == nullptr ||
				!InterfaceClass->HasAnyClassFlags(CLASS_Interface))
			{
				OutError = FString::Printf(
					TEXT("Cannot remove generated interface '%s' because its native class is unavailable."),
					*InterfacePath);
				return false;
			}
			FBlueprintEditorUtils::RemoveInterface(
				&Blueprint,
				InterfaceClass->GetClassPathName(),
				false);
		}
		for (const FString& InterfacePath : Plan.InterfacePathsToAdd)
		{
			UClass* InterfaceClass = LoadObject<UClass>(nullptr, *InterfacePath);
			if (InterfaceClass == nullptr ||
				!InterfaceClass->HasAnyClassFlags(CLASS_Interface))
			{
				OutError = FString::Printf(
					TEXT("Cannot implement generated interface '%s' because its native class is unavailable."),
					*InterfacePath);
				return false;
			}
			if (!FBlueprintEditorUtils::ImplementNewInterface(
				&Blueprint,
				InterfaceClass->GetClassPathName()))
			{
				OutError = FString::Printf(
					TEXT("Unreal could not implement generated interface '%s' on '%s'."),
					*InterfacePath,
					*Blueprint.GetPathName());
				return false;
			}
		}

		TMap<FGuid, FName> TemporaryNames;
		for (const FPlannedState& Planned : Plan.States)
		{
			if (!Planned.bExisting || Planned.ExistingName == Planned.Declaration.Name)
			{
				continue;
			}
			const int32 ExistingIndex = FindVariableByStateId(
				Blueprint,
				Planned.Declaration.SemanticId);
			if (ExistingIndex == INDEX_NONE)
			{
				OutError = FString::Printf(
					TEXT("Cannot find generated state '%s' during rename."),
					*Planned.Declaration.SemanticId);
				return false;
			}
			const FName TemporaryName = MakeTemporaryName(Blueprint, Planned.Declaration.Id);
			FBlueprintEditorUtils::RenameMemberVariable(
				&Blueprint,
				Blueprint.NewVariables[ExistingIndex].VarName,
				TemporaryName);
			TemporaryNames.Add(Planned.Declaration.Id, TemporaryName);
		}

		for (const FPlannedState& Planned : Plan.States)
		{
			if (Planned.bExisting)
			{
				continue;
			}
			if (!FBlueprintEditorUtils::AddMemberVariable(
				&Blueprint,
				Planned.Declaration.Name,
				Planned.Declaration.PinType,
				Planned.AppliedDefault))
			{
				OutError = FString::Printf(
					TEXT("Unreal could not add generated Blueprint property '%s'."),
					*Planned.Declaration.Name.ToString());
				return false;
			}
			const int32 AddedIndex = FBlueprintEditorUtils::FindNewVariableIndex(
				&Blueprint,
				Planned.Declaration.Name);
			if (AddedIndex == INDEX_NONE)
			{
				OutError = FString::Printf(
					TEXT("Generated Blueprint property '%s' disappeared after creation."),
					*Planned.Declaration.Name.ToString());
				return false;
			}
			Blueprint.NewVariables[AddedIndex].VarGuid = Planned.Declaration.Id;
		}

		for (const FPlannedState& Planned : Plan.States)
		{
			if (const FName* TemporaryName = TemporaryNames.Find(Planned.Declaration.Id))
			{
				FBlueprintEditorUtils::RenameMemberVariable(
					&Blueprint,
					*TemporaryName,
					Planned.Declaration.Name);
			}

			int32 VariableIndex = FindVariableByGuid(Blueprint, Planned.Declaration.Id);
			if (VariableIndex == INDEX_NONE)
			{
				VariableIndex = FindVariableByStateId(
					Blueprint,
					Planned.Declaration.SemanticId);
			}
			if (VariableIndex == INDEX_NONE)
			{
				OutError = FString::Printf(
					TEXT("Generated Blueprint property '%s' cannot be finalized."),
					*Planned.Declaration.Name.ToString());
				return false;
			}

			FBPVariableDescription& Variable = Blueprint.NewVariables[VariableIndex];
			Variable.VarName = Planned.Declaration.Name;
			Variable.VarGuid = Planned.Declaration.Id;
			Variable.VarType = Planned.Declaration.PinType;
			Variable.FriendlyName = FName::NameToDisplayString(
				Planned.Declaration.Name.ToString(),
				Planned.Declaration.PinType.PinCategory == UEdGraphSchema_K2::PC_Boolean);
			Variable.Category = FText::FromString(Planned.Declaration.Category);
			Variable.PropertyFlags = Planned.Declaration.PropertyFlags;
			Variable.RepNotifyFunc = Planned.Declaration.RepNotifyFunc;
			Variable.ReplicationCondition = Planned.Declaration.ReplicationCondition;
			Variable.DefaultValue = Planned.AppliedDefault;
			Variable.SetMetaData(ManagedStateKey, TEXT("true"));
			Variable.SetMetaData(StateIdKey, Planned.Declaration.SemanticId);
			Variable.SetMetaData(
				TypeMetadataNameKey,
				Planned.Declaration.TypeMetadataName);
			Variable.SetMetaData(
				DeclarationDefaultKey,
				Planned.Declaration.DefaultValue);
			if (Planned.Declaration.PinType.PinCategory == UEdGraphSchema_K2::PC_String)
			{
				Variable.SetMetaData(TEXT("MultiLine"), TEXT("true"));
			}
			else
			{
				Variable.RemoveMetaData(TEXT("MultiLine"));
			}
		}

		for (const FPlannedFunction& Planned : Plan.Functions)
		{
			if (!Planned.bNeedsUpdate)
			{
				continue;
			}
			UEdGraph* Graph = Planned.Declaration.bInterfaceFunction
				                  ? FindFunctionGraphByName(Blueprint, Planned.Declaration.InternalName)
				                  : (Planned.bExisting
					                     ? FindManagedFunctionGraphById(Blueprint, Planned.Declaration.Id)
					                     : nullptr);
			if ((Planned.bExisting || Planned.Declaration.bInterfaceFunction) &&
				Graph == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Generated Blueprint function '%s' disappeared before materialization."),
					*Planned.Declaration.ManagedName.ToString());
				return false;
			}
			if (!ConfigureFunctionGraph(
				Blueprint,
				Planned.Declaration,
				Graph,
				OutError))
			{
				return false;
			}
		}

		// Parent preparation is deliberately separate from compilation.  Refresh
		// generated nodes only after stale members and renamed declarations have
		// been applied, so a removed override is never reconstructed against the
		// old generated class before the combined compile.
		StructuralSuppression.Restore();
		if (bCombinedParentChange)
		{
			FBlueprintEditorUtils::RefreshAllNodes(&Blueprint);
		}
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
		FKismetEditorUtilities::CompileBlueprint(&Blueprint);
		if (Blueprint.Status == BS_Error)
		{
			OutError = FString::Printf(
				TEXT("Generated Blueprint '%s' failed to compile after state materialization."),
				*Blueprint.GetPathName());
			return false;
		}
		UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
		if ((!Plan.Functions.IsEmpty() || !Plan.LifecycleBindings.IsEmpty() ||
				!Plan.InputBindings.IsEmpty() || !Plan.DelegateBindings.IsEmpty() ||
				!Plan.InterfaceBindings.IsEmpty()) &&
			GeneratedClass == nullptr)
		{
			if (Blueprint.GetOuter() == GetTransientPackage())
			{
				// StaticDuplicateObject uses the stock generated-class type for the
				// disposable preflight copy. Its graph compile is the required
				// validation; persistent binding is applied to the exact proxy.
				return true;
			}
			OutError = FString::Printf(
				TEXT(
					"Generated Blueprint '%s' predates the managed-function class carrier. Recreate or migrate the Script Class proxy before exposing managed functions."),
				*Blueprint.GetPathName());
			return false;
		}
		if (GeneratedClass != nullptr)
		{
			GeneratedClass->Modify();
			const UFinareBlueprint* UnifiedBlueprint =
				Cast<UFinareBlueprint>(&Blueprint);
			GeneratedClass->ManagedScriptAsset = UnifiedBlueprint != nullptr
				                                     ? UnifiedBlueprint->ScriptAsset
				                                     : nullptr;
			GeneratedClass->ManagedLifecycleBindings = Plan.LifecycleBindings;
			GeneratedClass->ManagedInputActionBindings = Plan.InputBindings;
			GeneratedClass->ManagedDelegateBindings = Plan.DelegateBindings;
			GeneratedClass->ManagedInterfaceBindings = Plan.InterfaceBindings;
			GeneratedClass->ManagedFunctionBindings.Reset();
			for (const FPlannedFunction& Planned : Plan.Functions)
			{
				FFinareManagedFunctionBinding Binding;
				Binding.ManagedName = Planned.Declaration.ManagedName.ToString();
				Binding.FunctionId = Planned.Declaration.Id;
				Binding.AbiVersion = 3;
				Binding.bStatic = Planned.Declaration.bIsStatic;
				Binding.RpcTarget = Planned.Declaration.RpcTarget;
				Binding.bReliable = Planned.Declaration.bReliable;
				Binding.RepNotifyProperty = Planned.Declaration.RepNotifyProperty;
				Binding.bBlueprintEvent = Planned.Declaration.bBlueprintEvent;
				Binding.bInterfaceFunction =
					Planned.Declaration.bInterfaceFunction;
				Binding.BlueprintEventSuperMode =
					Planned.Declaration.BlueprintEventSuperMode;
				Binding.BlueprintOverrideDeclaringTypePath =
					Planned.Declaration.BlueprintOverrideDeclaringTypePath;
				Binding.BlueprintOverrideFunctionName =
					Planned.Declaration.BlueprintOverrideFunctionNameText;
				Binding.ReturnType = MakeRuntimeValueTypeBinding(
					Planned.Declaration.ReturnValueType);
				Binding.ParameterTypes.Reserve(Planned.Declaration.Parameters.Num());
				Binding.ParameterNames.Reserve(Planned.Declaration.Parameters.Num());
				Binding.ParameterDirections.Reserve(
					Planned.Declaration.Parameters.Num());
				for (const FFunctionParameterDeclaration& Parameter :
				     Planned.Declaration.Parameters)
				{
					Binding.ParameterTypes.Add(
						MakeRuntimeValueTypeBinding(Parameter.ValueType));
					Binding.ParameterNames.Add(EffectiveParameterName(Parameter));
					Binding.ParameterDirections.Add(Parameter.Direction);
				}
				GeneratedClass->ManagedFunctionBindings.Add(
					Planned.Declaration.InternalName,
					MoveTemp(Binding));
			}
			GeneratedClass->BindManagedFunctions();
			const bool bNetworked = Plan.States.ContainsByPredicate([](const FPlannedState& S)
				{
					return (S.Declaration.PropertyFlags & CPF_Net) != 0;
				}) ||
				Plan.Functions.ContainsByPredicate([](const FPlannedFunction& F)
				{
					return F.Declaration.RpcTarget != EFinareRpcTarget::None;
				});
			if (bNetworked)
			{
				if (AActor* Actor = Cast<AActor>(GeneratedClass->GetDefaultObject()))
				{
					Actor->SetReplicates(true);
				}
				if (UActorComponent* Component = Cast<UActorComponent>(GeneratedClass->GetDefaultObject()))
				{
					Component->
						SetIsReplicated(true);
				}
			}
			for (const FPlannedFunction& Planned : Plan.Functions)
			{
				if (!GeneratedClass->IsManagedFunctionBound(
					Planned.Declaration.InternalName))
				{
					OutError = FString::Printf(
						TEXT("Generated Blueprint function '%s' did not bind its native managed dispatcher."),
						*Planned.Declaration.ManagedName.ToString());
					return false;
				}
			}
		}
		return true;
	}
}
