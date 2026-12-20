#include "AuthoringSurface/FinareAuthoringSurfaceInternal.h"

bool FFinareAuthoringSurfaceReader::BuildScriptAssetCreationPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FString& TargetSourcePath,
	const FString& Namespace,
	const FString& TypeName,
	const FString& AssetPath,
	bool bIncludeActorLifecycle,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) || TargetSourcePath.IsEmpty() ||
		TypeName.IsEmpty() || AssetPath.IsEmpty())
	{
		OutError = TEXT("A new Script Asset requires a workspace source, type name, and asset path.");
		return false;
	}
	const TSharedRef<FJsonObject> Asset = MakeShared<FJsonObject>();
	Asset->SetStringField(TEXT("namespace"), Namespace);
	Asset->SetStringField(TEXT("name"), TypeName);
	Asset->SetStringField(TEXT("assetPath"), AssetPath);
	if (bIncludeActorLifecycle)
	{
		Asset->SetStringField(
			TEXT("baseTypeName"),
			TEXT("global::Finare.Unreal.UnrealActorScript"));
	}
	else
	{
		Asset->SetField(TEXT("baseTypeName"), MakeShared<FJsonValueNull>());
	}
	Asset->SetBoolField(TEXT("includeActorLifecycle"), bIncludeActorLifecycle);
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("addAsset"));
	Operation->SetStringField(TEXT("targetSourcePath"), TargetSourcePath);
	Operation->SetObjectField(TEXT("asset"), Asset);
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the Script Asset creation patch"));
}

bool FFinareAuthoringSurfaceReader::BuildScriptAssetPathUpdatePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	const FString& AssetPath,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (!IsSemanticId(Asset.Id) || Asset.QualifiedName.IsEmpty() ||
		Asset.AssetPath.IsEmpty() || AssetPath.IsEmpty() || AssetPath == Asset.AssetPath)
	{
		OutError = TEXT("Changing a Script Asset requires a distinct non-empty asset path.");
		return false;
	}
	const TSharedRef<FJsonObject> Expected = MakeShared<FJsonObject>();
	Expected->SetStringField(TEXT("qualifiedName"), Asset.QualifiedName);
	Expected->SetStringField(TEXT("assetPath"), Asset.AssetPath);
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("updateAsset"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetObjectField(TEXT("expected"), Expected);
	Operation->SetStringField(TEXT("replacementAssetPath"), AssetPath);
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the Script Asset path patch"));
}

