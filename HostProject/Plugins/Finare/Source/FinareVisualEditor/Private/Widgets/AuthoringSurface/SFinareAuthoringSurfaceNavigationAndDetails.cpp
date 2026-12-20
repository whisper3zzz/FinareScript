#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

bool SFinareAuthoringSurface::PersistCurrentLayout(bool bOnlyIfChanged)
{
	if (!AuthoringGraph.IsValid() || ActiveFunctionId.IsEmpty() || LoadedLayoutPath.IsEmpty() ||
		AuthoringGraph->Nodes.IsEmpty())
	{
		return true;
	}
	TArray<UEdGraphNode*> Nodes;
	for (UEdGraphNode* Node : AuthoringGraph->Nodes)
	{
		Nodes.Add(Node);
	}
	const FString CurrentFingerprint = BuildCanvasLayoutFingerprint();
	if (bOnlyIfChanged && CurrentFingerprint == PersistedCanvasLayoutFingerprint)
	{
		return true;
	}
	FString Error;
	if (FFinareGraphLayoutStore::SaveFunction(
		LoadedLayoutPath, ActiveFunctionId, Nodes, Error))
	{
		PersistedCanvasLayoutFingerprint = CurrentFingerprint;
		return true;
	}
	else if (!Error.IsEmpty())
	{
		SetStatus(MoveTemp(Error), true);
	}
	return false;
}

FString SFinareAuthoringSurface::BuildCanvasLayoutFingerprint() const
{
	if (!AuthoringGraph.IsValid())
	{
		return FString();
	}
	TArray<FString> Entries;
	for (const UEdGraphNode* Node : AuthoringGraph->Nodes)
	{
		if (const UFinareEdGraphNode* ScriptNode =
			Cast<UFinareEdGraphNode>(Node))
		{
			Entries.Add(FString::Printf(
				TEXT("S|%s|%d|%d"),
				*ScriptNode->SemanticId,
				ScriptNode->NodePosX,
				ScriptNode->NodePosY));
		}
		else if (const UFinareEdGraphCommentNode* Comment =
			Cast<UFinareEdGraphCommentNode>(Node))
		{
			Entries.Add(FString::Printf(
				TEXT("C|%s|%s|%d|%d|%d|%d|%d"),
				*Comment->LayoutId,
				*Comment->NodeComment,
				Comment->NodePosX,
				Comment->NodePosY,
				Comment->NodeWidth,
				Comment->NodeHeight,
				Comment->bLayoutCollapsed ? 1 : 0));
		}
		else if (const UFinareEdGraphRerouteNode* Reroute =
			Cast<UFinareEdGraphRerouteNode>(Node))
		{
			Entries.Add(FString::Printf(
				TEXT("R|%s|%d|%d|%d"),
				*Reroute->EdgeId,
				Reroute->PointIndex,
				Reroute->NodePosX,
				Reroute->NodePosY));
		}
	}
	Entries.Sort();
	return FString::Join(Entries, TEXT("\n"));
}

FString SFinareAuthoringSurface::BuildCanvasViewConfigKey() const
{
	if (LoadedSurfacePath.IsEmpty() || ActiveFunctionId.IsEmpty())
	{
		return FString();
	}
	FString CanonicalPath = LoadedSurfacePath;
	FPaths::NormalizeFilename(CanonicalPath);
	CanonicalPath.ToLowerInline();
	const uint32 Hash = FCrc::StrCrc32(*(CanonicalPath + TEXT("|") + ActiveFunctionId));
	return FString::Printf(TEXT("Viewport_%08x"), Hash);
}

void SFinareAuthoringSurface::PersistCanvasView(bool bOnlyIfChanged)
{
	if (GConfig == nullptr || !GraphEditor.IsValid())
	{
		return;
	}
	const FString Key = BuildCanvasViewConfigKey();
	if (Key.IsEmpty())
	{
		return;
	}

	FVector2f Location = FVector2f::ZeroVector;
	float Zoom = 1.0f;
	GraphEditor->GetViewLocation(Location, Zoom);
	if (!FMath::IsFinite(Location.X) || !FMath::IsFinite(Location.Y) ||
		!FMath::IsFinite(Zoom) || Zoom <= 0.01f)
	{
		return;
	}
	const FString Fingerprint = FString::Printf(
		TEXT("%.9g|%.9g|%.9g"),
		Location.X,
		Location.Y,
		Zoom);
	if (bOnlyIfChanged && Fingerprint == PersistedCanvasViewFingerprint)
	{
		return;
	}
	GConfig->SetString(
		UE::Finare::AuthoringSurface::Slate::Private::CanvasConfigSection,
		*Key,
		*Fingerprint,
		GEditorPerProjectIni);
	GConfig->Flush(false, GEditorPerProjectIni);
	PersistedCanvasViewFingerprint = Fingerprint;
}

