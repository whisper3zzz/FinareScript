#include "FinareAuthoringSurface.h"
#include "AuthoringSurface/FinareAuthoringSurfaceInternal.h"

bool FFinareAuthoringSpan::IsValid() const
{
	return !FilePath.IsEmpty() && StartLine >= 0 && StartColumn >= 0 &&
		EndLine >= StartLine && EndColumn >= 0;
}

FString FFinareAuthoringSpan::ToDisplayString() const
{
	return FString::Printf(TEXT("%s:%d:%d"), *FilePath, StartLine, StartColumn);
}

const FFinareAuthoringPort* FFinareAuthoringAction::FindPort(
	const FString& PortName,
	const FString& PortDirection) const
{
	return Ports.FindByPredicate([&PortName, &PortDirection](
		const FFinareAuthoringPort& Port)
		{
			return Port.Name == PortName && Port.Direction == PortDirection;
		});
}

const FFinareAuthoringRegion* FFinareAuthoringFunction::FindRegion(
	const FString& RegionId) const
{
	return Regions.FindByPredicate([&RegionId](const FFinareAuthoringRegion& Region)
	{
		return Region.Id == RegionId;
	});
}

const FFinareAuthoringAction* FFinareAuthoringFunction::FindAction(
	const FString& ActionId) const
{
	return Actions.FindByPredicate([&ActionId](const FFinareAuthoringAction& Action)
	{
		return Action.Id == ActionId;
	});
}

const FFinareAuthoringEdge* FFinareAuthoringFunction::FindEdge(
	const FString& EdgeId) const
{
	return Edges.FindByPredicate([&EdgeId](const FFinareAuthoringEdge& Edge)
	{
		return Edge.Id == EdgeId;
	});
}

int32 FFinareAuthoringSurfaceDocument::GetStateCount() const
{
	int32 Count = 0;
	for (const FFinareAuthoringAsset& Asset : Assets)
	{
		Count += Asset.States.Num();
	}
	return Count;
}

const FFinareAuthoringAsset* FFinareAuthoringSurfaceDocument::FindDeclarationOwnerAsset(
	const FString& DeclarationId) const
{
	const FFinareAuthoringDeclarationOwner* ExplicitOwner = DeclarationOwners.FindByPredicate(
		[&DeclarationId](const FFinareAuthoringDeclarationOwner& Owner)
		{
			return Owner.DeclarationId == DeclarationId;
		});
	if (ExplicitOwner != nullptr)
	{
		return Assets.FindByPredicate([ExplicitOwner](const FFinareAuthoringAsset& Asset)
		{
			return Asset.Id == ExplicitOwner->OwnerAssetId;
		});
	}

	const FFinareAuthoringAsset* UniqueOwner = nullptr;
	for (const FFinareAuthoringAsset& Asset : Assets)
	{
		const bool Contains = Asset.States.ContainsByPredicate([&DeclarationId](const FFinareAuthoringState& State)
		{
			return State.Id == DeclarationId;
		}) || Asset.Functions.ContainsByPredicate([&DeclarationId](const FFinareAuthoringFunction& Function)
		{
			return Function.Id == DeclarationId;
		});
		if (Contains)
		{
			if (UniqueOwner != nullptr)
			{
				return nullptr;
			}
			UniqueOwner = &Asset;
		}
	}
	return UniqueOwner;
}

int32 FFinareAuthoringSurfaceDocument::GetFunctionCount() const
{
	int32 Count = 0;
	for (const FFinareAuthoringAsset& Asset : Assets)
	{
		Count += Asset.Functions.Num();
	}
	return Count;
}

int32 FFinareAuthoringSurfaceDocument::GetActionCount() const
{
	int32 Count = 0;
	for (const FFinareAuthoringAsset& Asset : Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			Count += Function.Actions.Num();
		}
	}
	return Count;
}

int32 FFinareAuthoringSurfaceDocument::GetEdgeCount() const
{
	int32 Count = 0;
	for (const FFinareAuthoringAsset& Asset : Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			Count += Function.Edges.Num();
		}
	}
	return Count;
}