bool FFinareAuthoringSurfaceReader::BuildScriptClassBasePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	const FFinareClassBindingDeclaration& ExpectedClassBinding,
	const FString& ReplacementBaseClassPath,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	FString BindingError;
	if (!ExpectedClassBinding.Validate(BindingError) ||
		(ExpectedClassBinding.Kind != TEXT("Actor") &&
			ExpectedClassBinding.Kind != TEXT("ActorComponent")))
	{
		OutError = BindingError.IsEmpty()
			           ? TEXT("Only Actor and ActorComponent Script Classes may select a native base class.")
			           : BindingError;
		return false;
	}
	if (!IsSemanticId(Asset.Id) || Asset.QualifiedName.IsEmpty() || Asset.AssetPath.IsEmpty())
	{
		OutError = TEXT("Changing a Script Class base requires an exact current Script Asset.");
		return false;
	}
	FFinareClassBindingDeclaration ReplacementClassBinding = ExpectedClassBinding;
	if (ReplacementBaseClassPath.IsEmpty())
	{
		ReplacementClassBinding.BaseClassPath.Reset();
	}
	else
	{
		ReplacementClassBinding.BaseClassPath = ReplacementBaseClassPath;
	}
	if (!ReplacementClassBinding.Validate(BindingError))
	{
		OutError = BindingError;
		return false;
	}
	const bool bExpectedHasBase = ExpectedClassBinding.BaseClassPath.IsSet();
	if ((!bExpectedHasBase && ReplacementBaseClassPath.IsEmpty()) ||
		(bExpectedHasBase && ExpectedClassBinding.BaseClassPath.GetValue() == ReplacementBaseClassPath))
	{
		OutError = TEXT("The Script Class base patch must change the explicit base-class value.");
		return false;
	}

	const TSharedRef<FJsonObject> ExpectedAsset = MakeShared<FJsonObject>();
	ExpectedAsset->SetStringField(TEXT("qualifiedName"), Asset.QualifiedName);
	ExpectedAsset->SetStringField(TEXT("assetPath"), Asset.AssetPath);
	const TSharedRef<FJsonObject> ExpectedBinding = MakeShared<FJsonObject>();
	ExpectedBinding->SetStringField(TEXT("kind"), ExpectedClassBinding.Kind);
	if (ExpectedClassBinding.BaseClassPath.IsSet())
	{
		ExpectedBinding->SetStringField(TEXT("baseClassPath"), ExpectedClassBinding.BaseClassPath.GetValue());
	}
	else
	{
		ExpectedBinding->SetField(TEXT("baseClassPath"), MakeShared<FJsonValueNull>());
	}
	if (ExpectedClassBinding.GeneratedClassPath.IsSet())
	{
		ExpectedBinding->SetStringField(TEXT("generatedClassPath"), ExpectedClassBinding.GeneratedClassPath.GetValue());
	}
	else
	{
		ExpectedBinding->SetField(TEXT("generatedClassPath"), MakeShared<FJsonValueNull>());
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("updateClassBase"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetObjectField(TEXT("expected"), ExpectedAsset);
	Operation->SetObjectField(TEXT("expectedClassBinding"), ExpectedBinding);
	if (ReplacementBaseClassPath.IsEmpty())
	{
		Operation->SetField(TEXT("replacementBaseClassPath"), MakeShared<FJsonValueNull>());
	}
	else
	{
		Operation->SetStringField(TEXT("replacementBaseClassPath"), ReplacementBaseClassPath);
	}
	return SerializeRoot(
		MakeClassBindingDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the Script Class base patch"));
}

bool FFinareAuthoringSurfaceReader::BuildScriptAssetRemovalPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (!IsSemanticId(Asset.Id) || Asset.QualifiedName.IsEmpty() || Asset.AssetPath.IsEmpty())
	{
		OutError = TEXT("Removing a Script Asset requires an exact current asset contract.");
		return false;
	}
	const TSharedRef<FJsonObject> Expected = MakeShared<FJsonObject>();
	Expected->SetStringField(TEXT("qualifiedName"), Asset.QualifiedName);
	Expected->SetStringField(TEXT("assetPath"), Asset.AssetPath);
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("removeAsset"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetObjectField(TEXT("expected"), Expected);
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the Script Asset removal patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStateAdditionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	const FString& Name,
	const FString& TypeName,
	const FString& TypeKind,
	const FString& DefaultValueText,
	const FFinareAuthoringExposure& Exposure,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	TSharedPtr<FJsonObject> State;
	if (!IsSemanticId(Asset.Id) ||
		!MakeStateSpec(Name, TypeName, TypeKind, DefaultValueText, Exposure, State, OutError))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("Adding state requires a current Script Asset.");
		}
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("addState"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetObjectField(TEXT("state"), State.ToSharedRef());
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the state creation patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStateUpdatePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringState& State,
	const FString& Name,
	const FString& TypeName,
	const FString& TypeKind,
	const FString& DefaultValueText,
	const FFinareAuthoringExposure& Exposure,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(State.Id);
	const FFinareAuthoringState* ExpectedState = Owner != nullptr
		                                             ? Owner->States.FindByPredicate(
			                                             [&State](const FFinareAuthoringState& Candidate)
			                                             {
				                                             return Candidate.Id == State.Id;
			                                             })
		                                             : nullptr;
	if (ExpectedState == nullptr)
	{
		OutError = TEXT("The selected state has no unambiguous source owner.");
		return false;
	}
	TSharedPtr<FJsonObject> Expected;
	TSharedPtr<FJsonObject> Replacement;
	if (!IsSemanticId(State.Id) || !MakeStateExpected(*ExpectedState, Expected, OutError) ||
		!MakeStateSpec(
			Name,
			TypeName,
			TypeKind,
			DefaultValueText,
			Exposure,
			Replacement,
			OutError))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("Updating state requires an exact current state.");
		}
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("updateState"));
	Operation->SetStringField(TEXT("targetStateId"), State.Id);
	Operation->SetObjectField(TEXT("expected"), Expected.ToSharedRef());
	Operation->SetObjectField(TEXT("replacement"), Replacement.ToSharedRef());
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the state update patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStateRemovalPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringState& State,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(State.Id);
	const FFinareAuthoringState* ExpectedState = Owner != nullptr
		                                             ? Owner->States.FindByPredicate(
			                                             [&State](const FFinareAuthoringState& Candidate)
			                                             {
				                                             return Candidate.Id == State.Id;
			                                             })
		                                             : nullptr;
	if (ExpectedState == nullptr)
	{
		OutError = TEXT("The selected state has no unambiguous source owner.");
		return false;
	}
	TSharedPtr<FJsonObject> Expected;
	if (!IsSemanticId(State.Id) || !MakeStateExpected(*ExpectedState, Expected, OutError))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("Removing state requires an exact current state.");
		}
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("removeState"));
	Operation->SetStringField(TEXT("targetStateId"), State.Id);
	Operation->SetObjectField(TEXT("expected"), Expected.ToSharedRef());
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the state removal patch"));
}

