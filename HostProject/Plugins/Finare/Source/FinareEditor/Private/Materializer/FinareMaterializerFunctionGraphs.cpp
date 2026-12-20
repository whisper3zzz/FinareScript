#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool ResolveBlueprintOverrideFunction(
		const UBlueprint& Blueprint,
		const FFunctionDeclaration& Declaration,
		UFunction*& OutFunction,
		FString& OutError,
		const UClass* ProspectiveParentClass)
	{
		OutFunction = nullptr;
		if (!Declaration.bBlueprintOverride)
		{
			return true;
		}

		UClass* DeclaringClass = LoadObject<UClass>(
			nullptr,
			*Declaration.BlueprintOverrideDeclaringTypePath);
		if (DeclaringClass == nullptr ||
			DeclaringClass->GetPathName() != Declaration.BlueprintOverrideDeclaringTypePath)
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' cannot load declaring class '%s'."),
				*Declaration.ManagedName.ToString(),
				*Declaration.BlueprintOverrideDeclaringTypePath);
			return false;
		}
		const UClass* EffectiveParentClass = ProspectiveParentClass != nullptr
			                                     ? ProspectiveParentClass
			                                     : Blueprint.ParentClass;
		if (EffectiveParentClass == nullptr ||
			!EffectiveParentClass->IsChildOf(DeclaringClass))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' targets '%s', but Blueprint parent '%s' is not its child."),
				*Declaration.ManagedName.ToString(),
				*Declaration.BlueprintOverrideDeclaringTypePath,
				*GetPathNameSafe(EffectiveParentClass));
			return false;
		}

		UFunction* Function = DeclaringClass->FindFunctionByName(
			FName(*Declaration.BlueprintOverrideFunctionNameText),
			EIncludeSuperFlag::ExcludeSuper);
		if (Function == nullptr || Function->GetOuterUClass() != DeclaringClass)
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' requires function '%s' to be declared directly by '%s'."),
				*Declaration.ManagedName.ToString(),
				*Declaration.BlueprintOverrideFunctionNameText,
				*Declaration.BlueprintOverrideDeclaringTypePath);
			return false;
		}
		if (!Function->HasAnyFunctionFlags(FUNC_BlueprintEvent) ||
			Function->HasAnyFunctionFlags(FUNC_Final | FUNC_Static | FUNC_Net))
		{
			OutError = FString::Printf(
				TEXT(
					"Blueprint override '%s' targets '%s:%s', which must be an instance Blueprint event without Final, Static, or Net flags."),
				*Declaration.ManagedName.ToString(),
				*Declaration.BlueprintOverrideDeclaringTypePath,
				*Declaration.BlueprintOverrideFunctionNameText);
			return false;
		}
		OutFunction = Function;
		return true;
	}

	bool OverridePinTypesCompatible(
		const FEdGraphPinType& ManagedType,
		const FEdGraphPinType& NativeType)
	{
		FEdGraphPinType Managed = ManagedType;
		FEdGraphPinType Native = NativeType;

		// C# directions carry the managed ref contract, while the inherited
		// graph pin carries the native const/reference qualifiers. Compare the
		// value shape after adopting those native qualifiers.
		Managed.bIsReference = Native.bIsReference;
		Managed.bIsConst = Native.bIsConst;
		if (Managed == Native)
		{
			return true;
		}

		// Container element/value identities remain exact. Broad UObject handles
		// are allowed only on scalar pins, where the native property may refine
		// the class restriction to a child Actor/UClass type.
		if (Managed.IsContainer() || Native.IsContainer())
		{
			return false;
		}
		if (Managed.PinCategory != Native.PinCategory ||
			Managed.PinSubCategory != Native.PinSubCategory ||
			Managed.PinValueType != Native.PinValueType ||
			Managed.bIsWeakPointer != Native.bIsWeakPointer)
		{
			return false;
		}
		if (Managed.PinCategory != UEdGraphSchema_K2::PC_Object &&
			Managed.PinCategory != UEdGraphSchema_K2::PC_Class)
		{
			return false;
		}

		const UClass* ManagedClass = Cast<UClass>(Managed.PinSubCategoryObject.Get());
		const UClass* NativeClass = Cast<UClass>(Native.PinSubCategoryObject.Get());
		return ManagedClass != nullptr && NativeClass != nullptr &&
			NativeClass->IsChildOf(ManagedClass);
	}

	bool NativeParameterDirection(
		const FProperty& Property,
		EFinareManagedParameterDirection& OutDirection)
	{
		if (!Property.HasAnyPropertyFlags(CPF_Parm) ||
			Property.HasAnyPropertyFlags(CPF_ReturnParm))
		{
			return false;
		}
		if (Property.HasAnyPropertyFlags(CPF_ConstParm))
		{
			// Native const& parameters are read-only inputs even when a producer
			// happens to carry an additional OutParm bit.
			OutDirection = EFinareManagedParameterDirection::Input;
		}
		else if (!Property.HasAnyPropertyFlags(CPF_OutParm))
		{
			OutDirection = EFinareManagedParameterDirection::Input;
		}
		else if (Property.HasAnyPropertyFlags(CPF_ReferenceParm))
		{
			OutDirection = EFinareManagedParameterDirection::InputOutput;
		}
		else
		{
			OutDirection = EFinareManagedParameterDirection::Output;
		}
		return true;
	}

	bool ValidateBlueprintOverrideSignature(
		const UFunction& NativeFunction,
		FFunctionDeclaration& Declaration,
		FString& OutError)
	{
		const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
		TArray<const FProperty*> NativeParameters;
		for (TFieldIterator<FProperty> It(
			     &NativeFunction,
			     EFieldIteratorFlags::ExcludeSuper);
		     It;
		     ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_Parm) &&
				!It->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				NativeParameters.Add(*It);
			}
		}
		if (NativeParameters.Num() != Declaration.Parameters.Num())
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' parameter count %d does not match native '%s' count %d."),
				*Declaration.ManagedName.ToString(),
				Declaration.Parameters.Num(),
				*NativeFunction.GetName(),
				NativeParameters.Num());
			return false;
		}
		for (int32 Index = 0; Index < NativeParameters.Num(); ++Index)
		{
			const FProperty& NativeParameter = *NativeParameters[Index];
			FEdGraphPinType NativePinType;
			EFinareManagedParameterDirection NativeDirection;
			if (!Schema->ConvertPropertyToPinType(&NativeParameter, NativePinType) ||
				!NativeParameterDirection(NativeParameter, NativeDirection))
			{
				OutError = FString::Printf(
					TEXT("Blueprint override '%s' cannot convert native parameter '%s'."),
					*Declaration.ManagedName.ToString(),
					*NativeParameter.GetName());
				return false;
			}
			FFunctionParameterDeclaration& ManagedParameter = Declaration.Parameters[Index];
			if (ManagedParameter.Direction != NativeDirection ||
				ManagedParameter.Direction == EFinareManagedParameterDirection::InputOutput &&
				!ManagedParameter.PinType.bIsReference ||
				!OverridePinTypesCompatible(ManagedParameter.PinType, NativePinType))
			{
				OutError = FString::Printf(
					TEXT("Blueprint override '%s' parameter '%s' (%s) does not match native '%s' (%s)."),
					*Declaration.ManagedName.ToString(),
					*ManagedParameter.Name.ToString(),
					ParameterDirectionName(ManagedParameter.Direction),
					*NativeParameter.GetName(),
					ParameterDirectionName(NativeDirection));
				return false;
			}
			ManagedParameter.NativeName = NativeParameter.GetFName();
		}

		const FProperty* NativeReturn = NativeFunction.GetReturnProperty();
		if (Declaration.bHasReturnValue != (NativeReturn != nullptr))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' return shape does not match native '%s'."),
				*Declaration.ManagedName.ToString(),
				*NativeFunction.GetName());
			return false;
		}
		if (NativeReturn != nullptr)
		{
			FEdGraphPinType NativeReturnType;
			if (!Schema->ConvertPropertyToPinType(NativeReturn, NativeReturnType) ||
				!OverridePinTypesCompatible(Declaration.ReturnPinType, NativeReturnType))
			{
				OutError = FString::Printf(
					TEXT("Blueprint override '%s' return type does not match native '%s'."),
					*Declaration.ManagedName.ToString(),
					*NativeFunction.GetName());
				return false;
			}
		}
		return true;
	}

	const FKismetUserDeclaredFunctionMetadata* GetFunctionEntryMetadata(
		const UEdGraph& Graph)
	{
		TArray<UK2Node_FunctionEntry*> EntryNodes;
		Graph.GetNodesOfClass(EntryNodes);
		return EntryNodes.Num() == 1 ? &EntryNodes[0]->MetaData : nullptr;
	}

	bool HasManagedFunctionGraphMetadata(const UEdGraph& Graph)
	{
		const FKismetUserDeclaredFunctionMetadata* Metadata =
			GetFunctionEntryMetadata(Graph);
		return Metadata != nullptr && Metadata->HasMetaData(ManagedFunctionKey) &&
			Metadata->GetMetaData(ManagedFunctionKey) == TEXT("true");
	}

	const FFinareManagedFunctionBinding* FindPersistedManagedFunctionBinding(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph)
	{
		const UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
		const FFinareManagedFunctionBinding* Binding = GeneratedClass != nullptr
			                                               ? GeneratedClass->ManagedFunctionBindings.Find(
				                                               Graph.GetFName())
			                                               : nullptr;
		if (Binding == nullptr || !Binding->FunctionId.IsValid())
		{
			return nullptr;
		}

		// Interface implementation graphs are reconstructed by Kismet during
		// package load, and UE does not retain their entry-node metadata. The
		// product GeneratedClass binding is the durable ownership record for that
		// special graph kind. Ordinary function graphs additionally retain their
		// semantic GraphGuid so a stale binding cannot claim a user graph by name.
		return Binding->bInterfaceFunction || Graph.GraphGuid == Binding->FunctionId
			       ? Binding
			       : nullptr;
	}

	bool IsManagedFunctionGraph(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph)
	{
		return HasManagedFunctionGraphMetadata(Graph) ||
			FindPersistedManagedFunctionBinding(Blueprint, Graph) != nullptr;
	}

	bool TryReadManagedFunctionGraphId(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph,
		FGuid& OutId)
	{
		const FKismetUserDeclaredFunctionMetadata* Metadata =
			GetFunctionEntryMetadata(Graph);
		if (HasManagedFunctionGraphMetadata(Graph))
		{
			return Metadata != nullptr && Metadata->HasMetaData(FunctionIdKey) &&
				ParseSemanticId(Metadata->GetMetaData(FunctionIdKey), OutId);
		}
		if (const FFinareManagedFunctionBinding* Binding =
			FindPersistedManagedFunctionBinding(Blueprint, Graph))
		{
			OutId = Binding->FunctionId;
			return true;
		}
		return false;
	}

	UEdGraph* FindManagedFunctionGraphById(UBlueprint& Blueprint, const FGuid& Id)
	{
		TArray<UEdGraph*> Graphs;
		Graphs.Reserve(Blueprint.FunctionGraphs.Num() + Blueprint.ImplementedInterfaces.Num() * 4);
		for (UEdGraph* Graph : Blueprint.FunctionGraphs)
		{
			Graphs.AddUnique(Graph);
		}
		for (const FBPInterfaceDescription& Interface : Blueprint.ImplementedInterfaces)
		{
			for (UEdGraph* Graph : Interface.Graphs)
			{
				Graphs.AddUnique(Graph);
			}
		}
		for (UEdGraph* Graph : Graphs)
		{
			FGuid CandidateId;
			if (Graph != nullptr && IsManagedFunctionGraph(Blueprint, *Graph) &&
				TryReadManagedFunctionGraphId(Blueprint, *Graph, CandidateId) &&
				CandidateId == Id)
			{
				return Graph;
			}
		}
		return nullptr;
	}

	bool IsInterfaceGraph(const UBlueprint& Blueprint, const UEdGraph* Candidate)
	{
		if (Candidate == nullptr)
		{
			return false;
		}
		for (const FBPInterfaceDescription& Interface : Blueprint.ImplementedInterfaces)
		{
			if (Interface.Graphs.Contains(Candidate))
			{
				return true;
			}
		}
		return false;
	}

	UEdGraph* FindFunctionGraphByName(const UBlueprint& Blueprint, FName Name)
	{
		for (UEdGraph* Graph : Blueprint.FunctionGraphs)
		{
			if (Graph != nullptr && Graph->GetFName() == Name)
			{
				return Graph;
			}
		}
		for (const FBPInterfaceDescription& Interface : Blueprint.ImplementedInterfaces)
		{
			for (UEdGraph* Graph : Interface.Graphs)
			{
				if (Graph != nullptr && Graph->GetFName() == Name)
				{
					return Graph;
				}
			}
		}
		return nullptr;
	}

	UK2Node_Event* FindUserOwnedOverrideEvent(
		const UBlueprint& Blueprint,
		FName FunctionName)
	{
		for (UEdGraph* Ubergraph : Blueprint.UbergraphPages)
		{
			if (Ubergraph == nullptr)
			{
				continue;
			}
			TArray<UK2Node_Event*> EventNodes;
			Ubergraph->GetNodesOfClass(EventNodes);
			for (UK2Node_Event* EventNode : EventNodes)
			{
				if (EventNode == nullptr || !EventNode->bOverrideFunction ||
					EventNode->IsAutomaticallyPlacedGhostNode() ||
					EventNode->EventReference.GetMemberName() != FunctionName)
				{
					continue;
				}
				UFunction* Signature = EventNode->FindEventSignatureFunction();
				if (Signature != nullptr && Signature->GetFName() == FunctionName)
				{
					return EventNode;
				}
			}
		}
		return nullptr;
	}

	bool FunctionGraphSignatureMatches(
		const UEdGraph& Graph,
		const FFunctionDeclaration& Declaration)
	{
		if (Graph.GetFName() != Declaration.InternalName ||
			Graph.GraphGuid != Declaration.Id)
		{
			return false;
		}
		TArray<UK2Node_FunctionEntry*> EntryNodes;
		TArray<UK2Node_FunctionResult*> ResultNodes;
		Graph.GetNodesOfClass(EntryNodes);
		Graph.GetNodesOfClass(ResultNodes);
		const int32 ParameterOffset = Declaration.bIsStatic ? 1 : 0;
		int32 InputParameterCount = 0;
		int32 OutputParameterCount = 0;
		for (const FFunctionParameterDeclaration& Parameter : Declaration.Parameters)
		{
			if (Parameter.Direction ==
				EFinareManagedParameterDirection::Output)
			{
				++OutputParameterCount;
			}
			else
			{
				++InputParameterCount;
			}
		}
		if (EntryNodes.Num() != 1 || ResultNodes.Num() != 1 ||
			EntryNodes[0]->UserDefinedPins.Num() !=
			InputParameterCount + ParameterOffset ||
			ResultNodes[0]->UserDefinedPins.Num() !=
			(Declaration.bHasReturnValue ? 1 : 0) + OutputParameterCount)
		{
			return false;
		}
		const int32 RelevantFlags = FUNC_Public | FUNC_BlueprintCallable | FUNC_Static |
			FUNC_Event | FUNC_BlueprintEvent | FUNC_Net | FUNC_NetServer | FUNC_NetClient | FUNC_NetMulticast |
			FUNC_NetReliable;
		const int32 ExpectedFlags = FUNC_Public | FUNC_BlueprintCallable | FinareRpcFlags(
				Declaration.RpcTarget, Declaration.bReliable) |
			(Declaration.bIsStatic ? FUNC_Static : FUNC_None) |
			(Declaration.bBlueprintEvent
				 ? static_cast<int32>(FUNC_Event | FUNC_BlueprintEvent)
				 : FUNC_None);
		if ((EntryNodes[0]->GetExtraFlags() & RelevantFlags) != ExpectedFlags)
		{
			return false;
		}
		if (Declaration.bIsStatic)
		{
			const TSharedPtr<FUserPinInfo>& WorldContextPin =
				EntryNodes[0]->UserDefinedPins[0];
			if (!WorldContextPin.IsValid() ||
				WorldContextPin->PinName != WorldContextObjectName ||
				WorldContextPin->PinType != MakeWorldContextPinType() ||
				WorldContextPin->DesiredPinDirection != EGPD_Output)
			{
				return false;
			}
		}
		int32 EntryParameterIndex = ParameterOffset;
		int32 ResultParameterIndex = 0;
		for (const FFunctionParameterDeclaration& Parameter : Declaration.Parameters)
		{
			const bool bOutputOnly = Parameter.Direction ==
				EFinareManagedParameterDirection::Output;
			const TSharedPtr<FUserPinInfo>& Pin = bOutputOnly
				                                      ? ResultNodes[0]->UserDefinedPins[ResultParameterIndex++]
				                                      : EntryNodes[0]->UserDefinedPins[EntryParameterIndex++];
			if (!Pin.IsValid() || Pin->PinName != Parameter.Name ||
				Pin->PinType != Parameter.PinType ||
				Pin->DesiredPinDirection != (bOutputOnly ? EGPD_Input : EGPD_Output))
			{
				return false;
			}
		}
		if (Declaration.bHasReturnValue)
		{
			const TSharedPtr<FUserPinInfo>& Pin =
				ResultNodes[0]->UserDefinedPins[OutputParameterCount];
			if (!Pin.IsValid() || Pin->PinName != UEdGraphSchema_K2::PN_ReturnValue ||
				Pin->PinType != Declaration.ReturnPinType ||
				Pin->DesiredPinDirection != EGPD_Input)
			{
				return false;
			}
		}
		return true;
	}

	bool OverrideFunctionGraphSignatureMatches(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph,
		const FFunctionDeclaration& Declaration)
	{
		UFunction* NativeFunction = nullptr;
		FString UnusedError;
		if (!ResolveBlueprintOverrideFunction(
				Blueprint,
				Declaration,
				NativeFunction,
				UnusedError) ||
			NativeFunction == nullptr ||
			Graph.GetFName() != Declaration.InternalName ||
			Graph.GraphGuid != Declaration.Id)
		{
			return false;
		}

		TArray<UK2Node_FunctionEntry*> EntryNodes;
		TArray<UK2Node_FunctionResult*> ResultNodes;
		Graph.GetNodesOfClass(EntryNodes);
		Graph.GetNodesOfClass(ResultNodes);
		const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
		const int32 RelevantFlags = FUNC_Public | FUNC_BlueprintCallable |
			FUNC_Event | FUNC_BlueprintEvent | FUNC_Const;
		int32 ExpectedFlags = FUNC_Public | FUNC_BlueprintCallable |
			FUNC_Event | FUNC_BlueprintEvent;
		if (NativeFunction->HasAnyFunctionFlags(FUNC_Const))
		{
			ExpectedFlags |= FUNC_Const;
		}
		if (EntryNodes.Num() != 1 ||
			EntryNodes[0]->FunctionReference.GetMemberName() !=
			NativeFunction->GetFName() ||
			EntryNodes[0]->FunctionReference.GetMemberParentClass() !=
			NativeFunction->GetOuterUClass() ||
			(EntryNodes[0]->GetExtraFlags() & RelevantFlags) != ExpectedFlags)
		{
			return false;
		}

		int32 ExpectedEntryPins = 0;
		int32 ExpectedResultPins = 0;
		for (TFieldIterator<FProperty> It(
			     NativeFunction,
			     EFieldIteratorFlags::ExcludeSuper);
		     It;
		     ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_Parm) ||
				It->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				continue;
			}
			EFinareManagedParameterDirection NativeDirection;
			if (!NativeParameterDirection(**It, NativeDirection))
			{
				return false;
			}
			const bool bInput = NativeDirection !=
				EFinareManagedParameterDirection::Output;
			if (bInput)
			{
				++ExpectedEntryPins;
			}
			else
			{
				++ExpectedResultPins;
			}
		}
		if (NativeFunction->GetReturnProperty() != nullptr)
		{
			++ExpectedResultPins;
		}
		auto CountDataPins = [](const UK2Node* Node)
		{
			return Node == nullptr
				       ? 0
				       : Node->Pins.Num() - Node->Pins.ContainsByPredicate(
					       [](const UEdGraphPin* Pin)
					       {
						       return Pin != nullptr && Pin->PinType.PinCategory ==
							       UEdGraphSchema_K2::PC_Exec;
					       });
		};
		if (CountDataPins(EntryNodes[0]) != ExpectedEntryPins ||
			ResultNodes.Num() != (ExpectedResultPins > 0 ? 1 : 0) ||
			(ExpectedResultPins > 0 &&
				CountDataPins(ResultNodes[0]) != ExpectedResultPins))
		{
			return false;
		}

		int32 EntryIndex = 0;
		int32 ResultIndex = 0;
		for (TFieldIterator<FProperty> It(
			     NativeFunction,
			     EFieldIteratorFlags::ExcludeSuper);
		     It;
		     ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_Parm) ||
				It->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				continue;
			}
			FEdGraphPinType NativePinType;
			if (!Schema->ConvertPropertyToPinType(*It, NativePinType))
			{
				return false;
			}
			EFinareManagedParameterDirection NativeDirection;
			if (!NativeParameterDirection(**It, NativeDirection))
			{
				return false;
			}
			const bool bInput = NativeDirection !=
				EFinareManagedParameterDirection::Output;
			const FName ExpectedName = It->GetFName();
			UEdGraphPin* Pin = bInput
				                   ? EntryNodes[0]->FindPin(ExpectedName, EGPD_Output)
				                   : ResultNodes[0]->FindPin(ExpectedName, EGPD_Input);
			if (Pin == nullptr || Pin->PinName != ExpectedName ||
				Pin->PinType != NativePinType ||
				Pin->Direction != (bInput ? EGPD_Output : EGPD_Input))
			{
				return false;
			}
		}
		if (const FProperty* NativeReturn = NativeFunction->GetReturnProperty())
		{
			FEdGraphPinType NativeReturnType;
			if (!Schema->ConvertPropertyToPinType(NativeReturn, NativeReturnType) ||
				ResultNodes.Num() != 1)
			{
				return false;
			}
			UEdGraphPin* ReturnPin = ResultNodes[0]->FindPin(
				UEdGraphSchema_K2::PN_ReturnValue,
				EGPD_Input);
			if (ReturnPin == nullptr ||
				ReturnPin->PinType != NativeReturnType ||
				ReturnPin->Direction != EGPD_Input)
			{
				return false;
			}
		}
		return true;
	}

	bool RuntimeValueTypeBindingMatches(
		const FFinareManagedValueTypeBinding& Binding,
		const FFunctionValueTypeDeclaration& Declaration)
	{
		if (Binding.UnrealTypePath != Declaration.UnrealTypePath ||
			Binding.StructFields.Num() != Declaration.StructFieldPaths.Num())
		{
			return false;
		}
		for (int32 Index = 0; Index < Binding.StructFields.Num(); ++Index)
		{
			if (Binding.StructFields[Index].Segments !=
				Declaration.StructFieldPaths[Index])
			{
				return false;
			}
		}
		return true;
	}

	bool RuntimeFunctionBindingContractMatches(
		const FFinareManagedFunctionBinding& Binding,
		const FFunctionDeclaration& Declaration)
	{
		if (!Binding.ManagedName.Equals(
				Declaration.ManagedNameText,
				ESearchCase::CaseSensitive) ||
			Binding.AbiVersion != 3 ||
			Binding.bStatic != Declaration.bIsStatic ||
			Binding.RpcTarget != Declaration.RpcTarget || Binding.bReliable != Declaration.bReliable ||
			Binding.RepNotifyProperty != Declaration.RepNotifyProperty ||
			Binding.bBlueprintEvent != Declaration.bBlueprintEvent ||
			Binding.bInterfaceFunction != Declaration.bInterfaceFunction ||
			Binding.BlueprintEventSuperMode != Declaration.BlueprintEventSuperMode ||
			!Binding.BlueprintOverrideDeclaringTypePath.Equals(
				Declaration.BlueprintOverrideDeclaringTypePath,
				ESearchCase::CaseSensitive) ||
			!Binding.BlueprintOverrideFunctionName.Equals(
				Declaration.BlueprintOverrideFunctionNameText,
				ESearchCase::CaseSensitive) ||
			Binding.ParameterTypes.Num() != Declaration.Parameters.Num() ||
			Binding.ParameterNames.Num() != Declaration.Parameters.Num() ||
			Binding.ParameterDirections.Num() != Declaration.Parameters.Num() ||
			!RuntimeValueTypeBindingMatches(
				Binding.ReturnType,
				Declaration.ReturnValueType))
		{
			return false;
		}
		for (int32 Index = 0; Index < Binding.ParameterTypes.Num(); ++Index)
		{
			if (Binding.ParameterNames[Index] !=
				EffectiveParameterName(Declaration.Parameters[Index]) ||
				Binding.ParameterDirections[Index] !=
				Declaration.Parameters[Index].Direction ||
				!RuntimeValueTypeBindingMatches(
					Binding.ParameterTypes[Index],
					Declaration.Parameters[Index].ValueType))
			{
				return false;
			}
		}
		return true;
	}

	bool RuntimeFunctionBindingMatches(
		const FFinareManagedFunctionBinding& Binding,
		const FFunctionDeclaration& Declaration)
	{
		return Binding.FunctionId == Declaration.Id &&
			RuntimeFunctionBindingContractMatches(Binding, Declaration);
	}

	FString BlueprintOverrideRouteForDiagnostics(
		const FString& DeclaringTypePath,
		const FString& FunctionName)
	{
		return DeclaringTypePath + TEXT(":") + FunctionName;
	}

	FString LiveBlueprintOverrideContractError(
		const UBlueprint& Blueprint,
		const FString& Route,
		const FString& Reason)
	{
		return FString::Printf(
			TEXT("Cannot synchronize live Blueprint '%s': override route '%s' %s. "
				"Stop the affected instance, synchronize the Script Class, and restart it "
				"to apply an override contract change."),
			*Blueprint.GetPathName(),
			*Route,
			*Reason);
	}

	bool ValidateLiveBlueprintOverrideContract(
		const UBlueprint& Blueprint,
		const UFinareBlueprintGeneratedClass& GeneratedClass,
		const TArray<FFunctionDeclaration>& FunctionDeclarations,
		FString& OutError)
	{
		TArray<const FFinareManagedFunctionBinding*> PersistedOverrides;
		for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
		     GeneratedClass.ManagedFunctionBindings)
		{
			const FFinareManagedFunctionBinding& Binding = Pair.Value;
			const bool bHasDeclaringType = !Binding.BlueprintOverrideDeclaringTypePath.IsEmpty();
			const bool bHasFunctionName = !Binding.BlueprintOverrideFunctionName.IsEmpty();
			if (bHasDeclaringType != bHasFunctionName)
			{
				OutError = LiveBlueprintOverrideContractError(
					Blueprint,
					BlueprintOverrideRouteForDiagnostics(
						Binding.BlueprintOverrideDeclaringTypePath,
						Binding.BlueprintOverrideFunctionName),
					TEXT("has an incomplete persisted route"));
				return false;
			}
			if (bHasDeclaringType)
			{
				PersistedOverrides.Add(&Binding);
			}
		}

		TArray<const FFunctionDeclaration*> IncomingOverrides;
		for (const FFunctionDeclaration& Declaration : FunctionDeclarations)
		{
			if (Declaration.bBlueprintOverride)
			{
				IncomingOverrides.Add(&Declaration);
			}
		}

		TSet<const FFunctionDeclaration*> MatchedIncoming;
		for (const FFinareManagedFunctionBinding* Binding : PersistedOverrides)
		{
			const FFunctionDeclaration* ByManagedName = nullptr;
			for (const FFunctionDeclaration* Declaration : IncomingOverrides)
			{
				if (Binding->ManagedName.Equals(
					Declaration->ManagedNameText,
					ESearchCase::CaseSensitive))
				{
					ByManagedName = Declaration;
					break;
				}
			}

			const FString PersistedRoute = BlueprintOverrideRouteForDiagnostics(
				Binding->BlueprintOverrideDeclaringTypePath,
				Binding->BlueprintOverrideFunctionName);
			if (ByManagedName == nullptr)
			{
				const FFunctionDeclaration* SameRoute = nullptr;
				for (const FFunctionDeclaration* Declaration : IncomingOverrides)
				{
					if (Binding->BlueprintOverrideDeclaringTypePath.Equals(
							Declaration->BlueprintOverrideDeclaringTypePath,
							ESearchCase::CaseSensitive) &&
						Binding->BlueprintOverrideFunctionName.Equals(
							Declaration->BlueprintOverrideFunctionNameText,
							ESearchCase::CaseSensitive))
					{
						SameRoute = Declaration;
						break;
					}
				}
				OutError = LiveBlueprintOverrideContractError(
					Blueprint,
					SameRoute != nullptr
						? BlueprintOverrideRouteForDiagnostics(
							SameRoute->BlueprintOverrideDeclaringTypePath,
							SameRoute->BlueprintOverrideFunctionNameText)
						: PersistedRoute,
					SameRoute != nullptr
						? TEXT("changed its managed method identity")
						: TEXT("was removed from the declaration"));
				return false;
			}

			const FString IncomingRoute = BlueprintOverrideRouteForDiagnostics(
				ByManagedName->BlueprintOverrideDeclaringTypePath,
				ByManagedName->BlueprintOverrideFunctionNameText);
			if (!Binding->BlueprintOverrideDeclaringTypePath.Equals(
					ByManagedName->BlueprintOverrideDeclaringTypePath,
					ESearchCase::CaseSensitive) ||
				!Binding->BlueprintOverrideFunctionName.Equals(
					ByManagedName->BlueprintOverrideFunctionNameText,
					ESearchCase::CaseSensitive))
			{
				OutError = LiveBlueprintOverrideContractError(
					Blueprint,
					IncomingRoute,
					FString::Printf(
						TEXT("retargeted the managed method from '%s'"),
						*PersistedRoute));
				return false;
			}
			if (!RuntimeFunctionBindingContractMatches(*Binding, *ByManagedName))
			{
				OutError = LiveBlueprintOverrideContractError(
					Blueprint,
					IncomingRoute,
					TEXT("changed its managed method, super policy, parameter mapping, direction, "
						"or return/nested type contract"));
				return false;
			}
			MatchedIncoming.Add(ByManagedName);
		}

		for (const FFunctionDeclaration* Declaration : IncomingOverrides)
		{
			if (!MatchedIncoming.Contains(Declaration))
			{
				const FString Route = BlueprintOverrideRouteForDiagnostics(
					Declaration->BlueprintOverrideDeclaringTypePath,
					Declaration->BlueprintOverrideFunctionNameText);
				OutError = LiveBlueprintOverrideContractError(
					Blueprint,
					Route,
					TEXT("was added to the declaration"));
				return false;
			}
		}
		return true;
	}

	bool FunctionGraphMatches(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph,
		const FFunctionDeclaration& Declaration)
	{
		if (Declaration.bBlueprintOverride
			    ? !OverrideFunctionGraphSignatureMatches(Blueprint, Graph, Declaration)
			    : !FunctionGraphSignatureMatches(Graph, Declaration))
		{
			return false;
		}
		// Inherited function entries are not editable, so the editor helper does
		// not expose their metadata. Read the sole entry directly; this is also
		// the ownership marker persisted by ConfigureFunctionGraph.
		const FKismetUserDeclaredFunctionMetadata* Metadata =
			GetFunctionEntryMetadata(Graph);
		const bool bMetadataMatches =
			Metadata != nullptr && Metadata->HasMetaData(ManagedFunctionKey) &&
			Metadata->GetMetaData(ManagedFunctionKey).Equals(
				TEXT("true"), ESearchCase::CaseSensitive) &&
			Metadata->HasMetaData(FunctionIdKey) &&
			Metadata->GetMetaData(FunctionIdKey).Equals(
				Declaration.SemanticId, ESearchCase::CaseSensitive) &&
			Metadata->HasMetaData(ManagedFunctionNameKey) &&
			Metadata->GetMetaData(ManagedFunctionNameKey).Equals(
				Declaration.ManagedNameText, ESearchCase::CaseSensitive) &&
			Metadata->HasMetaData(TEXT("DisplayName")) &&
			Metadata->GetMetaData(TEXT("DisplayName")).Equals(
				Declaration.ManagedNameText, ESearchCase::CaseSensitive) &&
			Metadata->HasMetaData(BlueprintEventKey) &&
			Metadata->GetMetaData(BlueprintEventKey).Equals(
				Declaration.bBlueprintEvent ? TEXT("true") : TEXT("false"),
				ESearchCase::CaseSensitive) &&
			Metadata->HasMetaData(BlueprintEventSuperModeKey) &&
			Metadata->GetMetaData(BlueprintEventSuperModeKey).Equals(
				Declaration.bBlueprintEvent ? TEXT("explicit") : TEXT("none"),
				ESearchCase::CaseSensitive) &&
			(!Declaration.bBlueprintOverride ||
				(Metadata->HasMetaData(BlueprintOverrideDeclaringTypePathKey) &&
					Metadata->GetMetaData(BlueprintOverrideDeclaringTypePathKey).Equals(
						Declaration.BlueprintOverrideDeclaringTypePath,
						ESearchCase::CaseSensitive) &&
					Metadata->HasMetaData(BlueprintOverrideFunctionNameKey) &&
					Metadata->GetMetaData(BlueprintOverrideFunctionNameKey).Equals(
						Declaration.BlueprintOverrideFunctionNameText,
						ESearchCase::CaseSensitive))) &&
			(Declaration.bBlueprintOverride ||
				(!Metadata->HasMetaData(BlueprintOverrideDeclaringTypePathKey) &&
					!Metadata->HasMetaData(BlueprintOverrideFunctionNameKey))) &&
			(!Declaration.bIsStatic ||
				(Metadata->HasMetaData(TEXT("WorldContext")) &&
					Metadata->GetMetaData(TEXT("WorldContext")).Equals(
						WorldContextObjectName.ToString(), ESearchCase::CaseSensitive)));
		if (bMetadataMatches)
		{
			return true;
		}

		// UE reconstructs interface and inherited graphs from their native owner
		// on load and can drop their user-declared function metadata. The
		// serialized generated class binding carries the same semantic identity
		// and complete ABI shape, so it is the no-change authority for these
		// graph kinds.
		const FFinareManagedFunctionBinding* PersistedBinding =
			FindPersistedManagedFunctionBinding(Blueprint, Graph);
		return (Declaration.bInterfaceFunction || Declaration.bBlueprintOverride) &&
			PersistedBinding != nullptr &&
			RuntimeFunctionBindingMatches(*PersistedBinding, Declaration);
	}

	bool ValidateInterfaceFunctionSignature(
		const FFunctionDeclaration& Declaration,
		FString& OutError)
	{
		const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
		for (const FString& InterfacePath : Declaration.InterfacePaths)
		{
			UClass* InterfaceClass = LoadObject<UClass>(nullptr, *InterfacePath);
			UFunction* Function = InterfaceClass != nullptr
				                      ? InterfaceClass->FindFunctionByName(
					                      Declaration.InternalName,
					                      EIncludeSuperFlag::IncludeSuper)
				                      : nullptr;
			if (InterfaceClass == nullptr ||
				!InterfaceClass->HasAnyClassFlags(CLASS_Interface) ||
				Function == nullptr ||
				!Function->HasAnyFunctionFlags(FUNC_BlueprintEvent))
			{
				OutError = FString::Printf(
					TEXT("Managed interface function '%s' cannot resolve Blueprint event '%s:%s'."),
					*Declaration.ManagedName.ToString(),
					*InterfacePath,
					*Declaration.InternalName.ToString());
				return false;
			}

			TArray<const FProperty*> NativeParameters;
			for (TFieldIterator<FProperty> It(Function, EFieldIteratorFlags::ExcludeSuper); It; ++It)
			{
				const FProperty* Property = *It;
				if (Property->HasAnyPropertyFlags(CPF_Parm) &&
					!Property->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					NativeParameters.Add(Property);
				}
			}
			if (NativeParameters.Num() != Declaration.Parameters.Num())
			{
				OutError = FString::Printf(
					TEXT("Managed interface function '%s' has %d parameters; native '%s:%s' has %d."),
					*Declaration.ManagedName.ToString(),
					Declaration.Parameters.Num(),
					*InterfacePath,
					*Declaration.InternalName.ToString(),
					NativeParameters.Num());
				return false;
			}
			for (int32 Index = 0; Index < NativeParameters.Num(); ++Index)
			{
				FEdGraphPinType NativePinType;
				if (!Schema->ConvertPropertyToPinType(NativeParameters[Index], NativePinType) ||
					NativePinType != Declaration.Parameters[Index].PinType)
				{
					OutError = FString::Printf(
						TEXT("Managed interface function '%s' parameter %d does not match native '%s:%s'."),
						*Declaration.ManagedName.ToString(),
						Index,
						*InterfacePath,
						*Declaration.InternalName.ToString());
					return false;
				}
			}

			const FProperty* NativeReturn = Function->GetReturnProperty();
			if (Declaration.bHasReturnValue != (NativeReturn != nullptr))
			{
				OutError = FString::Printf(
					TEXT("Managed interface function '%s' return shape does not match native '%s:%s'."),
					*Declaration.ManagedName.ToString(),
					*InterfacePath,
					*Declaration.InternalName.ToString());
				return false;
			}
			if (NativeReturn != nullptr)
			{
				FEdGraphPinType NativeReturnType;
				if (!Schema->ConvertPropertyToPinType(NativeReturn, NativeReturnType) ||
					NativeReturnType != Declaration.ReturnPinType)
				{
					OutError = FString::Printf(
						TEXT("Managed interface function '%s' return type does not match native '%s:%s'."),
						*Declaration.ManagedName.ToString(),
						*InterfacePath,
						*Declaration.InternalName.ToString());
					return false;
				}
			}
		}
		return true;
	}
}