bool SFinareAuthoringSurface::RestoreCanvasView()
{
	PersistedCanvasViewFingerprint.Reset();
	if (GConfig == nullptr || !GraphEditor.IsValid())
	{
		return false;
	}
	const FString Key = BuildCanvasViewConfigKey();
	FString Serialized;
	if (Key.IsEmpty() || !GConfig->GetString(
		UE::Finare::AuthoringSurface::Slate::Private::CanvasConfigSection,
		*Key,
		Serialized,
		GEditorPerProjectIni))
	{
		return false;
	}
	TArray<FString> Parts;
	Serialized.ParseIntoArray(Parts, TEXT("|"), false);
	FVector2f Location = FVector2f::ZeroVector;
	float Zoom = 1.0f;
	if (Parts.Num() != 3 ||
		!LexTryParseString(Location.X, *Parts[0]) ||
		!LexTryParseString(Location.Y, *Parts[1]) ||
		!LexTryParseString(Zoom, *Parts[2]) ||
		!FMath::IsFinite(Location.X) || !FMath::IsFinite(Location.Y) ||
		!FMath::IsFinite(Zoom) || Zoom <= 0.01f || Zoom > 10.0f)
	{
		return false;
	}
	GraphEditor->SetViewLocation(Location, Zoom);
	PersistedCanvasViewFingerprint = FString::Printf(
		TEXT("%.9g|%.9g|%.9g"),
		Location.X,
		Location.Y,
		Zoom);
	return true;
}

FFinareSurfaceTreeItemPtr SFinareAuthoringSurface::FindSurfaceItem(
	const FString& SemanticId) const
{
	if (const FFinareSurfaceTreeItemPtr* Item = SurfaceItemsById.Find(SemanticId))
	{
		return *Item;
	}
	return nullptr;
}

FReply SFinareAuthoringSurface::HandleFocusGraph()
{
	if (GraphEditor.IsValid() && !AuthoringGraph->Nodes.IsEmpty())
	{
		GraphEditor->ZoomToFit(false);
		bPendingGraphFocus = false;
	}
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleFocusSelection()
{
	if (GraphEditor.IsValid() && !GraphEditor->GetSelectedNodes().IsEmpty())
	{
		GraphEditor->ZoomToFit(true);
		bPendingGraphFocus = false;
	}
	return FReply::Handled();
}

int32 SFinareAuthoringSurface::GetVisibleGraphNodeCount() const
{
	return AuthoringGraph.IsValid() ? AuthoringGraph->Nodes.Num() : 0;
}

int32 SFinareAuthoringSurface::GetVisibleGraphEdgeCount() const
{
	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	return Function != nullptr
		       ? FFinareGraphPresentation::CountVisibleEdges(*Function)
		       : 0;
}

FString SFinareAuthoringSurface::GetActiveFunctionId() const
{
	return ActiveFunctionId;
}

bool SFinareAuthoringSurface::SelectFunction(const FString& FunctionId)
{
	const FFinareSurfaceTreeItemPtr* Item = SurfaceItemsById.Find(FunctionId);
	if (Item == nullptr || !Item->IsValid() ||
		(*Item)->Kind != EFinareSurfaceTreeItemKind::Function)
	{
		return false;
	}
	RebuildGraph(*Item);
	return ActiveFunctionId == FunctionId;
}

bool SFinareAuthoringSurface::NavigateToSemanticId(const FString& SemanticId)
{
	if (SemanticId.IsEmpty())
	{
		return false;
	}
	FString OwningFunctionId;
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			bool bOwnsSemanticId = Function.Id == SemanticId ||
				Function.FindAction(SemanticId) != nullptr;
			if (!bOwnsSemanticId)
			{
				bOwnsSemanticId = Function.Regions.ContainsByPredicate(
					[&SemanticId](const FFinareAuthoringRegion& Region)
					{
						return Region.Id == SemanticId ||
							Region.DirectStatementIds.Contains(SemanticId);
					});
			}
			if (bOwnsSemanticId)
			{
				OwningFunctionId = Function.Id;
				break;
			}
		}
		if (!OwningFunctionId.IsEmpty())
		{
			break;
		}
	}
	if (!OwningFunctionId.IsEmpty() && ActiveFunctionId != OwningFunctionId &&
		!SelectFunction(OwningFunctionId))
	{
		return false;
	}

	const FFinareSurfaceTreeItemPtr Item = FindSurfaceItem(SemanticId);
	if (!Item.IsValid())
	{
		return false;
	}
	if (TreeView.IsValid())
	{
		TreeView->SetSelection(Item, ESelectInfo::Direct);
		TreeView->RequestScrollIntoView(Item);
	}
	if (GraphEditor.IsValid())
	{
		if (const TWeakObjectPtr<UFinareEdGraphNode>* Node =
			GraphNodesBySemanticId.Find(SemanticId))
		{
			if (Node->IsValid())
			{
				GraphEditor->JumpToNode(Node->Get(), false, true);
			}
		}
	}
	RebuildInspector(Item);
	return true;
}