bool FFinareAuthoringSurfaceReader::LoadFile(
	const FString& SurfacePath,
	FFinareAuthoringSurfaceDocument& OutDocument,
	FString& OutError)
{
	const FString ResolvedPath = ResolveConfiguredPath(SurfacePath);
	FString Json;
	if (!IFileManager::Get().FileExists(*ResolvedPath) ||
		!FFileHelper::LoadFileToString(Json, *ResolvedPath))
	{
		OutError = FString::Printf(TEXT("Authoring Surface cannot be read: '%s'."), *ResolvedPath);
		return false;
	}
	return ParseJson(Json, OutDocument, OutError);
}

bool FFinareAuthoringSurfaceReader::ParseJson(
	const FString& SurfaceJson,
	FFinareAuthoringSurfaceDocument& OutDocument,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(SurfaceJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutError = FString::Printf(TEXT("Authoring Surface JSON is invalid: %s"), *Reader->GetErrorMessage());
		return false;
	}

	FFinareAuthoringSurfaceDocument Candidate;
	if (!ReadRequiredString(Root, TEXT("schemaVersion"), Candidate.SchemaVersion, OutError) ||
		(Candidate.SchemaVersion != LegacySchemaVersion && Candidate.SchemaVersion != SchemaVersion) ||
		!ReadRequiredId(Root, TEXT("sourceCompilationId"), Candidate.SourceCompilationId, OutError) ||
		!ReadRequiredId(Root, TEXT("semanticConfigurationId"), Candidate.SemanticConfigurationId, OutError) ||
		!ReadDeclarationOwners(Root, Candidate.DeclarationOwners, OutError))
	{
		if (Candidate.SchemaVersion != LegacySchemaVersion && Candidate.SchemaVersion != SchemaVersion)
		{
			OutError = FString::Printf(TEXT("Unsupported Authoring Surface schema '%s'."), *Candidate.SchemaVersion);
		}
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
	if (!Root->TryGetArrayField(TEXT("assets"), Assets) || Assets == nullptr)
	{
		OutError = TEXT("Authoring Surface requires an assets array.");
		return false;
	}

	TSet<FString> AssetIds;
	TSet<FString> AssetPaths;
	TSet<FString> FunctionIds;
	TMap<FString, TArray<TSharedPtr<FJsonObject>>> RawStateProjections;
	TMap<FString, TArray<TSharedPtr<FJsonObject>>> RawFunctionProjections;
	const bool bLegacySchema = Candidate.SchemaVersion == LegacySchemaVersion;
	for (const TSharedPtr<FJsonValue>& Value : *Assets)
	{
		const TSharedPtr<FJsonObject> RawAsset = Value.IsValid() ? Value->AsObject() : nullptr;
		FFinareAuthoringAsset Asset;
		if (!RawAsset.IsValid() || !ReadAsset(RawAsset, Asset, OutError) ||
			AssetIds.Contains(Asset.Id) || AssetPaths.Contains(Asset.AssetPath))
		{
			return false;
		}
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			if (bLegacySchema && FunctionIds.Contains(Function.Id))
			{
				OutError = FString::Printf(TEXT("Duplicate Authoring Surface function '%s'."), *Function.Id);
				return false;
			}
			FunctionIds.Add(Function.Id);
		}
		const TArray<TSharedPtr<FJsonValue>>* RawStates = nullptr;
		if (RawAsset->TryGetArrayField(TEXT("states"), RawStates) && RawStates != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& RawStateValue : *RawStates)
			{
				const TSharedPtr<FJsonObject> RawState = RawStateValue.IsValid()
					                                         ? RawStateValue->AsObject()
					                                         : nullptr;
				FString StateId;
				if (RawState.IsValid() && RawState->TryGetStringField(TEXT("id"), StateId))
				{
					RawStateProjections.FindOrAdd(StateId).Add(RawState);
				}
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* RawFunctions = nullptr;
		if (RawAsset->TryGetArrayField(TEXT("functions"), RawFunctions) && RawFunctions != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& RawFunctionValue : *RawFunctions)
			{
				const TSharedPtr<FJsonObject> RawFunction = RawFunctionValue.IsValid()
					                                            ? RawFunctionValue->AsObject()
					                                            : nullptr;
				FString FunctionId;
				if (RawFunction.IsValid() && RawFunction->TryGetStringField(TEXT("id"), FunctionId))
				{
					RawFunctionProjections.FindOrAdd(FunctionId).Add(RawFunction);
				}
			}
		}
		AssetIds.Add(Asset.Id);
		AssetPaths.Add(Asset.AssetPath);
		Candidate.Assets.Add(MoveTemp(Asset));
	}

	TMap<FString, TArray<int32>> StateProjectionIndices;
	TMap<FString, TArray<int32>> FunctionProjectionIndices;
	for (int32 AssetIndex = 0; AssetIndex < Candidate.Assets.Num(); ++AssetIndex)
	{
		const FFinareAuthoringAsset& Asset = Candidate.Assets[AssetIndex];
		for (const FFinareAuthoringState& State : Asset.States)
		{
			StateProjectionIndices.FindOrAdd(State.Id).Add(AssetIndex);
		}
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			FunctionProjectionIndices.FindOrAdd(Function.Id).Add(AssetIndex);
		}
	}

	for (const TPair<FString, TArray<int32>>& Pair : StateProjectionIndices)
	{
		if (FunctionProjectionIndices.Contains(Pair.Key))
		{
			OutError = FString::Printf(TEXT("Declaration '%s' is both a state and a function."), *Pair.Key);
			return false;
		}
		const TArray<TSharedPtr<FJsonObject>>* RawProjections = RawStateProjections.Find(Pair.Key);
		for (int32 Index = 1; Index < Pair.Value.Num(); ++Index)
		{
			if (RawProjections == nullptr || RawProjections->Num() != Pair.Value.Num() ||
				!CompareRawProjectionWithoutField(
					(*RawProjections)[0],
					(*RawProjections)[Index],
					TEXT("defaultValue")))
			{
				OutError = FString::Printf(TEXT("Shared state '%s' has inconsistent declaration metadata."), *Pair.Key);
				return false;
			}
		}
	}

	for (const TPair<FString, TArray<int32>>& Pair : FunctionProjectionIndices)
	{
		const TArray<TSharedPtr<FJsonObject>>* RawProjections = RawFunctionProjections.Find(Pair.Key);
		for (int32 Index = 1; Index < Pair.Value.Num(); ++Index)
		{
			if (RawProjections == nullptr || RawProjections->Num() != Pair.Value.Num() ||
				!CompareRawProjectionWithoutField(
					(*RawProjections)[0],
					(*RawProjections)[Index],
					TEXT("qualifiedName")))
			{
				OutError = FString::Printf(
					TEXT("Shared function '%s' has inconsistent signature or graph."), *Pair.Key);
				return false;
			}
		}
	}

	TSet<FString> OwnerDeclarationIds;
	for (const FFinareAuthoringDeclarationOwner& Owner : Candidate.DeclarationOwners)
	{
		if (OwnerDeclarationIds.Contains(Owner.DeclarationId))
		{
			OutError = FString::Printf(TEXT("Duplicate declaration owner '%s'."), *Owner.DeclarationId);
			return false;
		}
		OwnerDeclarationIds.Add(Owner.DeclarationId);
		const int32 OwnerAssetIndex = Candidate.Assets.IndexOfByPredicate([&Owner](const FFinareAuthoringAsset& Asset)
		{
			return Asset.Id == Owner.OwnerAssetId;
		});
		const bool bState = StateProjectionIndices.Contains(Owner.DeclarationId);
		const bool bFunction = FunctionProjectionIndices.Contains(Owner.DeclarationId);
		const bool bContains = OwnerAssetIndex != INDEX_NONE &&
		((bState && Candidate.Assets[OwnerAssetIndex].States.ContainsByPredicate(
			[&Owner](const FFinareAuthoringState& State)
			{
				return State.Id == Owner.DeclarationId;
			})) || (bFunction && Candidate.Assets[OwnerAssetIndex].Functions.ContainsByPredicate(
			[&Owner](const FFinareAuthoringFunction& Function)
			{
				return Function.Id == Owner.DeclarationId;
			})));
		if (!bContains)
		{
			OutError = FString::Printf(
				TEXT("Declaration owner '%s' does not contain '%s'."), *Owner.OwnerAssetId, *Owner.DeclarationId);
			return false;
		}
	}

	if (!bLegacySchema)
	{
		for (const TPair<FString, TArray<int32>>& Pair : StateProjectionIndices)
		{
			if (Pair.Value.Num() > 1 && !OwnerDeclarationIds.Contains(Pair.Key))
			{
				OutError = FString::Printf(TEXT("Shared state '%s' requires an explicit source owner."), *Pair.Key);
				return false;
			}
		}
		for (const TPair<FString, TArray<int32>>& Pair : FunctionProjectionIndices)
		{
			if (Pair.Value.Num() > 1 && !OwnerDeclarationIds.Contains(Pair.Key))
			{
				OutError = FString::Printf(TEXT("Shared function '%s' requires an explicit source owner."), *Pair.Key);
				return false;
			}
		}
	}

	OutDocument = MoveTemp(Candidate);
	OutError.Reset();
	return true;
}

