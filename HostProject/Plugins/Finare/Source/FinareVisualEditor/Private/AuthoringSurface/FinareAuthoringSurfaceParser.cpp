#include "AuthoringSurface/FinareAuthoringSurfaceInternal.h"

namespace UE::Finare::AuthoringSurface::Private
{
	bool IsSemanticId(const FString& Value)
	{
		if (!Value.StartsWith(TEXT("us_")) || Value.Len() != 35)
		{
			return false;
		}
		for (int32 Index = 3; Index < Value.Len(); ++Index)
		{
			if (!FChar::IsHexDigit(Value[Index]))
			{
				return false;
			}
		}
		return true;
	}
	bool ReadRequiredString(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError)
	{
		if (!Object.IsValid() ||
			!Object->TryGetStringField(Field, OutValue) ||
			OutValue.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Authoring Surface requires non-empty '%s'."), Field);
			return false;
		}
		return true;
	}
	bool ReadRequiredId(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError)
	{
		if (!ReadRequiredString(Object, Field, OutValue, OutError) || !IsSemanticId(OutValue))
		{
			OutError = FString::Printf(TEXT("Authoring Surface field '%s' is not a semantic ID."), Field);
			return false;
		}
		return true;
	}
	bool ReadOptionalId(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError)
	{
		OutValue.Reset();
		if (!Object->HasField(Field) || Object->HasTypedField<EJson::Null>(Field))
		{
			return true;
		}
		return ReadRequiredId(Object, Field, OutValue, OutError);
	}
	bool ReadOptionalString(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError)
	{
		OutValue.Reset();
		if (!Object->HasField(Field) || Object->HasTypedField<EJson::Null>(Field))
		{
			return true;
		}
		if (!Object->TryGetStringField(Field, OutValue) || OutValue.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Authoring Surface optional field '%s' must be a non-empty string."), Field);
			return false;
		}
		return true;
	}
	bool ReadDeclarationOwners(
		const TSharedPtr<FJsonObject>& Root,
		TArray<FFinareAuthoringDeclarationOwner>& OutOwners,
		FString& OutError)
	{
		OutOwners.Reset();
		if (!Root->HasField(TEXT("declarationOwners")))
		{
			return true;
		}

		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Root->TryGetArrayField(TEXT("declarationOwners"), Values) || Values == nullptr)
		{
			OutError = TEXT("Authoring Surface declarationOwners must be an array.");
			return false;
		}
		TSet<FString> DeclarationIds;
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			const TSharedPtr<FJsonObject> Object = Value.IsValid() ? Value->AsObject() : nullptr;
			FFinareAuthoringDeclarationOwner Owner;
			if (!ReadRequiredId(Object, TEXT("declarationId"), Owner.DeclarationId, OutError) ||
				!ReadRequiredId(Object, TEXT("ownerAssetId"), Owner.OwnerAssetId, OutError) ||
				DeclarationIds.Contains(Owner.DeclarationId))
			{
				if (OutError.IsEmpty())
				{
					OutError = TEXT("Authoring Surface declarationOwners contains a duplicate declaration.");
				}
				return false;
			}
			DeclarationIds.Add(Owner.DeclarationId);
			OutOwners.Add(MoveTemp(Owner));
		}
		return true;
	}
	bool CompareRawProjectionWithoutField(
		const TSharedPtr<FJsonObject>& Left,
		const TSharedPtr<FJsonObject>& Right,
		const TCHAR* IgnoredField)
	{
		if (!Left.IsValid() || !Right.IsValid())
		{
			return false;
		}
		const TSharedPtr<FJsonObject> LeftCopy = MakeShared<FJsonObject>(*Left);
		const TSharedPtr<FJsonObject> RightCopy = MakeShared<FJsonObject>(*Right);
		LeftCopy->RemoveField(IgnoredField);
		RightCopy->RemoveField(IgnoredField);
		const FJsonValueObject LeftValue(LeftCopy);
		const FJsonValueObject RightValue(RightCopy);
		return FJsonValue::CompareEqual(LeftValue, RightValue);
	}
	bool ReadSpan(
		const TSharedPtr<FJsonObject>& Owner,
		FFinareAuthoringSpan& OutSpan,
		FString& OutError)
	{
		const TSharedPtr<FJsonObject>* SpanObject = nullptr;
		if (!Owner.IsValid() ||
			!Owner->TryGetObjectField(TEXT("span"), SpanObject) ||
			SpanObject == nullptr ||
			!ReadRequiredString(*SpanObject, TEXT("filePath"), OutSpan.FilePath, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Authoring Surface item requires a source span.");
			}
			return false;
		}

		const TSharedPtr<FJsonObject>* Start = nullptr;
		const TSharedPtr<FJsonObject>* End = nullptr;
		double StartLine = 0;
		double StartColumn = 0;
		double EndLine = 0;
		double EndColumn = 0;
		if (!(*SpanObject)->TryGetObjectField(TEXT("start"), Start) || Start == nullptr ||
			!(*SpanObject)->TryGetObjectField(TEXT("end"), End) || End == nullptr ||
			!(*Start)->TryGetNumberField(TEXT("line"), StartLine) ||
			!(*Start)->TryGetNumberField(TEXT("column"), StartColumn) ||
			!(*End)->TryGetNumberField(TEXT("line"), EndLine) ||
			!(*End)->TryGetNumberField(TEXT("column"), EndColumn))
		{
			OutError = TEXT("Authoring Surface span requires numeric start/end positions.");
			return false;
		}

		OutSpan.StartLine = static_cast<int32>(StartLine);
		OutSpan.StartColumn = static_cast<int32>(StartColumn);
		OutSpan.EndLine = static_cast<int32>(EndLine);
		OutSpan.EndColumn = static_cast<int32>(EndColumn);
		if (StartLine != OutSpan.StartLine || StartColumn != OutSpan.StartColumn ||
			EndLine != OutSpan.EndLine || EndColumn != OutSpan.EndColumn || !OutSpan.IsValid())
		{
			OutError = TEXT("Authoring Surface contains an invalid source span.");
			return false;
		}
		return true;
	}
	bool ReadIdArray(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		TArray<FString>& OutIds,
		FString& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Object->TryGetArrayField(Field, Values) || Values == nullptr)
		{
			OutError = FString::Printf(TEXT("Authoring Surface requires '%s' array."), Field);
			return false;
		}

		TSet<FString> Seen;
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			FString Id;
			if (!Value.IsValid() || !Value->TryGetString(Id) ||
				!IsSemanticId(Id) || Seen.Contains(Id))
			{
				OutError = FString::Printf(TEXT("Authoring Surface '%s' contains invalid or duplicate IDs."), Field);
				return false;
			}
			Seen.Add(Id);
			OutIds.Add(MoveTemp(Id));
		}
		return true;
	}
	bool JsonScalarToString(
		const TSharedPtr<FJsonValue>& Value,
		FString& OutValue,
		FString& OutError)
	{
		if (!Value.IsValid())
		{
			OutError = TEXT("Authoring Surface state is missing its defaultValue JSON field.");
			return false;
		}
		if (Value->IsNull())
		{
			OutValue = TEXT("null");
			return true;
		}

		// UE's JSON serializer only accepts an object/array as a root value.  Wrap
		// the scalar in a one-element array so numbers, booleans, strings, and
		// nested values retain their actual JSON representation instead of being
		// silently turned into null when authoring metadata is read.
		TArray<TSharedPtr<FJsonValue>> Container;
		Container.Add(Value);
		FString Json;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
		if (!FJsonSerializer::Serialize(Container, Writer) ||
			!Json.StartsWith(TEXT("[")) ||
			!Json.EndsWith(TEXT("]")))
		{
			OutError = TEXT("Authoring Surface could not serialize a JSON scalar default value.");
			return false;
		}

		OutValue = Json.Mid(1, Json.Len() - 2);
		return true;
	}
	bool ReadState(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringState& OutState,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutState.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("name"), OutState.Name, OutError) ||
			!ReadRequiredString(Object, TEXT("typeDisplayName"), OutState.TypeDisplayName, OutError) ||
			!ReadRequiredString(Object, TEXT("typeMetadataName"), OutState.TypeMetadataName, OutError) ||
			!ReadRequiredString(Object, TEXT("typeKind"), OutState.TypeKind, OutError) ||
			!ReadSpan(Object, OutState.Span, OutError))
		{
			return false;
		}

		if (!Object->HasField(TEXT("defaultValue")) ||
			!JsonScalarToString(Object->TryGetField(TEXT("defaultValue")), OutState.DefaultValue, OutError))
		{
			return false;
		}
		const TSharedPtr<FJsonObject>* Exposure = nullptr;
		if (!Object->TryGetObjectField(TEXT("exposure"), Exposure) || Exposure == nullptr)
		{
			OutError = FString::Printf(TEXT("State '%s' requires exposure metadata."), *OutState.Name);
			return false;
		}
		(*Exposure)->TryGetBoolField(TEXT("instanceEditable"), OutState.Exposure.bInstanceEditable);
		(*Exposure)->TryGetBoolField(TEXT("saveGame"), OutState.Exposure.bSaveGame);
		(*Exposure)->TryGetBoolField(TEXT("replicated"), OutState.Exposure.bReplicated);
		(*Exposure)->TryGetStringField(TEXT("category"), OutState.Exposure.Category);
		return true;
	}
	bool ReadEdit(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringEdit& OutEdit,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutEdit.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("kind"), OutEdit.Kind, OutError) ||
			!ReadRequiredString(Object, TEXT("label"), OutEdit.Label, OutError) ||
			!ReadRequiredString(Object, TEXT("operation"), OutEdit.Operation, OutError) ||
			!ReadRequiredId(Object, TEXT("targetNodeId"), OutEdit.TargetNodeId, OutError) ||
			!Object->TryGetStringField(TEXT("currentValue"), OutEdit.CurrentValue))
		{
			return false;
		}

		Object->TryGetStringField(TEXT("expectedValueText"), OutEdit.ExpectedValueText);
		Object->TryGetStringField(TEXT("expectedOperator"), OutEdit.ExpectedOperator);
		Object->TryGetStringField(TEXT("expectedResultTypeId"), OutEdit.ExpectedResultTypeId);
		Object->TryGetStringField(TEXT("expectedOperandTypeId"), OutEdit.ExpectedOperandTypeId);
		Object->TryGetStringField(TEXT("expectedRightOperandTypeId"), OutEdit.ExpectedRightOperandTypeId);
		const bool bLiteral = OutEdit.Kind == TEXT("literal") &&
			OutEdit.Operation == TEXT("replaceLiteral") && !OutEdit.ExpectedValueText.IsEmpty();
		const bool bOperator = OutEdit.Kind == TEXT("operator") &&
			OutEdit.Operation == TEXT("changeOperator") && !OutEdit.ExpectedOperator.IsEmpty() &&
			IsSemanticId(OutEdit.ExpectedResultTypeId) &&
			IsSemanticId(OutEdit.ExpectedOperandTypeId) &&
			(OutEdit.ExpectedRightOperandTypeId.IsEmpty() ||
				IsSemanticId(OutEdit.ExpectedRightOperandTypeId));
		if (!bLiteral && !bOperator)
		{
			OutError = FString::Printf(TEXT("Edit capability '%s' has an incomplete typed contract."), *OutEdit.Id);
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Options = nullptr;
		if (!Object->TryGetArrayField(TEXT("options"), Options) || Options == nullptr)
		{
			OutError = FString::Printf(TEXT("Edit capability '%s' requires options."), *OutEdit.Id);
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Option : *Options)
		{
			FString Text;
			if (!Option.IsValid() || !Option->TryGetString(Text))
			{
				OutError = FString::Printf(TEXT("Edit capability '%s' has a non-string option."), *OutEdit.Id);
				return false;
			}
			OutEdit.Options.Add(MoveTemp(Text));
		}
		return true;
	}
	bool ReadPort(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringPort& OutPort,
		FString& OutError)
	{
		if (!ReadRequiredString(Object, TEXT("name"), OutPort.Name, OutError) ||
			!ReadRequiredString(Object, TEXT("direction"), OutPort.Direction, OutError) ||
			!ReadRequiredString(Object, TEXT("kind"), OutPort.Kind, OutError) ||
			!ReadOptionalId(Object, TEXT("typeId"), OutPort.TypeId, OutError))
		{
			return false;
		}

		OutPort.TypeDisplayName.Reset();
		if (Object->HasField(TEXT("typeDisplayName")) &&
			!Object->HasTypedField<EJson::Null>(TEXT("typeDisplayName")) &&
			!Object->TryGetStringField(TEXT("typeDisplayName"), OutPort.TypeDisplayName))
		{
			OutError = FString::Printf(TEXT("Port '%s' has an invalid type display name."), *OutPort.Name);
			return false;
		}

		const bool bValidDirection = OutPort.Direction == TEXT("input") ||
			OutPort.Direction == TEXT("output");
		const bool bControl = OutPort.Kind == TEXT("control") && OutPort.TypeId.IsEmpty() &&
			OutPort.TypeDisplayName.IsEmpty();
		const bool bKnownData = OutPort.Kind == TEXT("data") &&
			IsSemanticId(OutPort.TypeId) && !OutPort.TypeDisplayName.IsEmpty();
		const bool bUnknownData = OutPort.Kind == TEXT("data") && OutPort.TypeId.IsEmpty() &&
			OutPort.TypeDisplayName.IsEmpty();
		if (!bValidDirection || (!bControl && !bKnownData && !bUnknownData))
		{
			OutError = FString::Printf(TEXT("Port '%s' has an invalid direction/kind/type contract."), *OutPort.Name);
			return false;
		}
		return true;
	}
	bool ReadEdge(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringEdge& OutEdge,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutEdge.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("kind"), OutEdge.Kind, OutError) ||
			!ReadRequiredId(Object, TEXT("fromNode"), OutEdge.FromNode, OutError) ||
			!ReadRequiredString(Object, TEXT("fromPort"), OutEdge.FromPort, OutError) ||
			!ReadRequiredId(Object, TEXT("toNode"), OutEdge.ToNode, OutError) ||
			!ReadRequiredString(Object, TEXT("toPort"), OutEdge.ToPort, OutError))
		{
			return false;
		}
		if (OutEdge.Kind != TEXT("control") && OutEdge.Kind != TEXT("data"))
		{
			OutError = FString::Printf(TEXT("Edge '%s' has invalid kind '%s'."), *OutEdge.Id, *OutEdge.Kind);
			return false;
		}
		return true;
	}
	bool ReadAction(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringAction& OutAction,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutAction.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("graphKind"), OutAction.GraphKind, OutError) ||
			!ReadRequiredString(Object, TEXT("category"), OutAction.Category, OutError) ||
			!ReadRequiredString(Object, TEXT("title"), OutAction.Title, OutError) ||
			!Object->TryGetStringField(TEXT("summary"), OutAction.Summary) ||
			!ReadSpan(Object, OutAction.Span, OutError) ||
			!ReadRequiredId(Object, TEXT("regionId"), OutAction.RegionId, OutError) ||
			!ReadOptionalId(Object, TEXT("debugTargetId"), OutAction.DebugTargetId, OutError) ||
			!ReadIdArray(Object, TEXT("declarationReferenceIds"), OutAction.DeclarationReferenceIds, OutError))
		{
			return false;
		}

		const TSharedPtr<FJsonObject>* Properties = nullptr;
		if (!Object->TryGetObjectField(TEXT("properties"), Properties) ||
			Properties == nullptr || !Properties->IsValid())
		{
			OutError = FString::Printf(TEXT("Action '%s' requires properties."), *OutAction.Id);
			return false;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Property : (*Properties)->Values)
		{
			if (Property.Key.IsEmpty() || !Property.Value.IsValid() ||
				Property.Value->Type != EJson::String)
			{
				OutError = FString::Printf(
					TEXT("Action '%s' has an invalid property '%s'."),
					*OutAction.Id,
					*Property.Key);
				return false;
			}
			OutAction.Properties.Add(Property.Key, Property.Value->AsString());
		}

		const TArray<TSharedPtr<FJsonValue>>* Edits = nullptr;
		if (!Object->TryGetArrayField(TEXT("editCapabilities"), Edits) || Edits == nullptr)
		{
			OutError = FString::Printf(TEXT("Action '%s' requires editCapabilities."), *OutAction.Id);
			return false;
		}
		TSet<FString> EditIds;
		for (const TSharedPtr<FJsonValue>& Value : *Edits)
		{
			FFinareAuthoringEdit Edit;
			if (!Value.IsValid() || !ReadEdit(Value->AsObject(), Edit, OutError) || EditIds.Contains(Edit.Id))
			{
				return false;
			}
			EditIds.Add(Edit.Id);
			OutAction.EditCapabilities.Add(MoveTemp(Edit));
		}

		const TArray<TSharedPtr<FJsonValue>>* Ports = nullptr;
		if (!Object->TryGetArrayField(TEXT("ports"), Ports) || Ports == nullptr)
		{
			OutError = FString::Printf(TEXT("Action '%s' requires ports."), *OutAction.Id);
			return false;
		}
		TSet<FString> PortKeys;
		for (const TSharedPtr<FJsonValue>& Value : *Ports)
		{
			FFinareAuthoringPort Port;
			if (!Value.IsValid() || !ReadPort(Value->AsObject(), Port, OutError))
			{
				return false;
			}
			const FString Key = Port.Direction + TEXT(":") + Port.Name;
			if (PortKeys.Contains(Key))
			{
				OutError = FString::Printf(TEXT("Action '%s' has duplicate port '%s'."), *OutAction.Id, *Key);
				return false;
			}
			PortKeys.Add(Key);
			OutAction.Ports.Add(MoveTemp(Port));
		}
		return true;
	}
	bool ReadRegion(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringRegion& OutRegion,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutRegion.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("kind"), OutRegion.Kind, OutError) ||
			!ReadOptionalId(Object, TEXT("parentRegionId"), OutRegion.ParentRegionId, OutError) ||
			!ReadRequiredId(Object, TEXT("sourceNodeId"), OutRegion.SourceNodeId, OutError) ||
			!ReadSpan(Object, OutRegion.Span, OutError) ||
			!Object->TryGetBoolField(TEXT("isImplicit"), OutRegion.bImplicit) ||
			!ReadOptionalId(Object, TEXT("anchorActionId"), OutRegion.AnchorActionId, OutError) ||
			!ReadIdArray(Object, TEXT("directStatementIds"), OutRegion.DirectStatementIds, OutError) ||
			!ReadIdArray(Object, TEXT("directActionIds"), OutRegion.DirectActionIds, OutError) ||
			!ReadIdArray(Object, TEXT("childRegionIds"), OutRegion.ChildRegionIds, OutError))
		{
			return false;
		}
		return true;
	}
	bool ValidateFunction(
		const FFinareAuthoringFunction& Function,
		FString& OutError)
	{
		TMap<FString, const FFinareAuthoringRegion*> Regions;
		TMap<FString, const FFinareAuthoringAction*> Actions;
		TMap<FString, const FFinareAuthoringPort*> InputPorts;
		TMap<FString, const FFinareAuthoringPort*> OutputPorts;
		for (const FFinareAuthoringRegion& Region : Function.Regions)
		{
			if (Regions.Contains(Region.Id))
			{
				OutError = FString::Printf(
					TEXT("Function '%s' has duplicate region '%s'."), *Function.Name, *Region.Id);
				return false;
			}
			Regions.Add(Region.Id, &Region);
		}
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			if (Actions.Contains(Action.Id))
			{
				OutError = FString::Printf(
					TEXT("Function '%s' has duplicate action '%s'."), *Function.Name, *Action.Id);
				return false;
			}
			Actions.Add(Action.Id, &Action);
			for (const FFinareAuthoringPort& Port : Action.Ports)
			{
				const FString Key = Action.Id + TEXT("|") + Port.Name;
				TMap<FString, const FFinareAuthoringPort*>& Ports =
					Port.IsInput() ? InputPorts : OutputPorts;
				if (Ports.Contains(Key))
				{
					OutError = FString::Printf(TEXT("Action '%s' has ambiguous port '%s'."), *Action.Id, *Port.Name);
					return false;
				}
				Ports.Add(Key, &Port);
			}
		}

		const FFinareAuthoringRegion* const* Root = Regions.Find(Function.RootRegionId);
		if (Root == nullptr || !(*Root)->ParentRegionId.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Function '%s' has no valid root region."), *Function.Name);
			return false;
		}

		TSet<FString> OwnedActions;
		TSet<FString> OwnedChildren;
		for (const FFinareAuthoringRegion& Region : Function.Regions)
		{
			if (Region.Id != Function.RootRegionId && !Regions.Contains(Region.ParentRegionId))
			{
				OutError = FString::Printf(TEXT("Region '%s' has no parent."), *Region.Id);
				return false;
			}
			for (const FString& ActionId : Region.DirectActionIds)
			{
				const FFinareAuthoringAction* const* Action = Actions.Find(ActionId);
				if (Action == nullptr || (*Action)->RegionId != Region.Id || OwnedActions.Contains(ActionId))
				{
					OutError = FString::Printf(TEXT("Region '%s' has invalid action ownership."), *Region.Id);
					return false;
				}
				OwnedActions.Add(ActionId);
			}
			TSet<FString> RegionStatements;
			for (const FString& StatementId : Region.DirectStatementIds)
			{
				if (!Actions.Contains(StatementId) || RegionStatements.Contains(StatementId))
				{
					OutError = FString::Printf(TEXT("Region '%s' has invalid statement order."), *Region.Id);
					return false;
				}
				RegionStatements.Add(StatementId);
			}
			for (const FString& ChildId : Region.ChildRegionIds)
			{
				const FFinareAuthoringRegion* const* Child = Regions.Find(ChildId);
				if (Child == nullptr || (*Child)->ParentRegionId != Region.Id || OwnedChildren.Contains(ChildId))
				{
					OutError = FString::Printf(TEXT("Region '%s' has invalid child ownership."), *Region.Id);
					return false;
				}
				OwnedChildren.Add(ChildId);
			}
		}
		if (OwnedActions.Num() != Actions.Num() || OwnedChildren.Num() != Regions.Num() - 1)
		{
			OutError = FString::Printf(TEXT("Function '%s' contains orphaned actions or regions."), *Function.Name);
			return false;
		}

		TSet<FString> EdgeIds;
		TSet<FString> DataInputs;
		for (const FFinareAuthoringEdge& Edge : Function.Edges)
		{
			const FString FromKey = Edge.FromNode + TEXT("|") + Edge.FromPort;
			const FString ToKey = Edge.ToNode + TEXT("|") + Edge.ToPort;
			const FFinareAuthoringPort* const* Output = OutputPorts.Find(FromKey);
			const FFinareAuthoringPort* const* Input = InputPorts.Find(ToKey);
			const bool bControl = Edge.Kind == TEXT("control") && Output != nullptr && Input != nullptr &&
				(*Output)->IsControl() && (*Input)->IsControl();
			const bool bMatchingDataTypes = Output != nullptr && Input != nullptr &&
				(*Output)->TypeId == (*Input)->TypeId &&
				(*Output)->TypeDisplayName == (*Input)->TypeDisplayName;
			const bool bData = Edge.Kind == TEXT("data") && Output != nullptr && Input != nullptr &&
				!(*Output)->IsControl() && !(*Input)->IsControl() && bMatchingDataTypes &&
				!DataInputs.Contains(ToKey);
			if (EdgeIds.Contains(Edge.Id) || (!bControl && !bData))
			{
				OutError = FString::Printf(TEXT("Function '%s' has invalid edge '%s'."), *Function.Name, *Edge.Id);
				return false;
			}
			EdgeIds.Add(Edge.Id);
			if (bData)
			{
				DataInputs.Add(ToKey);
			}
		}
		return true;
	}
	bool ReadFunction(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringFunction& OutFunction,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutFunction.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("name"), OutFunction.Name, OutError) ||
			!ReadRequiredString(Object, TEXT("qualifiedName"), OutFunction.QualifiedName, OutError) ||
			!ReadRequiredString(Object, TEXT("returnTypeMetadataName"), OutFunction.ReturnTypeMetadataName, OutError) ||
			!Object->TryGetBoolField(TEXT("isStatic"), OutFunction.bStatic) ||
			!ReadRequiredId(Object, TEXT("rootRegionId"), OutFunction.RootRegionId, OutError))
		{
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Regions = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Actions = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Edges = nullptr;
		if (!Object->TryGetArrayField(TEXT("parameters"), Parameters) || Parameters == nullptr ||
			!Object->TryGetArrayField(TEXT("regions"), Regions) || Regions == nullptr ||
			!Object->TryGetArrayField(TEXT("actions"), Actions) || Actions == nullptr ||
			!Object->TryGetArrayField(TEXT("edges"), Edges) || Edges == nullptr)
		{
			OutError = FString::Printf(TEXT("Function '%s' has incomplete collections."), *OutFunction.Name);
			return false;
		}

		TSet<FString> ParameterIds;
		TSet<FString> ParameterNames;
		for (const TSharedPtr<FJsonValue>& Value : *Parameters)
		{
			const TSharedPtr<FJsonObject> ParameterObject = Value.IsValid() ? Value->AsObject() : nullptr;
			FFinareAuthoringParameter Parameter;
			if (!ReadRequiredId(ParameterObject, TEXT("id"), Parameter.Id, OutError) ||
				!ReadRequiredString(ParameterObject, TEXT("name"), Parameter.Name, OutError) ||
				!ReadRequiredString(ParameterObject, TEXT("typeMetadataName"), Parameter.TypeMetadataName, OutError) ||
				!ReadOptionalId(ParameterObject, TEXT("typeId"), Parameter.TypeId, OutError) ||
				!ReadOptionalString(ParameterObject, TEXT("typeDisplayName"), Parameter.TypeDisplayName, OutError) ||
				(Parameter.TypeId.IsEmpty() != Parameter.TypeDisplayName.IsEmpty()) ||
				ParameterIds.Contains(Parameter.Id) || ParameterNames.Contains(Parameter.Name))
			{
				return false;
			}
			ParameterIds.Add(Parameter.Id);
			ParameterNames.Add(Parameter.Name);
			OutFunction.Parameters.Add(MoveTemp(Parameter));
		}
		for (const TSharedPtr<FJsonValue>& Value : *Regions)
		{
			FFinareAuthoringRegion Region;
			if (!Value.IsValid() || !ReadRegion(Value->AsObject(), Region, OutError))
			{
				return false;
			}
			OutFunction.Regions.Add(MoveTemp(Region));
		}
		for (const TSharedPtr<FJsonValue>& Value : *Actions)
		{
			FFinareAuthoringAction Action;
			if (!Value.IsValid() || !ReadAction(Value->AsObject(), Action, OutError))
			{
				return false;
			}
			OutFunction.Actions.Add(MoveTemp(Action));
		}
		for (const TSharedPtr<FJsonValue>& Value : *Edges)
		{
			FFinareAuthoringEdge Edge;
			if (!Value.IsValid() || !ReadEdge(Value->AsObject(), Edge, OutError))
			{
				return false;
			}
			OutFunction.Edges.Add(MoveTemp(Edge));
		}
		return ValidateFunction(OutFunction, OutError);
	}
	bool ReadAsset(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringAsset& OutAsset,
		FString& OutError)
	{
		if (!ReadRequiredId(Object, TEXT("id"), OutAsset.Id, OutError) ||
			!ReadRequiredString(Object, TEXT("qualifiedName"), OutAsset.QualifiedName, OutError) ||
			!ReadRequiredString(Object, TEXT("assetPath"), OutAsset.AssetPath, OutError) ||
			!ReadSpan(Object, OutAsset.Span, OutError))
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* States = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
		if (!Object->TryGetArrayField(TEXT("states"), States) || States == nullptr ||
			!Object->TryGetArrayField(TEXT("functions"), Functions) || Functions == nullptr)
		{
			OutError = FString::Printf(TEXT("Asset '%s' has incomplete collections."), *OutAsset.AssetPath);
			return false;
		}

		TSet<FString> StateIds;
		TSet<FString> StateNames;
		for (const TSharedPtr<FJsonValue>& Value : *States)
		{
			FFinareAuthoringState State;
			if (!Value.IsValid() || !ReadState(Value->AsObject(), State, OutError) ||
				StateIds.Contains(State.Id) || StateNames.Contains(State.Name))
			{
				return false;
			}
			StateIds.Add(State.Id);
			StateNames.Add(State.Name);
			OutAsset.States.Add(MoveTemp(State));
		}
		TSet<FString> FunctionIds;
		for (const TSharedPtr<FJsonValue>& Value : *Functions)
		{
			FFinareAuthoringFunction Function;
			if (!Value.IsValid() || !ReadFunction(Value->AsObject(), Function, OutError))
			{
				return false;
			}
			if (FunctionIds.Contains(Function.Id))
			{
				OutError = FString::Printf(
					TEXT("Asset '%s' contains duplicate function '%s'."),
					*OutAsset.AssetPath,
					*Function.Id);
				return false;
			}
			FunctionIds.Add(Function.Id);
			OutAsset.Functions.Add(MoveTemp(Function));
		}
		return true;
	}
}
