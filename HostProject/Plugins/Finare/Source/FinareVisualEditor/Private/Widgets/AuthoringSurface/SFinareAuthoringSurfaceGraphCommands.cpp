#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::HandleControlRewireRequested(
	const UEdGraphPin* OutputPin,
	const UEdGraphPin* InputPin)
{
	if (bPatchRequestPending || OutputPin == nullptr || InputPin == nullptr)
	{
		return;
	}
	const UFinareEdGraphNode* SourceNode =
		Cast<UFinareEdGraphNode>(OutputPin->GetOwningNode());
	const UFinareEdGraphNode* TargetNode =
		Cast<UFinareEdGraphNode>(InputPin->GetOwningNode());
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (SourceNode == nullptr || TargetNode == nullptr || Function == nullptr)
	{
		SetStatus(TEXT("The control endpoints no longer belong to the active Surface."), true);
		return;
	}
	const FFinareAuthoringEdge* ExpectedEdge = Function->Edges.FindByPredicate(
		[TargetNode, InputPin](const FFinareAuthoringEdge& Edge)
		{
			return Edge.Kind == TEXT("control") && Edge.ToNode == TargetNode->SemanticId &&
				Edge.ToPort == InputPin->PinName.ToString();
		});
	if (ExpectedEdge == nullptr)
	{
		SetStatus(TEXT("The target has no unique compiler-owned control edge to transform."), true);
		return;
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildControlEdgeReconnectionPatch(
		Document,
		*Function,
		*ExpectedEdge,
		SourceNode->SemanticId,
		OutputPin->PinName.ToString(),
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return;
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(
			TEXT("Moving %s after %s through structured control flow"),
			*TargetNode->DisplayTitle,
			*SourceNode->DisplayTitle));
}

void SFinareAuthoringSurface::HandleNodeCreateRequested(
	const FString& ActionId,
	const FVector2D& Location)
{
	if (bPatchRequestPending)
	{
		return;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (Function == nullptr)
	{
		SetStatus(TEXT("Select a function before creating a graph node."), true);
		return;
	}

	FString Patch;
	FString Error;
	bool bBuilt = false;
	if (const FFinareReflectedPaletteAction* Reflected =
		ReflectedPaletteActions.Find(ActionId))
	{
		if (Reflected->bEvent)
		{
			const FFinareAuthoringAsset* Asset = Document.Assets.FindByPredicate(
				[Function](const FFinareAuthoringAsset& Candidate)
				{
					return Candidate.Functions.ContainsByPredicate(
						[Function](const FFinareAuthoringFunction& CandidateFunction)
						{
							return CandidateFunction.Id == Function->Id;
						});
				});
			if (Asset == nullptr)
			{
				SetStatus(TEXT("The active function has no owning Script Asset."), true);
				return;
			}
			bBuilt = FFinareAuthoringSurfaceReader::BuildUnrealEventHandlerInsertionPatch(
				Document,
				*Asset,
				Reflected->HandlerName,
				Reflected->SourceTypeName,
				Reflected->EventPath,
				Reflected->EventParameters,
				Patch,
				Error);
			if (!bBuilt)
			{
				SetStatus(MoveTemp(Error), true);
				return;
			}
			PendingNodePaletteActionId = ActionId;
			SubmitAuthoringTransaction(
				MoveTemp(Patch),
				FFinareAuthoringWorkbench::BuildDeclarationPatchUrl(
					ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
				FString::Printf(TEXT("Creating UE Event Entry '%s'"), *Reflected->HandlerName));
			if (!bPatchRequestPending)
			{
				PendingNodePaletteActionId.Reset();
			}
			return;
		}

		const FFinareAuthoringRegion* Block = ResolveActiveBlockRegion(*Function);
		if (Block == nullptr)
		{
			SetStatus(TEXT("Select a statement inside an editable block first."), true);
			return;
		}
		if (Reflected->bInvocation)
		{
			bBuilt = FFinareAuthoringSurfaceReader::BuildMemberInvocationInsertionPatch(
				Document,
				*Function,
				*Block,
				Reflected->Receiver,
				Reflected->MemberName,
				Reflected->ResultTypeName,
				Reflected->ResultTypeId,
				Reflected->Arguments,
				Patch,
				Error);
		}
		else
		{
			bBuilt = FFinareAuthoringSurfaceReader::BuildMemberAccessInsertionPatch(
				Document,
				*Function,
				*Block,
				Reflected->Receiver,
				Reflected->MemberName,
				Reflected->ResultTypeName,
				Reflected->ResultTypeId,
				Patch,
				Error);
		}
	}
	else
	{
		const FFinareAuthoringRegion* Block = ResolveActiveBlockRegion(*Function);
		if (Block == nullptr)
		{
			SetStatus(TEXT("Select a statement inside an editable block first."), true);
			return;
		}
		bBuilt = FFinareAuthoringSurfaceReader::BuildBasicNodeInsertionPatch(
			Document, *Function, *Block, ActionId, Patch, Error);
	}
	if (!bBuilt)
	{
		SetStatus(MoveTemp(Error), true);
		return;
	}
	PendingNodePaletteActionId = ActionId;
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Creating graph node '%s'"), *ActionId));
	if (!bPatchRequestPending)
	{
		PendingNodePaletteActionId.Reset();
	}
}

void SFinareAuthoringSurface::HandleStatementDeleteRequested(const UEdGraphNode* Node)
{
	if (bPatchRequestPending || Node == nullptr)
	{
		return;
	}
	const UFinareEdGraphNode* ScriptNode = Cast<UFinareEdGraphNode>(Node);
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* Statement = ScriptNode != nullptr && Function != nullptr
		                                          ? Function->FindAction(ScriptNode->SemanticId)
		                                          : nullptr;
	if (Function == nullptr || Statement == nullptr)
	{
		SetStatus(TEXT("The selected node no longer belongs to the active Surface."), true);
		return;
	}
	if (Statement->GraphKind == TEXT("switchCase"))
	{
		HandleDeleteSwitchSection(Statement->Id);
		return;
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildStatementDeletionPatch(
		Document, *Function, *Statement, Patch, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return;
	}
	SubmitSemanticPatch(MoveTemp(Patch), FString::Printf(TEXT("Deleting %s"), *Statement->Title));
}

const FFinareAuthoringAction*
SFinareAuthoringSurface::GetSingleSelectedStatementAction() const
{
	if (!GraphEditor.IsValid())
	{
		return nullptr;
	}
	const FGraphPanelSelectionSet Selection = GraphEditor->GetSelectedNodes();
	if (Selection.Num() != 1)
	{
		return nullptr;
	}

	const UFinareEdGraphNode* SelectedNode = nullptr;
	for (UObject* Selected : Selection)
	{
		SelectedNode = Cast<UFinareEdGraphNode>(Selected);
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* Action =
		SelectedNode != nullptr && SelectedNode->bCanDelete && Function != nullptr
			? Function->FindAction(SelectedNode->SemanticId)
			: nullptr;
	return Action != nullptr &&
	       UE::Finare::AuthoringSurface::Slate::Private::IsStatementCopyCandidate(*Action)
		       ? Action
		       : nullptr;
}

bool SFinareAuthoringSurface::CanCopySelectedStatement() const
{
	if (bPatchRequestPending)
	{
		return false;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const TArray<FString> StatementIds = GetSelectedStatementActionIds();
	const FFinareAuthoringAction* Destination =
		Function != nullptr && !StatementIds.IsEmpty()
			? Function->FindAction(StatementIds[0])
			: nullptr;
	FString IgnoredPatch;
	FString IgnoredError;
	return Function != nullptr && Destination != nullptr &&
		FFinareAuthoringSurfaceReader::BuildStatementRangeDuplicationPatch(
			Document,
			*Function,
			StatementIds,
			*Destination,
			UE::Finare::AuthoringSurface::Slate::Private::SuggestCopiedLocalNames(
				*Function,
				StatementIds),
			IgnoredPatch,
			IgnoredError);
}

void SFinareAuthoringSurface::HandleCopySelectedStatement()
{
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	TArray<FString> StatementIds = GetSelectedStatementActionIds();
	const FFinareAuthoringAction* Destination =
		Function != nullptr && !StatementIds.IsEmpty()
			? Function->FindAction(StatementIds[0])
			: nullptr;
	FString IgnoredPatch;
	FString Error;
	if (Function == nullptr || Destination == nullptr ||
		!FFinareAuthoringSurfaceReader::BuildStatementRangeDuplicationPatch(
			Document,
			*Function,
			StatementIds,
			*Destination,
			UE::Finare::AuthoringSurface::Slate::Private::SuggestCopiedLocalNames(
				*Function,
				StatementIds),
			IgnoredPatch,
			Error))
	{
		SetStatus(
			Error.IsEmpty()
				? TEXT("Select one consecutive range of non-terminal statements to copy.")
				: MoveTemp(Error),
			true);
		return;
	}
	StatementIds.Sort([Function](const FString& Left, const FString& Right)
	{
		const FFinareAuthoringAction* LeftAction = Function->FindAction(Left);
		const FFinareAuthoringAction* RightAction = Function->FindAction(Right);
		if (LeftAction == nullptr || RightAction == nullptr)
		{
			return Left < Right;
		}
		if (LeftAction->Span.StartLine != RightAction->Span.StartLine)
		{
			return LeftAction->Span.StartLine < RightAction->Span.StartLine;
		}
		if (LeftAction->Span.StartColumn != RightAction->Span.StartColumn)
		{
			return LeftAction->Span.StartColumn < RightAction->Span.StartColumn;
		}
		return Left < Right;
	});
	CopiedStatementIds = MoveTemp(StatementIds);
	CopiedStatementFunctionId = ActiveFunctionId;
	SetStatus(
		FString::Printf(
			TEXT("Copied %d semantic statement%s; select any ordinary statement in this function and paste after it."),
			CopiedStatementIds.Num(),
			CopiedStatementIds.Num() == 1 ? TEXT("") : TEXT("s")),
		false);
}

bool SFinareAuthoringSurface::CanPasteStatement() const
{
	if (bPatchRequestPending || CopiedStatementIds.IsEmpty() ||
		CopiedStatementFunctionId != ActiveFunctionId)
	{
		return false;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (Function == nullptr || !GraphEditor.IsValid())
	{
		return false;
	}
	for (const FString& ActionId : CopiedStatementIds)
	{
		const FFinareAuthoringAction* Source = Function->FindAction(ActionId);
		if (Source == nullptr ||
			!UE::Finare::AuthoringSurface::Slate::Private::IsStatementCopyCandidate(*Source))
		{
			return false;
		}
	}
	const int32 SelectionCount = GraphEditor->GetSelectedNodes().Num();
	return SelectionCount == 0 ||
		(SelectionCount == 1 && GetSingleSelectedStatementAction() != nullptr);
}

void SFinareAuthoringSurface::HandlePasteStatement()
{
	if (!CanPasteStatement())
	{
		SetStatus(
			TEXT(
				"Copy a consecutive statement range first, then select zero or one non-terminal destination statement in the same function."),
			true);
		return;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* FallbackDestination = Function != nullptr &&
	                                                    !CopiedStatementIds.IsEmpty()
		                                                    ? Function->FindAction(CopiedStatementIds.Last())
		                                                    : nullptr;
	const FFinareAuthoringAction* SelectedDestination =
		GetSingleSelectedStatementAction();
	const FFinareAuthoringAction* Destination = SelectedDestination != nullptr
		                                            ? SelectedDestination
		                                            : FallbackDestination;
	if (Function == nullptr || Destination == nullptr)
	{
		SetStatus(TEXT("The copied statement range no longer exists in the active Surface."), true);
		return;
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildStatementRangeDuplicationPatch(
		Document,
		*Function,
		CopiedStatementIds,
		*Destination,
		UE::Finare::AuthoringSurface::Slate::Private::SuggestCopiedLocalNames(
			*Function,
			CopiedStatementIds),
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return;
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(
			TEXT("Pasting a semantic copy of %d statement%s"),
			CopiedStatementIds.Num(),
			CopiedStatementIds.Num() == 1 ? TEXT("") : TEXT("s")));
}

void SFinareAuthoringSurface::HandleUndoAuthoringCommand()
{
	HandleUndoAuthoringTransaction();
}

bool SFinareAuthoringSurface::CanUndoAuthoringCommand() const
{
	return !bPatchRequestPending && ActiveAuthoringGroupId.IsEmpty() && bCanUndoAuthoring;
}

void SFinareAuthoringSurface::HandleRedoAuthoringCommand()
{
	HandleRedoAuthoringTransaction();
}

bool SFinareAuthoringSurface::CanRedoAuthoringCommand() const
{
	return !bPatchRequestPending && ActiveAuthoringGroupId.IsEmpty() && bCanRedoAuthoring;
}

TArray<FString> SFinareAuthoringSurface::GetSelectedStatementActionIds() const
{
	TArray<FString> Result;
	if (!GraphEditor.IsValid())
	{
		return Result;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (Function == nullptr)
	{
		return Result;
	}
	for (UObject* Selected : GraphEditor->GetSelectedNodes())
	{
		const UFinareEdGraphNode* Node = Cast<UFinareEdGraphNode>(Selected);
		const FFinareAuthoringAction* Action =
			Node != nullptr && Node->bCanDelete
				? Function->FindAction(Node->SemanticId)
				: nullptr;
		if (Action == nullptr || Action->GraphKind == TEXT("switchCase"))
		{
			Result.Reset();
			return Result;
		}
		Result.Add(Action->Id);
	}
	return Result;
}

bool SFinareAuthoringSurface::CanExtractSelectedStatements() const
{
	if (bPatchRequestPending || !ExtractionNameTextBox.IsValid())
	{
		return false;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const TArray<FString> StatementIds = GetSelectedStatementActionIds();
	FString IgnoredPatch;
	FString IgnoredError;
	return Function != nullptr && !StatementIds.IsEmpty() &&
		FFinareAuthoringSurfaceReader::BuildCallableExtractionPatch(
			Document,
			*Function,
			StatementIds,
			ExtractionNameTextBox->GetText().ToString(),
			IgnoredPatch,
			IgnoredError);
}

FReply SFinareAuthoringSurface::HandleExtractSelectedStatements()
{
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const TArray<FString> StatementIds = GetSelectedStatementActionIds();
	const FString MethodName = ExtractionNameTextBox.IsValid()
		                           ? ExtractionNameTextBox->GetText().ToString()
		                           : FString();
	FString Patch;
	FString Error;
	if (Function == nullptr ||
		!FFinareAuthoringSurfaceReader::BuildCallableExtractionPatch(
			Document,
			*Function,
			StatementIds,
			MethodName,
			Patch,
			Error))
	{
		SetStatus(
			Error.IsEmpty()
				? TEXT("Select one consecutive statement range and enter a valid new method name.")
				: MoveTemp(Error),
			true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(
			TEXT("Extracting %d statement%s into %s"),
			StatementIds.Num(),
			StatementIds.Num() == 1 ? TEXT("") : TEXT("s"),
			*MethodName));
	return FReply::Handled();
}

bool SFinareAuthoringSurface::CanCollapseSelectedStatements() const
{
	if (bPatchRequestPending)
	{
		return false;
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const TArray<FString> StatementIds = GetSelectedStatementActionIds();
	FString IgnoredPatch;
	FString IgnoredError;
	return Function != nullptr && StatementIds.Num() >= 2 &&
		FFinareAuthoringSurfaceReader::BuildStatementCollapsePatch(
			Document,
			*Function,
			StatementIds,
			IgnoredPatch,
			IgnoredError);
}

FReply SFinareAuthoringSurface::HandleCollapseSelectedStatements()
{
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const TArray<FString> StatementIds = GetSelectedStatementActionIds();
	FString Patch;
	FString Error;
	if (Function == nullptr ||
		!FFinareAuthoringSurfaceReader::BuildStatementCollapsePatch(
			Document,
			*Function,
			StatementIds,
			Patch,
			Error))
	{
		SetStatus(
			Error.IsEmpty()
				? TEXT("Select two or more consecutive statement nodes in one block.")
				: MoveTemp(Error),
			true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(MoveTemp(Patch), TEXT("Collapsing statements into a lexical scope"));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleExpandBlockRegion(FString RegionId)
{
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringRegion* Region = Function != nullptr
		                                       ? Function->FindRegion(RegionId)
		                                       : nullptr;
	FString Patch;
	FString Error;
	if (Function == nullptr || Region == nullptr ||
		!FFinareAuthoringSurfaceReader::BuildBlockExpansionPatch(
			Document,
			*Function,
			*Region,
			Patch,
			Error))
	{
		SetStatus(
			Error.IsEmpty() ? TEXT("The selected lexical scope can no longer be expanded.") : MoveTemp(Error),
			true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(MoveTemp(Patch), TEXT("Expanding a lexical scope"));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleAddSwitchSection(
	FString SwitchActionId,
	TSharedPtr<SEditableTextBox> LabelEditor,
	bool bDefault)
{
	if (bPatchRequestPending)
	{
		return FReply::Handled();
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* SwitchStatement = Function != nullptr
		                                                ? Function->FindAction(SwitchActionId)
		                                                : nullptr;
	if (Function == nullptr || SwitchStatement == nullptr)
	{
		SetStatus(TEXT("The selected switch no longer belongs to the active Surface."), true);
		return FReply::Handled();
	}

	const FString LabelText = bDefault
		                          ? FString(TEXT("default"))
		                          : LabelEditor.IsValid()
		                          ? LabelEditor->GetText().ToString()
		                          : FString();
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildSwitchSectionInsertionPatch(
		Document,
		*Function,
		*SwitchStatement,
		LabelText,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Adding switch section '%s'"), *LabelText));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleReplaceSwitchSection(
	FString CaseActionId,
	TSharedPtr<SEditableTextBox> LabelEditor)
{
	if (bPatchRequestPending)
	{
		return FReply::Handled();
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* CaseLabel = Function != nullptr
		                                          ? Function->FindAction(CaseActionId)
		                                          : nullptr;
	if (Function == nullptr || CaseLabel == nullptr || !LabelEditor.IsValid())
	{
		SetStatus(TEXT("The selected case label no longer belongs to the active Surface."), true);
		return FReply::Handled();
	}

	const FString LabelText = LabelEditor->GetText().ToString();
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildSwitchSectionReplacementPatch(
		Document,
		*Function,
		*CaseLabel,
		LabelText,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Replacing switch section label with '%s'"), *LabelText));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleMoveSwitchSection(
	FString CaseActionId,
	int32 Direction)
{
	if (bPatchRequestPending)
	{
		return FReply::Handled();
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* CaseLabel = Function != nullptr
		                                          ? Function->FindAction(CaseActionId)
		                                          : nullptr;
	if (Function == nullptr || CaseLabel == nullptr)
	{
		SetStatus(TEXT("The selected case label no longer belongs to the active Surface."), true);
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildSwitchSectionMovePatch(
		Document,
		*Function,
		*CaseLabel,
		Direction,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		Direction < 0 ? TEXT("Moving switch section up") : TEXT("Moving switch section down"));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleDeleteSwitchSection(FString CaseActionId)
{
	if (bPatchRequestPending)
	{
		return FReply::Handled();
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* CaseLabel = Function != nullptr
		                                          ? Function->FindAction(CaseActionId)
		                                          : nullptr;
	if (Function == nullptr || CaseLabel == nullptr)
	{
		SetStatus(TEXT("The selected case label no longer belongs to the active Surface."), true);
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildSwitchSectionDeletionPatch(
		Document,
		*Function,
		*CaseLabel,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(MoveTemp(Patch), TEXT("Deleting switch section"));
	return FReply::Handled();
}

void SFinareAuthoringSurface::SubmitSemanticPatch(FString Patch, FString Activity)
{
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("A semantic patch is already in flight; wait for it to finish."), true);
		return;
	}

	const FString Url = FFinareAuthoringWorkbench::BuildSemanticPatchUrl(
		ServerUrlTextBox->GetText().ToString());
	SubmitAuthoringTransaction(MoveTemp(Patch), Url, MoveTemp(Activity));
}

void SFinareAuthoringSurface::SubmitDeclarationPatch(FString Patch, FString Activity)
{
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("A declaration patch is already in flight; wait for it to finish."), true);
		return;
	}
	const FString Url = FFinareAuthoringWorkbench::BuildDeclarationPatchUrl(
		ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString());
	SubmitAuthoringTransaction(MoveTemp(Patch), Url, MoveTemp(Activity));
}


#undef LOCTEXT_NAMESPACE