bool FFinareAuthoringSurfaceReader::BuildFunctionAdditionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	const FString& Name,
	const FString& ReturnTypeName,
	bool bStatic,
	const TArray<FFinareAuthoringParameter>& Parameters,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (!IsSemanticId(Asset.Id) || Name.IsEmpty() || ReturnTypeName.IsEmpty() ||
		Parameters.ContainsByPredicate([](const FFinareAuthoringParameter& Parameter)
		{
			return Parameter.Name.IsEmpty() || Parameter.TypeMetadataName.IsEmpty();
		}))
	{
		OutError = TEXT("Adding a function requires an asset, name, scalar return, and typed parameters.");
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("addFunction"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetObjectField(
		TEXT("function"),
		MakeFunctionSpec(Name, ReturnTypeName, bStatic, Parameters));
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the function creation patch"));
}

bool FFinareAuthoringSurfaceReader::BuildFunctionUpdatePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FString& Name,
	const FString& ReturnTypeName,
	bool bStatic,
	const TArray<FFinareAuthoringParameter>& Parameters,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(Function.Id);
	const FFinareAuthoringFunction* ExpectedFunction = Owner != nullptr
		                                                   ? Owner->Functions.FindByPredicate(
			                                                   [&Function](const FFinareAuthoringFunction& Candidate)
			                                                   {
				                                                   return Candidate.Id == Function.Id;
			                                                   })
		                                                   : nullptr;
	if (ExpectedFunction == nullptr)
	{
		OutError = TEXT("The selected function has no unambiguous source owner.");
		return false;
	}
	if (!IsSemanticId(Function.Id) || Name.IsEmpty() || ReturnTypeName.IsEmpty() ||
		Parameters.Num() != Function.Parameters.Num())
	{
		OutError = TEXT("Updating a function requires an exact function and the same parameter count.");
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("updateFunction"));
	Operation->SetStringField(TEXT("targetFunctionId"), Function.Id);
	Operation->SetObjectField(TEXT("expected"), MakeFunctionExpected(*ExpectedFunction));
	Operation->SetObjectField(
		TEXT("replacement"),
		MakeFunctionSpec(Name, ReturnTypeName, bStatic, Parameters));
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the function update patch"));
}

bool FFinareAuthoringSurfaceReader::BuildFunctionRemovalPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(Function.Id);
	const FFinareAuthoringFunction* ExpectedFunction = Owner != nullptr
		                                                   ? Owner->Functions.FindByPredicate(
			                                                   [&Function](const FFinareAuthoringFunction& Candidate)
			                                                   {
				                                                   return Candidate.Id == Function.Id;
			                                                   })
		                                                   : nullptr;
	if (ExpectedFunction == nullptr)
	{
		OutError = TEXT("The selected function has no unambiguous source owner.");
		return false;
	}
	if (!IsSemanticId(Function.Id))
	{
		OutError = TEXT("Removing a function requires an exact current function.");
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("removeFunction"));
	Operation->SetStringField(TEXT("targetFunctionId"), Function.Id);
	Operation->SetObjectField(TEXT("expected"), MakeFunctionExpected(*ExpectedFunction));
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the function removal patch"));
}

bool FFinareAuthoringSurfaceReader::BuildLifecycleHookAdditionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	const FString& Hook,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (!IsSemanticId(Asset.Id) ||
		(Hook != TEXT("beginPlay") && Hook != TEXT("tick") && Hook != TEXT("endPlay")))
	{
		OutError = TEXT("A lifecycle declaration requires beginPlay, tick, or endPlay.");
		return false;
	}
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("addLifecycleHook"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetStringField(TEXT("hook"), Hook);
	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the lifecycle hook patch"));
}