bool FFinareAuthoringSurfaceReader::BuildSemanticPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringEdit& Edit,
	const FString& NewValue,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;

	FString TrimmedValue = NewValue;
	TrimmedValue.TrimStartAndEndInline();
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) ||
		!IsSemanticId(Edit.TargetNodeId) || TrimmedValue.IsEmpty())
	{
		OutError = TEXT("A semantic patch requires valid compilation/configuration/target IDs and a new value.");
		return false;
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), Edit.Operation);
	Operation->SetStringField(TEXT("targetNodeId"), Edit.TargetNodeId);
	if (Edit.Kind == TEXT("literal") && Edit.Operation == TEXT("replaceLiteral") &&
		!Edit.ExpectedValueText.IsEmpty())
	{
		Operation->SetStringField(TEXT("expectedValueText"), Edit.ExpectedValueText);
		Operation->SetStringField(TEXT("newValueText"), TrimmedValue);
	}
	else if (Edit.Kind == TEXT("operator") && Edit.Operation == TEXT("changeOperator") &&
		!Edit.ExpectedOperator.IsEmpty() && IsSemanticId(Edit.ExpectedResultTypeId) &&
		IsSemanticId(Edit.ExpectedOperandTypeId))
	{
		Operation->SetStringField(TEXT("expectedOperator"), Edit.ExpectedOperator);
		Operation->SetStringField(TEXT("newOperator"), TrimmedValue);
		Operation->SetStringField(TEXT("expectedResultTypeId"), Edit.ExpectedResultTypeId);
		Operation->SetStringField(TEXT("expectedOperandTypeId"), Edit.ExpectedOperandTypeId);
		if (!Edit.ExpectedRightOperandTypeId.IsEmpty())
		{
			Operation->SetStringField(
				TEXT("expectedRightOperandTypeId"),
				Edit.ExpectedRightOperandTypeId);
		}
	}
	else
	{
		OutError = FString::Printf(TEXT("Edit capability '%s' cannot produce a typed semantic patch."), *Edit.Id);
		return false;
	}

	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.patch/v0.28"));
	Root->SetStringField(TEXT("sourceCompilationId"), Document.SourceCompilationId);
	Root->SetStringField(TEXT("semanticConfigurationId"), Document.SemanticConfigurationId);
	Root->SetArrayField(TEXT("operations"), {MakeShared<FJsonValueObject>(Operation)});

	OutPatchJson.Reset();
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutPatchJson);
	if (!FJsonSerializer::Serialize(Root, Writer))
	{
		OutError = TEXT("Unreal could not serialize the semantic patch.");
		return false;
	}
	OutPatchJson.AppendChar(TEXT('\n'));
	OutError.Reset();
	return true;
}

