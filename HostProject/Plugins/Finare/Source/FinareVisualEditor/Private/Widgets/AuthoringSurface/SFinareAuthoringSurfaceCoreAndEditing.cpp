#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::SetViewMode(
	EFinareAuthoringViewMode InViewMode)
{
	ViewMode = InViewMode;
}

FReply SFinareAuthoringSurface::HandleSetViewMode(
	EFinareAuthoringViewMode InViewMode)
{
	SetViewMode(InViewMode);
	if (InViewMode == EFinareAuthoringViewMode::Code &&
		!bHasCanonicalSourceSnapshot && !bPatchRequestPending)
	{
		RequestWorkspaceRefresh();
	}
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRefreshSourceSnapshot()
{
	RequestWorkspaceRefresh(true);
	return FReply::Handled();
}

void SFinareAuthoringSurface::HandleCodeTextChanged(const FText& Text)
{
	if (!bHasCanonicalSourceSnapshot)
	{
		return;
	}
	CodeEditBuffer = Text.ToString();
	bCodeEditDirty = !CodeEditBuffer.Equals(
		WorkbenchSourceText,
		ESearchCase::CaseSensitive);
}

FReply SFinareAuthoringSurface::HandleApplyCodeSource()
{
	if (!bHasCanonicalSourceSnapshot)
	{
		SetStatus(TEXT("There is no canonical C# snapshot to edit."), true);
		return FReply::Handled();
	}
	if (!bCodeEditDirty)
	{
		SetStatus(
			FString::Printf(
				TEXT("C# is already in sync with canonical revision %lld."),
				WorkbenchRevision),
			false);
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringWorkbench::BuildSourceTextPatch(
		WorkbenchSourcePath,
		WorkbenchSourceText,
		CodeEditBuffer,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}

	SubmitAuthoringTransaction(
		MoveTemp(Patch),
		FFinareAuthoringWorkbench::BuildSourceTextUrl(
			ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString()),
		TEXT("Edit C# source"));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRevertCodeSource()
{
	if (!bHasCanonicalSourceSnapshot)
	{
		SetStatus(TEXT("There is no canonical C# snapshot to restore."), true);
		return FReply::Handled();
	}
	CodeEditBuffer = WorkbenchSourceText;
	bCodeEditDirty = false;
	SetStatus(
		FString::Printf(
			TEXT("Restored the C# edit buffer to canonical revision %lld."),
			WorkbenchRevision),
		false);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::OnPreviewKeyDown(
	const FGeometry& MyGeometry,
	const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.IsControlDown() && InKeyEvent.GetKey() == EKeys::S &&
		ViewMode == EFinareAuthoringViewMode::Code)
	{
		return HandleApplyCodeSource();
	}
	if (InKeyEvent.IsControlDown() && InKeyEvent.GetKey() == EKeys::SpaceBar &&
		NodePaletteSearchBox.IsValid())
	{
		FSlateApplication::Get().SetKeyboardFocus(
			NodePaletteSearchBox,
			EFocusCause::SetDirectly);
		NodePaletteSearchBox->SelectAllText();
		return FReply::Handled();
	}
	if (InKeyEvent.GetKey() == EKeys::Escape && NodePaletteSearchBox.IsValid() &&
		NodePaletteSearchBox->HasKeyboardFocus() && !NodePaletteSearchText.IsEmpty())
	{
		NodePaletteSearchBox->SetText(FText::GetEmpty());
		return FReply::Handled();
	}
	const bool bGraphFocused = GraphEditor.IsValid() &&
		(GraphEditor->HasKeyboardFocus() || GraphEditor->HasFocusedDescendants());
	if (bGraphFocused && !InKeyEvent.IsControlDown() && !InKeyEvent.IsAltDown() &&
		!InKeyEvent.IsShiftDown())
	{
		if (InKeyEvent.GetKey() == EKeys::C)
		{
			return HandleAddComment();
		}
		if (InKeyEvent.GetKey() == EKeys::F)
		{
			return GraphEditor->GetSelectedNodes().IsEmpty()
				       ? HandleFocusGraph()
				       : HandleFocusSelection();
		}
		if (InKeyEvent.GetKey() == EKeys::Home)
		{
			return HandleFocusGraph();
		}
	}
	return SCompoundWidget::OnPreviewKeyDown(MyGeometry, InKeyEvent);
}

bool SFinareAuthoringSurface::LoadSurface(const FString& ConfiguredPath)
{
	if (bCodeEditDirty)
	{
		SetStatus(
			TEXT("Revert or apply the unsaved C# edit before loading another Surface."),
			true);
		return false;
	}
	FFinareAuthoringSurfaceDocument Candidate;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::LoadFile(
		ConfiguredPath,
		Candidate,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return false;
	}

	PersistCanvasView(true);
	PersistCurrentLayout(true);
	WorkbenchSourcePath.Reset();
	WorkbenchSourceText.Reset();
	CodeEditBuffer.Reset();
	WorkbenchRevision = 0;
	bHasCanonicalSourceSnapshot = false;
	bCodeEditDirty = false;
	Document = MoveTemp(Candidate);
	LoadedSurfacePath = FFinareAuthoringSurfaceReader::ResolveConfiguredPath(ConfiguredPath);
	LoadedLayoutPath = FFinareGraphLayoutStore::GetLayoutPath(LoadedSurfacePath);
	LoadedSurfaceTimestamp = IFileManager::Get().GetTimeStamp(*LoadedSurfacePath);
	PathTextBox->SetText(FText::FromString(ConfiguredPath));
	RebuildTree();
	SetStatus(
		FString::Printf(
			TEXT("Loaded %s  |  compilation %s"),
			*LoadedSurfacePath,
			*Document.SourceCompilationId),
		false);
	return true;
}

bool SFinareAuthoringSurface::LoadScriptAsset(UFinareAsset* ScriptAsset)
{
	if (!IsValid(ScriptAsset))
	{
		SetStatus(TEXT("The requested Finare Data Asset is unavailable."), true);
		return false;
	}
	const FString SurfacePath = ScriptAsset->ResolveAuthoringSurfacePath();
	if (SurfacePath.IsEmpty())
	{
		SetStatus(
			FString::Printf(
				TEXT("Script Asset '%s' has no AuthoringSurfacePath."),
				*ScriptAsset->GetPathName()),
			true);
		return false;
	}
	if (!LoadSurface(SurfacePath))
	{
		return false;
	}
	LoadedScriptAsset = ScriptAsset;
	const FString ServerUrl = ScriptAsset->ResolveAuthoringServerUrl();
	if (!ServerUrl.IsEmpty())
	{
		ServerUrlTextBox->SetText(FText::FromString(ServerUrl));
	}
	// A project surface contains multiple classes. Opening one Script Asset
	// must not silently focus the first, potentially read-only, class instead.
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		if (Asset.AssetPath == ScriptAsset->DeclarationAssetPath && !Asset.Functions.IsEmpty())
		{
			SelectFunction(Asset.Functions[0].Id);
			break;
		}
	}
	return true;
}

FReply SFinareAuthoringSurface::HandleLoad()
{
	LoadedScriptAsset.Reset();
	LoadSurface(PathTextBox->GetText().ToString());
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleBrowse()
{
	IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
	if (DesktopPlatform == nullptr)
	{
		SetStatus(TEXT("Desktop file dialog is unavailable."), true);
		return FReply::Handled();
	}

	TArray<FString> Files;
	const FString InitialDirectory = LoadedSurfacePath.IsEmpty()
		                                 ? FPaths::ProjectDir()
		                                 : FPaths::GetPath(LoadedSurfacePath);
	if (DesktopPlatform->OpenFileDialog(
		FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr),
		TEXT("Open Finare Authoring Surface"),
		InitialDirectory,
		TEXT(""),
		TEXT("Finare Surface (*.surface.json)|*.surface.json|JSON (*.json)|*.json"),
		EFileDialogFlags::None,
		Files) && !Files.IsEmpty())
	{
		LoadedScriptAsset.Reset();
		LoadSurface(Files[0]);
	}
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleLoadSelectedAsset()
{
	TArray<FAssetData> SelectedAssets;
	FContentBrowserModule& ContentBrowser =
		FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
	ContentBrowser.Get().GetSelectedAssets(SelectedAssets);
	for (const FAssetData& AssetData : SelectedAssets)
	{
		if (UFinareAsset* Asset = Cast<UFinareAsset>(AssetData.GetAsset()))
		{
			LoadScriptAsset(Asset);
			return FReply::Handled();
		}
	}
	SetStatus(TEXT("Select a Finare Data Asset in the Content Browser first."), true);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleLoadInitialSurface()
{
	LoadedScriptAsset.Reset();
	LoadSurface(InitialSurfacePath);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleOpenSource(FFinareAuthoringSpan Span)
{
	const FString Path = ResolveSourcePath(Span.FilePath);
	if (Path.IsEmpty())
	{
		SetStatus(FString::Printf(TEXT("Source file cannot be resolved: '%s'."), *Span.FilePath), true);
		return FReply::Handled();
	}
	FSourceCodeNavigation::OpenSourceFile(Path, FMath::Max(1, Span.StartLine), FMath::Max(1, Span.StartColumn));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleCopyId(FString SemanticId)
{
	FPlatformApplicationMisc::ClipboardCopy(*SemanticId);
	SetStatus(FString::Printf(TEXT("Copied semantic ID %s"), *SemanticId), false);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleCopyPatch(
	FFinareAuthoringEdit Edit,
	TSharedPtr<SEditableTextBox> ValueEditor)
{
	FString Patch;
	FString Error;
	const FString NewValue = ValueEditor.IsValid()
		                         ? ValueEditor->GetText().ToString()
		                         : FString();
	if (!FFinareAuthoringSurfaceReader::BuildSemanticPatch(
		Document,
		Edit,
		NewValue,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	FPlatformApplicationMisc::ClipboardCopy(*Patch);
	SetStatus(FString::Printf(TEXT("Copied semantic-patch v0.28 for %s"), *Edit.TargetNodeId), false);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleApplyPatch(
	FFinareAuthoringEdit Edit,
	TSharedPtr<SEditableTextBox> ValueEditor)
{
	if (bPatchRequestPending)
	{
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	const FString NewValue = ValueEditor.IsValid()
		                         ? ValueEditor->GetText().ToString()
		                         : FString();
	if (!FFinareAuthoringSurfaceReader::BuildSemanticPatch(
		Document,
		Edit,
		NewValue,
		Patch,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}

	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Applying semantic patch to %s"), *Edit.TargetNodeId));
	return FReply::Handled();
}

void SFinareAuthoringSurface::HandleDataRewireRequested(
	const UEdGraphPin* OutputPin,
	const UEdGraphPin* InputPin)
{
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("A semantic patch is already in flight; wait for it to finish."), true);
		return;
	}
	const UFinareEdGraphNode* SourceNode = OutputPin != nullptr
		                                       ? Cast<UFinareEdGraphNode>(OutputPin->GetOwningNode())
		                                       : nullptr;
	const UFinareEdGraphNode* TargetNode = InputPin != nullptr
		                                       ? Cast<UFinareEdGraphNode>(InputPin->GetOwningNode())
		                                       : nullptr;
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (SourceNode == nullptr || TargetNode == nullptr || Function == nullptr)
	{
		SetStatus(TEXT("The active graph endpoints no longer match the loaded Surface."), true);
		return;
	}

	const FString TargetPort = InputPin->PinName.ToString();
	const FFinareAuthoringEdge* ExpectedEdge = nullptr;
	for (const FFinareAuthoringEdge& Edge : Function->Edges)
	{
		if (Edge.Kind == TEXT("data") && Edge.ToNode == TargetNode->SemanticId &&
			Edge.ToPort == TargetPort)
		{
			if (ExpectedEdge != nullptr)
			{
				SetStatus(TEXT("The selected input has multiple compiler-owned data edges."), true);
				return;
			}
			ExpectedEdge = &Edge;
		}
	}
	if (ExpectedEdge == nullptr)
	{
		SetStatus(TEXT("The selected input has no compiler-owned data edge to replace."), true);
		return;
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildDataEdgeReconnectionPatch(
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

	const bool bComputedSharedValue = OutputPin->LinkedTo.Num() > 0 &&
	(SourceNode->NodeKind == TEXT("binary") || SourceNode->NodeKind == TEXT("unary") ||
		SourceNode->NodeKind == TEXT("cast") || SourceNode->NodeKind == TEXT("conditional"));
	if (bComputedSharedValue)
	{
		FString Plan;
		FString PlanError;
		if (FFinareAuthoringSurfaceReader::BuildSharedDataEdgePatchPlan(
			Document,
			*Function,
			*ExpectedEdge,
			SourceNode->SemanticId,
			OutputPin->PinName.ToString(),
			Plan,
			PlanError))
		{
			SubmitAuthoringTransaction(
				MoveTemp(Plan),
				FFinareAuthoringWorkbench::BuildSemanticPatchPlanUrl(
					ServerUrlTextBox->GetText().ToString()),
				FString::Printf(
					TEXT("Sharing %s through an automatic local temporary"),
					*SourceNode->DisplayTitle));
			return;
		}
	}

	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(
			TEXT("Rewiring %s.%s -> %s.%s"),
			*SourceNode->DisplayTitle,
			*OutputPin->PinName.ToString(),
			*TargetNode->DisplayTitle,
			*TargetPort));
}

void SFinareAuthoringSurface::HandleDataDisconnectRequested(
	const UEdGraphPin* OutputPin,
	const UEdGraphPin* InputPin)
{
	if (bPatchRequestPending || OutputPin == nullptr || InputPin == nullptr)
	{
		return;
	}
	const UFinareEdGraphNode* TargetNode =
		Cast<UFinareEdGraphNode>(InputPin->GetOwningNode());
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (TargetNode == nullptr || Function == nullptr)
	{
		SetStatus(TEXT("The selected wire no longer belongs to the active Surface."), true);
		return;
	}
	const FFinareAuthoringEdge* ExpectedEdge = Function->Edges.FindByPredicate(
		[TargetNode, InputPin](const FFinareAuthoringEdge& Edge)
		{
			return Edge.Kind == TEXT("data") && Edge.ToNode == TargetNode->SemanticId &&
				Edge.ToPort == InputPin->PinName.ToString();
		});
	if (ExpectedEdge == nullptr)
	{
		SetStatus(TEXT("The selected data input has no compiler-owned edge."), true);
		return;
	}
	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildDataEdgeDisconnectionPatch(
		Document, *Function, *ExpectedEdge, Patch, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return;
	}
	SubmitSemanticPatch(MoveTemp(Patch), TEXT("Replacing the disconnected input with typed default(...)"));
}

void SFinareAuthoringSurface::HandleRerouteRequested(
	UEdGraphPin* PinA,
	UEdGraphPin* PinB,
	const FVector2D& Location)
{
	if (!AuthoringGraph.IsValid() || PinA == nullptr || PinB == nullptr ||
		!PinA->LinkedTo.Contains(PinB))
	{
		return;
	}
	UEdGraphPin* OutputPin = PinA->Direction == EGPD_Output ? PinA : PinB;
	UEdGraphPin* InputPin = PinA->Direction == EGPD_Input ? PinA : PinB;
	if (OutputPin->Direction != EGPD_Output || InputPin->Direction != EGPD_Input ||
		OutputPin->PinType.PinCategory != InputPin->PinType.PinCategory ||
		OutputPin->PinType.PinSubCategory != InputPin->PinType.PinSubCategory)
	{
		SetStatus(TEXT("A reroute requires one exact typed wire segment."), true);
		return;
	}

	const UFinareEdGraphRerouteNode* OutputReroute =
		Cast<UFinareEdGraphRerouteNode>(OutputPin->GetOwningNode());
	const UFinareEdGraphRerouteNode* InputReroute =
		Cast<UFinareEdGraphRerouteNode>(InputPin->GetOwningNode());
	FString EdgeId = OutputReroute != nullptr
		                 ? OutputReroute->EdgeId
		                 : InputReroute != nullptr
		                 ? InputReroute->EdgeId
		                 : FString();
	if (OutputReroute != nullptr && InputReroute != nullptr &&
		OutputReroute->EdgeId != InputReroute->EdgeId)
	{
		SetStatus(TEXT("The selected route segment no longer belongs to one semantic edge."), true);
		return;
	}
	if (EdgeId.IsEmpty())
	{
		const UFinareEdGraphNode* Source =
			Cast<UFinareEdGraphNode>(OutputPin->GetOwningNode());
		const UFinareEdGraphNode* Target =
			Cast<UFinareEdGraphNode>(InputPin->GetOwningNode());
		const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
		const FFinareAuthoringEdge* Edge =
			Source != nullptr && Target != nullptr && Function != nullptr
				? Function->Edges.FindByPredicate(
					[Source, Target, OutputPin, InputPin](
					const FFinareAuthoringEdge& Candidate)
					{
						return Candidate.FromNode == Source->SemanticId &&
							Candidate.FromPort == OutputPin->PinName.ToString() &&
							Candidate.ToNode == Target->SemanticId &&
							Candidate.ToPort == InputPin->PinName.ToString();
					})
				: nullptr;
		EdgeId = Edge != nullptr ? Edge->Id : FString();
	}
	if (EdgeId.IsEmpty())
	{
		SetStatus(TEXT("The selected segment has no compiler-owned semantic edge identity."), true);
		return;
	}

	int32 InsertIndex = OutputReroute != nullptr ? OutputReroute->PointIndex + 1 : 0;
	if (InputReroute != nullptr)
	{
		InsertIndex = OutputReroute != nullptr
			              ? FMath::Min(InsertIndex, InputReroute->PointIndex)
			              : InputReroute->PointIndex;
	}
	for (UEdGraphNode* Node : AuthoringGraph->Nodes)
	{
		UFinareEdGraphRerouteNode* Existing =
			Cast<UFinareEdGraphRerouteNode>(Node);
		if (Existing != nullptr && Existing->EdgeId == EdgeId &&
			Existing->PointIndex >= InsertIndex)
		{
			++Existing->PointIndex;
		}
	}

	UFinareEdGraphRerouteNode* Reroute =
		NewObject<UFinareEdGraphRerouteNode>(
			AuthoringGraph.Get(), NAME_None, RF_Transient);
	Reroute->CreateNewGuid();
	Reroute->EdgeId = EdgeId;
	Reroute->PointIndex = InsertIndex;
	Reroute->RoutedPinCategory = OutputPin->PinType.PinCategory;
	Reroute->RoutedPinSubCategory = OutputPin->PinType.PinSubCategory;
	Reroute->NodePosX = FMath::RoundToInt(Location.X);
	Reroute->NodePosY = FMath::RoundToInt(Location.Y);
	Reroute->AllocateDefaultPins();
	AuthoringGraph->AddNode(Reroute, true, false);

	OutputPin->BreakLinkTo(InputPin);
	OutputPin->MakeLinkTo(Reroute->FindPinChecked(TEXT("in"), EGPD_Input), false);
	Reroute->FindPinChecked(TEXT("out"), EGPD_Output)->MakeLinkTo(InputPin, false);
	AuthoringGraph->NotifyGraphChanged();
	GraphEditor->NotifyGraphChanged();
	PersistCurrentLayout(false);
	SetStatus(TEXT("Added a .usgraph-only reroute. Double-click any wire segment to add another."), false);
}

FReply SFinareAuthoringSurface::HandleAddComment()
{
	if (!AuthoringGraph.IsValid() || !GraphEditor.IsValid() || ActiveFunctionId.IsEmpty())
	{
		return FReply::Handled();
	}

	FVector2D Position(GraphEditor->GetPasteLocation2f());
	FVector2D Size(420.0, 220.0);
	FSlateRect SelectionBounds;
	if (GraphEditor->GetBoundsForSelectedNodes(SelectionBounds, 45.0f))
	{
		Position = FVector2D(SelectionBounds.Left, SelectionBounds.Top);
		Size = FVector2D(
			FMath::Max(220.0f, SelectionBounds.Right - SelectionBounds.Left),
			FMath::Max(120.0f, SelectionBounds.Bottom - SelectionBounds.Top));
	}

	UFinareEdGraphCommentNode* Comment =
		NewObject<UFinareEdGraphCommentNode>(
			AuthoringGraph.Get(), NAME_None, RF_Transient);
	Comment->CreateNewGuid();
	Comment->LayoutId = TEXT("comment_") +
		FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower();
	Comment->NodeComment = TEXT("Comment");
	Comment->NodePosX = FMath::RoundToInt(Position.X);
	Comment->NodePosY = FMath::RoundToInt(Position.Y);
	Comment->NodeWidth = FMath::RoundToInt(Size.X);
	Comment->NodeHeight = FMath::RoundToInt(Size.Y);
	Comment->MoveMode = ECommentBoxMode::GroupMovement;
	Comment->CommentColor = FLinearColor(0.10f, 0.24f, 0.42f, 0.35f);
	for (UObject* Selected : GraphEditor->GetSelectedNodes())
	{
		if (Cast<UFinareEdGraphNode>(Selected) != nullptr)
		{
			Comment->AddNodeUnderComment(Selected);
		}
	}
	AuthoringGraph->AddNode(Comment, true, false);
	AuthoringGraph->NotifyGraphChanged();
	GraphEditor->NotifyGraphChanged();
	GraphEditor->ClearSelectionSet();
	GraphEditor->SetNodeSelection(Comment, true);
	GraphEditor->IsNodeTitleVisible(Comment, true);
	PersistCurrentLayout(false);
	SetStatus(TEXT("Added a source-independent comment region to the .usgraph sidecar."), false);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleApplyDataInputValue(
	FString TargetActionId,
	FString TargetPort,
	TSharedPtr<SEditableTextBox> ValueEditor)
{
	if (bPatchRequestPending || !ValueEditor.IsValid())
	{
		return FReply::Handled();
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringEdge* ExpectedEdge = Function != nullptr
		                                           ? Function->Edges.FindByPredicate(
			                                           [&TargetActionId, &TargetPort](const FFinareAuthoringEdge& Edge)
			                                           {
				                                           return Edge.Kind == TEXT("data") && Edge.ToNode ==
					                                           TargetActionId &&
					                                           Edge.ToPort == TargetPort;
			                                           })
		                                           : nullptr;
	if (Function == nullptr || ExpectedEdge == nullptr)
	{
		SetStatus(TEXT("The selected input no longer has its compiler-owned data edge."), true);
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	const FString ValueText = ValueEditor->GetText().ToString();
	if (!FFinareAuthoringSurfaceReader::BuildDataInputValuePatch(
		Document, *Function, *ExpectedEdge, ValueText, Patch, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Setting %s.%s = %s"), *TargetActionId, *TargetPort, *ValueText));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleResetDataInputValue(
	FString TargetActionId,
	FString TargetPort)
{
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringEdge* ExpectedEdge =
		!bPatchRequestPending && Function != nullptr
			? Function->Edges.FindByPredicate(
				[&TargetActionId, &TargetPort](const FFinareAuthoringEdge& Edge)
				{
					return Edge.Kind == TEXT("data") && Edge.ToNode == TargetActionId &&
						Edge.ToPort == TargetPort;
				})
			: nullptr;
	if (ExpectedEdge == nullptr)
	{
		SetStatus(TEXT("The selected input no longer has its compiler-owned data edge."), true);
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	if (!FFinareAuthoringSurfaceReader::BuildDataInputValuePatch(
		Document, *Function, *ExpectedEdge, TEXT("default"), Patch, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Resetting %s.%s to its typed default"), *TargetActionId, *TargetPort));
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandlePromoteDataInput(
	FString TargetActionId,
	FString TargetPort,
	TSharedPtr<SEditableTextBox> NameEditor)
{
	if (bPatchRequestPending || !NameEditor.IsValid())
	{
		return FReply::Handled();
	}
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	const FFinareAuthoringEdge* ExpectedEdge = Function != nullptr
		                                           ? Function->Edges.FindByPredicate(
			                                           [&TargetActionId, &TargetPort](const FFinareAuthoringEdge& Edge)
			                                           {
				                                           return Edge.Kind == TEXT("data") && Edge.ToNode ==
					                                           TargetActionId &&
					                                           Edge.ToPort == TargetPort;
			                                           })
		                                           : nullptr;
	if (Function == nullptr || ExpectedEdge == nullptr)
	{
		SetStatus(TEXT("The selected input no longer has its compiler-owned data edge."), true);
		return FReply::Handled();
	}

	FString Patch;
	FString Error;
	const FString LocalName = NameEditor->GetText().ToString();
	if (!FFinareAuthoringSurfaceReader::BuildDataInputPromotionPatch(
		Document, *Function, *ExpectedEdge, LocalName, Patch, Error))
	{
		SetStatus(MoveTemp(Error), true);
		return FReply::Handled();
	}
	SubmitSemanticPatch(
		MoveTemp(Patch),
		FString::Printf(TEXT("Promoting %s.%s to local '%s'"), *TargetActionId, *TargetPort, *LocalName));
	return FReply::Handled();
}


#undef LOCTEXT_NAMESPACE