bool FFinareAuthoringSurfaceReader::BuildUnrealEventHandlerInsertionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringAsset& Asset,
	const FString& HandlerName,
	const FString& SourceTypeName,
	const FString& EventPath,
	const TArray<FFinareAuthoringParameter>& Parameters,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Private;
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (!IsSemanticId(Document.SourceCompilationId) ||
		!IsSemanticId(Document.SemanticConfigurationId) || !IsSemanticId(Asset.Id) ||
		HandlerName.IsEmpty() || SourceTypeName.IsEmpty() ||
		!EventPath.StartsWith(TEXT("/Script/")) || !EventPath.Contains(TEXT(":")) ||
		Parameters.ContainsByPredicate([](const FFinareAuthoringParameter& Parameter)
		{
			return Parameter.Name.IsEmpty() || Parameter.TypeMetadataName.IsEmpty();
		}))
	{
		OutError = TEXT(
			"The UE Event Entry requires an asset, handler, source wrapper, event path, and typed payload.");
		return false;
	}

	const TSharedRef<FJsonObject> Handler = MakeShared<FJsonObject>();
	Handler->SetStringField(TEXT("name"), HandlerName);
	Handler->SetStringField(TEXT("sourceTypeName"), SourceTypeName);
	Handler->SetStringField(TEXT("eventPath"), EventPath);
	Handler->SetStringField(TEXT("source"), TEXT("target"));
	Handler->SetField(TEXT("sourceMember"), MakeShared<FJsonValueNull>());
	TArray<TSharedPtr<FJsonValue>> JsonParameters;
	for (const FFinareAuthoringParameter& Parameter : Parameters)
	{
		const TSharedRef<FJsonObject> JsonParameter = MakeShared<FJsonObject>();
		JsonParameter->SetStringField(TEXT("name"), Parameter.Name);
		JsonParameter->SetStringField(TEXT("typeName"), Parameter.TypeMetadataName);
		JsonParameters.Add(MakeShared<FJsonValueObject>(JsonParameter));
	}
	Handler->SetArrayField(TEXT("parameters"), MoveTemp(JsonParameters));

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("addUnrealEventHandler"));
	Operation->SetStringField(TEXT("targetAssetId"), Asset.Id);
	Operation->SetObjectField(TEXT("handler"), Handler);

	return SerializeRoot(
		MakeDeclarationPatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the Unreal Event Entry declaration patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStatementDeletionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringAction& Statement,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringRegion* Block = FindOwningBlock(Function, Statement.Id);
	if (Block == nullptr || Statement.GraphKind == TEXT("entry"))
	{
		OutError = TEXT("Only a statement owned by an explicit structured block can be deleted.");
		return false;
	}

	FString Previous;
	FString Next;
	GetSiblingPreconditions(Function, *Block, Statement.Id, Previous, Next);
	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("deleteStatement"));
	Operation->SetStringField(TEXT("targetNodeId"), Statement.Id);
	Operation->SetStringField(TEXT("expectedParentBlockId"), Block->SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	return SerializeRoot(MakePatchRoot(Document, Operation), OutPatchJson, OutError,
	                     TEXT("the statement deletion patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStatementDuplicationPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringAction& SourceStatement,
	const FFinareAuthoringAction& DestinationStatement,
	const FString& NewLocalName,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringRegion* SourceBlock =
		FindOwningBlock(Function, SourceStatement.Id);
	const FFinareAuthoringRegion* DestinationBlock =
		FindOwningBlock(Function, DestinationStatement.Id);
	if (SourceBlock == nullptr || DestinationBlock == nullptr ||
		SourceBlock->SourceNodeId != DestinationBlock->SourceNodeId)
	{
		OutError = TEXT("Copy/paste currently requires source and destination statements in the same explicit block.");
		return false;
	}

	const auto IsTerminalOrSynthetic = [](const FFinareAuthoringAction& Action)
	{
		return Action.GraphKind == TEXT("entry") ||
			Action.GraphKind == TEXT("unrealEventEntry") ||
			Action.GraphKind == TEXT("switchCase") ||
			Action.GraphKind == TEXT("return") ||
			Action.GraphKind == TEXT("break") ||
			Action.GraphKind == TEXT("continue");
	};
	if (IsTerminalOrSynthetic(SourceStatement) || IsTerminalOrSynthetic(DestinationStatement))
	{
		OutError = TEXT(
			"Return, break, continue, entry, and switch-label nodes cannot be copied or used as an after-node destination.");
		return false;
	}

	const bool bCopiesLocal = SourceStatement.GraphKind == TEXT("variable");
	if ((bCopiesLocal && NewLocalName.IsEmpty()) || (!bCopiesLocal && !NewLocalName.IsEmpty()))
	{
		OutError = bCopiesLocal
			           ? TEXT("Copying a local declaration requires a unique destination name.")
			           : TEXT("A copied local name is valid only for a variable declaration.");
		return false;
	}

	const FString SourceStatementId = ResolveStatementId(SourceStatement);
	const FString DestinationStatementId = ResolveStatementId(DestinationStatement);
	const TArray<FString> StatementIds = GetStructuralStatementIds(Function, *SourceBlock);
	const int32 SourceIndex = StatementIds.IndexOfByKey(SourceStatementId);
	const int32 DestinationIndex = StatementIds.IndexOfByKey(DestinationStatementId);
	if (SourceIndex == INDEX_NONE || DestinationIndex == INDEX_NONE)
	{
		OutError = TEXT("The compiler-owned statement order no longer contains the copy source or destination.");
		return false;
	}

	FString SourcePrevious;
	FString SourceNext;
	GetStructuralSiblingPreconditions(
		StatementIds,
		SourceStatementId,
		SourcePrevious,
		SourceNext);
	const FString DestinationPrevious = DestinationStatementId;
	const FString DestinationNext = DestinationIndex + 1 < StatementIds.Num()
		                                ? StatementIds[DestinationIndex + 1]
		                                : FString();

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("duplicateStatement"));
	Operation->SetStringField(TEXT("targetNodeId"), SourceStatementId);
	Operation->SetStringField(TEXT("expectedParentBlockId"), SourceBlock->SourceNodeId);
	SetOptionalId(Operation, TEXT("expectedSourcePreviousSiblingId"), SourcePrevious);
	SetOptionalId(Operation, TEXT("expectedSourceNextSiblingId"), SourceNext);
	SetOptionalId(Operation, TEXT("expectedDestinationPreviousSiblingId"), DestinationPrevious);
	SetOptionalId(Operation, TEXT("expectedDestinationNextSiblingId"), DestinationNext);
	if (NewLocalName.IsEmpty())
	{
		Operation->SetField(TEXT("newLocalName"), MakeShared<FJsonValueNull>());
	}
	else
	{
		Operation->SetStringField(TEXT("newLocalName"), NewLocalName);
	}
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the statement duplication patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStatementRangeDuplicationPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const TArray<FString>& SourceStatementActionIds,
	const FFinareAuthoringAction& DestinationStatement,
	const TMap<FString, FString>& NewLocalNamesByActionId,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (SourceStatementActionIds.IsEmpty())
	{
		OutError = TEXT("Copy requires at least one selected statement node.");
		return false;
	}

	const auto IsTerminalOrSynthetic = [](const FFinareAuthoringAction& Action)
	{
		return Action.GraphKind == TEXT("entry") ||
			Action.GraphKind == TEXT("unrealEventEntry") ||
			Action.GraphKind == TEXT("switchCase") ||
			Action.GraphKind == TEXT("return") ||
			Action.GraphKind == TEXT("break") ||
			Action.GraphKind == TEXT("continue");
	};
	if (IsTerminalOrSynthetic(DestinationStatement))
	{
		OutError = TEXT("The paste after-node must be one ordinary non-terminal statement.");
		return false;
	}

	const FFinareAuthoringRegion* SourceBlock = nullptr;
	TArray<const FFinareAuthoringAction*> SourceActions;
	TArray<FString> SourceStatementIds;
	for (const FString& ActionId : SourceStatementActionIds)
	{
		const FFinareAuthoringAction* Action = Function.FindAction(ActionId);
		const FFinareAuthoringRegion* Block = Action != nullptr
			                                      ? FindOwningBlock(Function, Action->Id)
			                                      : nullptr;
		if (Action == nullptr || Block == nullptr || IsTerminalOrSynthetic(*Action) ||
			(SourceBlock != nullptr && SourceBlock->SourceNodeId != Block->SourceNodeId))
		{
			OutError = TEXT("Copy requires ordinary statement nodes from one explicit source block.");
			return false;
		}
		SourceBlock = Block;
		SourceActions.Add(Action);
		SourceStatementIds.AddUnique(ResolveStatementId(*Action));
	}
	if (SourceBlock == nullptr || SourceStatementIds.Num() != SourceStatementActionIds.Num())
	{
		OutError = TEXT("A statement copy range cannot contain the same semantic statement twice.");
		return false;
	}

	const TArray<FString> SourceStructuralIds = GetStructuralStatementIds(Function, *SourceBlock);
	SourceActions.Sort([&SourceStructuralIds](
		const FFinareAuthoringAction& Left,
		const FFinareAuthoringAction& Right)
		{
			return SourceStructuralIds.IndexOfByKey(ResolveStatementId(Left)) <
				SourceStructuralIds.IndexOfByKey(ResolveStatementId(Right));
		});
	SourceStatementIds.Reset(SourceActions.Num());
	for (const FFinareAuthoringAction* Action : SourceActions)
	{
		SourceStatementIds.Add(ResolveStatementId(*Action));
	}
	const int32 FirstIndex = SourceStructuralIds.IndexOfByKey(SourceStatementIds[0]);
	if (FirstIndex == INDEX_NONE ||
		FirstIndex + SourceStatementIds.Num() > SourceStructuralIds.Num())
	{
		OutError = TEXT("The copied statements no longer exist in compiler-owned source order.");
		return false;
	}
	for (int32 Offset = 0; Offset < SourceStatementIds.Num(); ++Offset)
	{
		if (SourceStructuralIds[FirstIndex + Offset] != SourceStatementIds[Offset])
		{
			OutError = TEXT("Copy requires one consecutive range without hidden regions between selections.");
			return false;
		}
	}

	const FFinareAuthoringRegion* DestinationBlock =
		FindOwningBlock(Function, DestinationStatement.Id);
	if (DestinationBlock == nullptr)
	{
		OutError = TEXT("The paste destination is not owned by an explicit structured block.");
		return false;
	}
	const FString DestinationStatementId = ResolveStatementId(DestinationStatement);
	const TArray<FString> DestinationStructuralIds =
		GetStructuralStatementIds(Function, *DestinationBlock);
	const int32 DestinationIndex =
		DestinationStructuralIds.IndexOfByKey(DestinationStatementId);
	if (DestinationIndex == INDEX_NONE)
	{
		OutError = TEXT("The paste destination no longer exists in compiler-owned block order.");
		return false;
	}

	TArray<TSharedPtr<FJsonValue>> JsonStatementIds;
	JsonStatementIds.Reserve(SourceStatementIds.Num());
	for (const FString& StatementId : SourceStatementIds)
	{
		JsonStatementIds.Add(MakeShared<FJsonValueString>(StatementId));
	}
	TArray<TSharedPtr<FJsonValue>> JsonLocalRenames;
	int32 CopiedLocalCount = 0;
	for (const FFinareAuthoringAction* Action : SourceActions)
	{
		if (Action->GraphKind != TEXT("variable"))
		{
			if (NewLocalNamesByActionId.Contains(Action->Id))
			{
				OutError = TEXT("Only copied direct local declarations may carry rename mappings.");
				return false;
			}
			continue;
		}

		++CopiedLocalCount;
		const FString ExpectedName = Action->Properties.FindRef(TEXT("name"));
		const FString* NewName = NewLocalNamesByActionId.Find(Action->Id);
		if (ExpectedName.IsEmpty() || NewName == nullptr || NewName->IsEmpty() ||
			*NewName == ExpectedName)
		{
			OutError = TEXT("Every copied direct local declaration requires one distinct fresh name.");
			return false;
		}
		const TSharedRef<FJsonObject> Rename = MakeShared<FJsonObject>();
		Rename->SetStringField(TEXT("sourceStatementId"), ResolveStatementId(*Action));
		Rename->SetStringField(TEXT("expectedName"), ExpectedName);
		Rename->SetStringField(TEXT("newName"), *NewName);
		JsonLocalRenames.Add(MakeShared<FJsonValueObject>(Rename));
	}
	if (CopiedLocalCount != NewLocalNamesByActionId.Num())
	{
		OutError = TEXT("The copied local rename set no longer matches the selected source range.");
		return false;
	}

	const FString SourcePrevious = FirstIndex > 0
		                               ? SourceStructuralIds[FirstIndex - 1]
		                               : FString();
	const int32 SourceNextIndex = FirstIndex + SourceStatementIds.Num();
	const FString SourceNext = SourceNextIndex < SourceStructuralIds.Num()
		                           ? SourceStructuralIds[SourceNextIndex]
		                           : FString();
	const FString DestinationPrevious = DestinationStatementId;
	const FString DestinationNext = DestinationIndex + 1 < DestinationStructuralIds.Num()
		                                ? DestinationStructuralIds[DestinationIndex + 1]
		                                : FString();

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("duplicateStatements"));
	Operation->SetStringField(TEXT("targetNodeId"), SourceStatementIds[0]);
	Operation->SetStringField(
		TEXT("expectedSourceParentBlockId"), SourceBlock->SourceNodeId);
	Operation->SetArrayField(TEXT("expectedStatementIds"), MoveTemp(JsonStatementIds));
	SetOptionalId(Operation, TEXT("expectedSourcePreviousSiblingId"), SourcePrevious);
	SetOptionalId(Operation, TEXT("expectedSourceNextSiblingId"), SourceNext);
	Operation->SetStringField(
		TEXT("destinationParentBlockId"), DestinationBlock->SourceNodeId);
	SetOptionalId(
		Operation,
		TEXT("expectedDestinationPreviousSiblingId"),
		DestinationPrevious);
	SetOptionalId(
		Operation,
		TEXT("expectedDestinationNextSiblingId"),
		DestinationNext);
	Operation->SetArrayField(TEXT("localRenames"), MoveTemp(JsonLocalRenames));
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the statement-range duplication patch"));
}