bool SFinareAuthoringSurface::HasNodePaletteAction(const FString& ActionId) const
{
	return AuthoringGraph.IsValid() && AuthoringGraph->PaletteActions.ContainsByPredicate(
		[&ActionId](const FFinareGraphPaletteAction& Action)
		{
			return Action.ActionId == ActionId;
		});
}

bool SFinareAuthoringSurface::GetNodePaletteAction(
	const FString& ActionId,
	FFinareGraphPaletteAction& OutAction) const
{
	if (!AuthoringGraph.IsValid())
	{
		return false;
	}
	const FFinareGraphPaletteAction* Action =
		AuthoringGraph->PaletteActions.FindByPredicate(
			[&ActionId](const FFinareGraphPaletteAction& Candidate)
			{
				return Candidate.ActionId == ActionId;
			});
	if (Action == nullptr)
	{
		return false;
	}
	OutAction = *Action;
	return true;
}

bool SFinareAuthoringSurface::ToggleDebugBreakpoint(const FString& ActionId)
{
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			if (const FFinareAuthoringAction* Action = Function.FindAction(ActionId))
			{
				if (!DebugPanel.IsValid() || Action->DebugTargetId.IsEmpty())
				{
					return false;
				}
				const bool bChanged = DebugPanel->ToggleBreakpoint(Action->DebugTargetId);
				RefreshDebugNodeStates();
				return bChanged;
			}
		}
	}
	return false;
}

bool SFinareAuthoringSurface::IsDebugBreakpointEnabled(
	const FString& ActionId) const
{
	if (!DebugPanel.IsValid())
	{
		return false;
	}
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			if (const FFinareAuthoringAction* Action = Function.FindAction(ActionId))
			{
				return !Action->DebugTargetId.IsEmpty() &&
					DebugPanel->IsBreakpointEnabled(Action->DebugTargetId);
			}
		}
	}
	return false;
}