bool FFinareAuthoringSurfaceReader::BuildDataEdgeReconnectionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringEdge& ExpectedEdge,
	const FString& NewSourceNodeId,
	const FString& NewSourcePort,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;

	const FFinareAuthoringAction* ExpectedSource =
		Function.FindAction(ExpectedEdge.FromNode);
	const FFinareAuthoringAction* NewSource = Function.FindAction(NewSourceNodeId);
	const FFinareAuthoringAction* Target = Function.FindAction(ExpectedEdge.ToNode);
	const FFinareAuthoringPort* ExpectedSourceOutput = ExpectedSource != nullptr
		                                                   ? ExpectedSource->FindPort(
			                                                   ExpectedEdge.FromPort, TEXT("output"))
		                                                   : nullptr;
	const FFinareAuthoringPort* NewSourceOutput = NewSource != nullptr
		                                              ? NewSource->FindPort(NewSourcePort, TEXT("output"))
		                                              : nullptr;
	const FFinareAuthoringPort* TargetInput = Target != nullptr
		                                          ? Target->FindPort(ExpectedEdge.ToPort, TEXT("input"))
		                                          : nullptr;
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) ||
		!IsSemanticId(ExpectedEdge.Id) || !IsSemanticId(ExpectedEdge.FromNode) ||
		!IsSemanticId(ExpectedEdge.ToNode) || !IsSemanticId(NewSourceNodeId) ||
		ExpectedEdge.Kind != TEXT("data") || ExpectedSourceOutput == nullptr ||
		NewSourceOutput == nullptr || TargetInput == nullptr ||
		ExpectedSourceOutput->IsControl() || NewSourceOutput->IsControl() ||
		TargetInput->IsControl() || TargetInput->TypeId.IsEmpty() ||
		ExpectedSourceOutput->TypeId != TargetInput->TypeId ||
		NewSourceOutput->TypeId != TargetInput->TypeId)
	{
		OutError = TEXT("The selected wire is not an exact, typed compiler-owned data edge.");
		return false;
	}
	if (ExpectedEdge.ToNode == NewSourceNodeId ||
		(ExpectedEdge.FromNode == NewSourceNodeId && ExpectedEdge.FromPort == NewSourcePort))
	{
		OutError = TEXT("Choose a distinct data output; self and no-op rewires are not valid.");
		return false;
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("reconnectDataEdge"));
	Operation->SetStringField(TEXT("targetNodeId"), ExpectedEdge.ToNode);
	Operation->SetStringField(TEXT("targetPort"), ExpectedEdge.ToPort);
	Operation->SetStringField(TEXT("expectedEdgeId"), ExpectedEdge.Id);
	Operation->SetStringField(TEXT("expectedSourceNodeId"), ExpectedEdge.FromNode);
	Operation->SetStringField(TEXT("expectedSourcePort"), ExpectedEdge.FromPort);
	Operation->SetStringField(TEXT("newSourceNodeId"), NewSourceNodeId);
	Operation->SetStringField(TEXT("newSourcePort"), NewSourcePort);
	Operation->SetStringField(TEXT("expectedTypeId"), TargetInput->TypeId);

	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.patch/v0.28"));
	Root->SetStringField(TEXT("sourceCompilationId"), Document.SourceCompilationId);
	Root->SetStringField(TEXT("semanticConfigurationId"), Document.SemanticConfigurationId);
	Root->SetArrayField(TEXT("operations"), {MakeShared<FJsonValueObject>(Operation)});

	OutPatchJson.Reset();
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutPatchJson);
	if (!FJsonSerializer::Serialize(Root, Writer))
	{
		OutError = TEXT("Unreal could not serialize the data-edge rewire patch.");
		return false;
	}
	OutPatchJson.AppendChar(TEXT('\n'));
	OutError.Reset();
	return true;
}

FString FFinareAuthoringSurfaceReader::ResolveConfiguredPath(
	const FString& ConfiguredPath)
{
	return FFinareEditorPaths::ResolveConfiguredPath(ConfiguredPath);
}