bool FFinareAuthoringSurfaceReader::BuildCallableExtractionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const TArray<FString>& StatementActionIds,
	const FString& MethodName,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (StatementActionIds.IsEmpty())
	{
		OutError = TEXT("Extract Function requires at least one selected statement node.");
		return false;
	}

	const FString TrimmedMethodName = MethodName.TrimStartAndEnd();
	const auto IsIdentifierStart = [](const TCHAR Character)
	{
		return Character == TEXT('_') || FChar::IsAlpha(Character);
	};
	const auto IsIdentifierPart = [&IsIdentifierStart](const TCHAR Character)
	{
		return IsIdentifierStart(Character) || FChar::IsDigit(Character);
	};
	if (TrimmedMethodName.IsEmpty() || TrimmedMethodName.Len() > 128 ||
		TrimmedMethodName != MethodName || !IsIdentifierStart(TrimmedMethodName[0]))
	{
		OutError = TEXT("Extract Function requires a non-empty C# method identifier of at most 128 characters.");
		return false;
	}
	for (const TCHAR Character : TrimmedMethodName)
	{
		if (!IsIdentifierPart(Character))
		{
			OutError = TEXT("Extract Function method names may contain only letters, digits, and underscores.");
			return false;
		}
	}

	const auto IsTerminalOrSynthetic = [](const FFinareAuthoringAction& Action)
	{
		return Action.GraphKind == TEXT("entry") ||
			Action.GraphKind == TEXT("unrealEventEntry") ||
			Action.GraphKind == TEXT("switchCase") ||
			Action.GraphKind == TEXT("return") ||
			Action.GraphKind == TEXT("break") ||
			Action.GraphKind == TEXT("continue");
	};
	const FFinareAuthoringRegion* ParentBlock = nullptr;
	TArray<FString> SelectedStatementIds;
	SelectedStatementIds.Reserve(StatementActionIds.Num());
	for (const FString& ActionId : StatementActionIds)
	{
		const FFinareAuthoringAction* Action = Function.FindAction(ActionId);
		const FFinareAuthoringRegion* Block = Action != nullptr
			                                      ? FindOwningBlock(Function, Action->Id)
			                                      : nullptr;
		if (Action == nullptr || Block == nullptr || IsTerminalOrSynthetic(*Action) ||
			(ParentBlock != nullptr && ParentBlock->SourceNodeId != Block->SourceNodeId))
		{
			OutError = TEXT("Extract Function requires ordinary statement nodes from one explicit block.");
			return false;
		}
		ParentBlock = Block;
		SelectedStatementIds.AddUnique(ResolveStatementId(*Action));
	}
	if (ParentBlock == nullptr || SelectedStatementIds.Num() != StatementActionIds.Num())
	{
		OutError = TEXT("An extracted statement range cannot contain the same semantic statement twice.");
		return false;
	}

	const TArray<FString> StructuralIds = GetStructuralStatementIds(Function, *ParentBlock);
	SelectedStatementIds.Sort([&StructuralIds](const FString& Left, const FString& Right)
	{
		return StructuralIds.IndexOfByKey(Left) < StructuralIds.IndexOfByKey(Right);
	});
	const int32 FirstIndex = StructuralIds.IndexOfByKey(SelectedStatementIds[0]);
	if (FirstIndex == INDEX_NONE ||
		FirstIndex + SelectedStatementIds.Num() > StructuralIds.Num())
	{
		OutError = TEXT("The extracted statements no longer exist in compiler-owned block order.");
		return false;
	}
	for (int32 Offset = 0; Offset < SelectedStatementIds.Num(); ++Offset)
	{
		if (StructuralIds[FirstIndex + Offset] != SelectedStatementIds[Offset])
		{
			OutError = TEXT(
				"Extract Function requires one consecutive statement range without hidden regions between nodes.");
			return false;
		}
	}

	TArray<TSharedPtr<FJsonValue>> JsonStatementIds;
	JsonStatementIds.Reserve(SelectedStatementIds.Num());
	for (const FString& StatementId : SelectedStatementIds)
	{
		JsonStatementIds.Add(MakeShared<FJsonValueString>(StatementId));
	}
	const FString Previous = FirstIndex > 0 ? StructuralIds[FirstIndex - 1] : FString();
	const int32 NextIndex = FirstIndex + SelectedStatementIds.Num();
	const FString Next = NextIndex < StructuralIds.Num() ? StructuralIds[NextIndex] : FString();

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("extractCallable"));
	Operation->SetStringField(TEXT("targetNodeId"), SelectedStatementIds[0]);
	Operation->SetStringField(TEXT("expectedContainingMethodId"), Function.Id);
	Operation->SetStringField(TEXT("expectedParentBlockId"), ParentBlock->SourceNodeId);
	Operation->SetArrayField(TEXT("expectedStatementIds"), MoveTemp(JsonStatementIds));
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	Operation->SetStringField(TEXT("methodName"), TrimmedMethodName);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the callable extraction patch"));
}