TSharedRef<SWidget> SFinareAuthoringSurface::BuildAdvancedNodeDetails(
	const FFinareSurfaceTreeItemPtr& Item,
	const FFinareAuthoringAction& Action)
{
	TSharedRef<SVerticalBox> Body = SNew(SVerticalBox);
	Body->AddSlot().AutoHeight()
	[
		UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
			TEXT("NODE CONTRACT"),
			Action.GraphKind + TEXT("  ·  ") + Action.Category)
	];
	Body->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.0f)
		[
			UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
				TEXT("SEMANTIC ID"), Action.Id)
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SButton)
			.Text(LOCTEXT("CopyAdvancedNodeId", "Copy ID"))
			.OnClicked(this, &SFinareAuthoringSurface::HandleCopyId, Action.Id)
		]
	];
	if (!Action.DebugTargetId.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
		[
			SNew(SButton)
			.Text_Lambda([this, ActionId = Action.Id]()
			{
				return IsDebugBreakpointEnabled(ActionId)
					       ? LOCTEXT("RemoveSourceBreakpoint", "Remove Semantic Breakpoint")
					       : LOCTEXT("AddSourceBreakpoint", "Add Semantic Breakpoint");
			})
			.ToolTipText(FText::FromString(FString::Printf(
				TEXT("Bind the graph card and C# source span through debug target %s."),
				*Action.DebugTargetId)))
			.OnClicked_Lambda([this, ActionId = Action.Id]()
			{
				ToggleDebugBreakpoint(ActionId);
				return FReply::Handled();
			})
		];
	}

	const FString Effects = Action.Properties.FindRef(TEXT("effects"));
	const FString GraphSafe = Action.Properties.FindRef(TEXT("graphSafe"));
	const FString ResolvedType = Action.Properties.FindRef(TEXT("resolvedType"));
	const FString TypeId = Action.Properties.FindRef(TEXT("typeId"));
	Body->AddSlot().AutoHeight()
	[
		UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
			TEXT("EFFECT CONTRACT"),
			(Effects.IsEmpty() ? TEXT("none") : Effects) +
			(GraphSafe.IsEmpty() ? FString() : TEXT("  ·  graphSafe=") + GraphSafe))
	];
	if (!ResolvedType.IsEmpty() || !TypeId.IsEmpty())
	{
		Body->AddSlot().AutoHeight()
		[
			UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
				TEXT("RESOLVED TYPE"),
				ResolvedType + (TypeId.IsEmpty() ? FString() : TEXT("\n") + TypeId))
		];
	}

	if (!Action.Ports.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 7.0f)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("AdvancedPortContract", "PORT CONTRACT"))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		];
		for (const FFinareAuthoringPort& Port : Action.Ports)
		{
			const FString PortValue = FString::Printf(
				TEXT("%s  ·  %s\nIR name: %s%s"),
				*Port.Direction,
				Port.IsControl()
					? TEXT("control flow")
					: (Port.TypeDisplayName.IsEmpty() ? TEXT("unknown data") : *Port.TypeDisplayName),
				*Port.Name,
				Port.TypeId.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("\nType ID: %s"), *Port.TypeId));
			Body->AddSlot().AutoHeight()
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
					Port.IsInput() ? TEXT("INPUT PIN") : TEXT("OUTPUT PIN"),
					PortValue)
			];
		}
	}

	TArray<FString> PropertyKeys;
	Action.Properties.GetKeys(PropertyKeys);
	PropertyKeys.Sort();
	if (!PropertyKeys.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 7.0f)
		[
			SNew(STextBlock)
			.Text(LOCTEXT(
				"AdvancedGeneratedMetadata",
				"COMPILER / GENERATED API METADATA"))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		];
		for (const FString& Key : PropertyKeys)
		{
			Body->AddSlot().AutoHeight()
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
					Key,
					Action.Properties.FindRef(Key))
			];
		}
	}

	if (!Action.DeclarationReferenceIds.IsEmpty())
	{
		Body->AddSlot().AutoHeight()
		[
			UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
				TEXT("DECLARATION REFERENCES"),
				FString::Join(Action.DeclarationReferenceIds, TEXT("\n")))
		];
	}
	if (!Action.EditCapabilities.IsEmpty())
	{
		TArray<FString> EditContracts;
		for (const FFinareAuthoringEdit& Edit : Action.EditCapabilities)
		{
			EditContracts.Add(Edit.Kind + TEXT("  ·  ") + Edit.Operation);
		}
		Body->AddSlot().AutoHeight()
		[
			UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
				TEXT("SOURCE EDIT CAPABILITIES"),
				FString::Join(EditContracts, TEXT("\n")))
		];
	}

	if (Item->Span.IsValid())
	{
		Body->AddSlot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f)
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
					TEXT("SOURCE"), Item->Span.ToDisplayString())
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SButton)
				.Text(LOCTEXT("OpenAdvancedNodeSource", "Open Source"))
				.OnClicked(this, &SFinareAuthoringSurface::HandleOpenSource, Item->Span)
			]
		];
		Body->AddSlot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 8.0f)
		[
			SNew(SBox)
			.MinDesiredHeight(130.0f)
			[
				SNew(SMultiLineEditableTextBox)
				.Text(FText::FromString(BuildSourcePreview(Item->Span)))
				.IsReadOnly(true)
				.Font(FAppStyle::GetFontStyle(TEXT("MonoFont")))
			]
		];
	}
	return Body;
}


#undef LOCTEXT_NAMESPACE