bool FFinareAuthoringSurfaceReader::BuildStatementCollapsePatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const TArray<FString>& StatementActionIds,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	if (StatementActionIds.Num() < 2)
	{
		OutError = TEXT("Collapse Scope requires at least two selected statement nodes.");
		return false;
	}

	const FFinareAuthoringRegion* ParentBlock = nullptr;
	TArray<FString> SelectedStatementIds;
	for (const FString& ActionId : StatementActionIds)
	{
		const FFinareAuthoringAction* Action = Function.FindAction(ActionId);
		const FFinareAuthoringRegion* Block = Action != nullptr
			                                      ? FindOwningBlock(Function, Action->Id)
			                                      : nullptr;
		if (Action == nullptr || Block == nullptr ||
			(ParentBlock != nullptr && ParentBlock->SourceNodeId != Block->SourceNodeId))
		{
			OutError = TEXT("Collapse Scope requires statement nodes from one explicit block.");
			return false;
		}
		ParentBlock = Block;
		SelectedStatementIds.AddUnique(ResolveStatementId(*Action));
	}
	if (ParentBlock == nullptr || SelectedStatementIds.Num() != StatementActionIds.Num())
	{
		OutError = TEXT("Collapse Scope cannot contain the same semantic statement more than once.");
		return false;
	}

	const TArray<FString> StructuralIds = GetStructuralStatementIds(Function, *ParentBlock);
	SelectedStatementIds.Sort([&StructuralIds](const FString& Left, const FString& Right)
	{
		return StructuralIds.IndexOfByKey(Left) < StructuralIds.IndexOfByKey(Right);
	});
	const int32 FirstIndex = StructuralIds.IndexOfByKey(SelectedStatementIds[0]);
	if (FirstIndex == INDEX_NONE ||
		FirstIndex + SelectedStatementIds.Num() > StructuralIds.Num())
	{
		OutError = TEXT("The selected statements no longer exist in the compiler-owned block order.");
		return false;
	}
	for (int32 Offset = 0; Offset < SelectedStatementIds.Num(); ++Offset)
	{
		if (StructuralIds[FirstIndex + Offset] != SelectedStatementIds[Offset])
		{
			OutError = TEXT(
				"Collapse Scope requires one consecutive statement range without hidden regions between nodes.");
			return false;
		}
	}

	const FString Previous = FirstIndex > 0 ? StructuralIds[FirstIndex - 1] : FString();
	const int32 NextIndex = FirstIndex + SelectedStatementIds.Num();
	const FString Next = NextIndex < StructuralIds.Num() ? StructuralIds[NextIndex] : FString();
	TArray<TSharedPtr<FJsonValue>> JsonStatementIds;
	JsonStatementIds.Reserve(SelectedStatementIds.Num());
	for (const FString& StatementId : SelectedStatementIds)
	{
		JsonStatementIds.Add(MakeShared<FJsonValueString>(StatementId));
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("collapseStatements"));
	Operation->SetStringField(TEXT("targetNodeId"), SelectedStatementIds[0]);
	Operation->SetStringField(TEXT("expectedParentBlockId"), ParentBlock->SourceNodeId);
	Operation->SetArrayField(TEXT("expectedStatementIds"), MoveTemp(JsonStatementIds));
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the statement collapse patch"));
}

bool FFinareAuthoringSurfaceReader::BuildBlockExpansionPatch(
	const FFinareAuthoringSurfaceDocument& Document,
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringRegion& BlockRegion,
	FString& OutPatchJson,
	FString& OutError)
{
	using namespace UE::Finare::AuthoringSurface::Editing::Private;
	const FFinareAuthoringRegion* Parent =
		Function.FindRegion(BlockRegion.ParentRegionId);
	if (BlockRegion.Kind != TEXT("block") || Parent == nullptr ||
		Parent->Kind == TEXT("function") || BlockRegion.SourceNodeId.IsEmpty())
	{
		OutError = TEXT("Only a nested lexical block inside a function body or structured region can be expanded.");
		return false;
	}

	const TArray<FString> ParentStatementIds = GetStructuralStatementIds(Function, *Parent);
	const int32 BlockIndex = ParentStatementIds.IndexOfByKey(BlockRegion.SourceNodeId);
	const TArray<FString> ChildStatementIds = GetStructuralStatementIds(Function, BlockRegion);
	if (BlockIndex == INDEX_NONE || ChildStatementIds.IsEmpty())
	{
		OutError = TEXT("The nested block or its compiler-owned child statement list is unavailable.");
		return false;
	}
	const FString Previous = BlockIndex > 0 ? ParentStatementIds[BlockIndex - 1] : FString();
	const FString Next = BlockIndex + 1 < ParentStatementIds.Num()
		                     ? ParentStatementIds[BlockIndex + 1]
		                     : FString();
	TArray<TSharedPtr<FJsonValue>> JsonChildIds;
	JsonChildIds.Reserve(ChildStatementIds.Num());
	for (const FString& StatementId : ChildStatementIds)
	{
		JsonChildIds.Add(MakeShared<FJsonValueString>(StatementId));
	}

	const TSharedRef<FJsonObject> Operation = MakeShared<FJsonObject>();
	Operation->SetStringField(TEXT("operation"), TEXT("expandBlock"));
	Operation->SetStringField(TEXT("targetNodeId"), BlockRegion.SourceNodeId);
	Operation->SetStringField(TEXT("expectedParentBlockId"), Parent->SourceNodeId);
	Operation->SetArrayField(TEXT("expectedChildStatementIds"), MoveTemp(JsonChildIds));
	SetOptionalId(Operation, TEXT("expectedPreviousSiblingId"), Previous);
	SetOptionalId(Operation, TEXT("expectedNextSiblingId"), Next);
	return SerializeRoot(
		MakePatchRoot(Document, Operation),
		OutPatchJson,
		OutError,
		TEXT("the block expansion patch"));
}

