#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::RebuildTree()
{
	const FString PreferredFunctionId = ActiveFunctionId;
	FFinareSurfaceTreeItemPtr FirstFunctionItem;
	RootItems.Reset();
	SurfaceItemsById.Reset();
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		FFinareSurfaceTreeItemPtr AssetItem = MakeShared<FFinareSurfaceTreeItem>();
		AssetItem->Kind = EFinareSurfaceTreeItemKind::Asset;
		AssetItem->Label = Asset.AssetPath;
		AssetItem->Detail = Asset.QualifiedName;
		AssetItem->SemanticId = Asset.Id;
		AssetItem->Span = Asset.Span;
		SurfaceItemsById.Add(AssetItem->SemanticId, AssetItem);

		if (!Asset.States.IsEmpty())
		{
			FFinareSurfaceTreeItemPtr StateGroup = MakeShared<FFinareSurfaceTreeItem>();
			StateGroup->Kind = EFinareSurfaceTreeItemKind::Group;
			StateGroup->Label = FString::Printf(TEXT("State (%d)"), Asset.States.Num());
			StateGroup->Detail = TEXT("C#-owned declarations");
			for (const FFinareAuthoringState& State : Asset.States)
			{
				FFinareSurfaceTreeItemPtr StateItem = MakeShared<FFinareSurfaceTreeItem>();
				StateItem->Kind = EFinareSurfaceTreeItemKind::State;
				StateItem->Label = State.Name;
				StateItem->Detail = FString::Printf(
					TEXT("%s = %s%s"),
					*State.TypeDisplayName,
					*State.DefaultValue,
					State.Exposure.bInstanceEditable ? TEXT("  [Editable]") : TEXT(""));
				StateItem->SemanticId = State.Id;
				StateItem->Category = State.Exposure.Category;
				StateItem->Span = State.Span;
				if (const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(State.Id);
					Owner != nullptr && Owner->Id == Asset.Id)
				{
					SurfaceItemsById.Add(StateItem->SemanticId, StateItem);
				}
				StateGroup->Children.Add(MoveTemp(StateItem));
			}
			AssetItem->Children.Add(MoveTemp(StateGroup));
		}

		if (!Asset.Functions.IsEmpty())
		{
			FFinareSurfaceTreeItemPtr FunctionGroup = MakeShared<FFinareSurfaceTreeItem>();
			FunctionGroup->Kind = EFinareSurfaceTreeItemKind::Group;
			FunctionGroup->Label = FString::Printf(TEXT("Behavior (%d)"), Asset.Functions.Num());
			FunctionGroup->Detail = TEXT("Visual Profile functions");
			for (const FFinareAuthoringFunction& Function : Asset.Functions)
			{
				FFinareSurfaceTreeItemPtr FunctionItem = MakeShared<FFinareSurfaceTreeItem>();
				FunctionItem->Kind = EFinareSurfaceTreeItemKind::Function;
				FunctionItem->Label = Function.Name;
				FunctionItem->Detail = BuildFunctionSignature(Function);
				FunctionItem->SemanticId = Function.Id;
				const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(Function.Id);
				const bool bIndexFunction = Owner != nullptr && Owner->Id == Asset.Id;
				if (bIndexFunction)
				{
					SurfaceItemsById.Add(FunctionItem->SemanticId, FunctionItem);
					if (!FirstFunctionItem.IsValid())
					{
						FirstFunctionItem = FunctionItem;
					}
				}
				if (const FFinareAuthoringRegion* Root = Function.FindRegion(Function.RootRegionId))
				{
					FunctionItem->Span = Root->Span;
					AddRegionTree(Function, *Root, FunctionItem, bIndexFunction);
				}
				FunctionGroup->Children.Add(MoveTemp(FunctionItem));
			}
			AssetItem->Children.Add(MoveTemp(FunctionGroup));
		}
		RootItems.Add(MoveTemp(AssetItem));
	}

	TreeView->RequestTreeRefresh();
	TFunction<void(const FFinareSurfaceTreeItemPtr&)> ExpandAll;
	ExpandAll = [this, &ExpandAll](const FFinareSurfaceTreeItemPtr& Item)
	{
		TreeView->SetItemExpansion(Item, true);
		for (const FFinareSurfaceTreeItemPtr& Child : Item->Children)
		{
			ExpandAll(Child);
		}
	};
	for (const FFinareSurfaceTreeItemPtr& Root : RootItems)
	{
		ExpandAll(Root);
	}

	FFinareSurfaceTreeItemPtr ItemToSelect;
	if (!PreferredFunctionId.IsEmpty())
	{
		const FFinareSurfaceTreeItemPtr* Existing = SurfaceItemsById.Find(PreferredFunctionId);
		if (Existing != nullptr && (*Existing)->Kind == EFinareSurfaceTreeItemKind::Function)
		{
			ItemToSelect = *Existing;
		}
	}
	if (!ItemToSelect.IsValid())
	{
		ItemToSelect = FirstFunctionItem;
	}
	if (!ItemToSelect.IsValid() && !RootItems.IsEmpty())
	{
		ItemToSelect = RootItems[0];
	}
	if (ItemToSelect.IsValid())
	{
		TreeView->SetSelection(ItemToSelect);
	}
	else
	{
		RebuildInspector(nullptr);
	}
}

void SFinareAuthoringSurface::AddRegionTree(
	const FFinareAuthoringFunction& Function,
	const FFinareAuthoringRegion& Region,
	const FFinareSurfaceTreeItemPtr& Parent,
	bool bIndexItems)
{
	FFinareSurfaceTreeItemPtr RegionItem = MakeShared<FFinareSurfaceTreeItem>();
	RegionItem->Kind = EFinareSurfaceTreeItemKind::Region;
	RegionItem->Label = Region.Kind.ToUpper();
	RegionItem->Detail = Region.bImplicit ? TEXT("implicit region") : TEXT("structured region");
	RegionItem->SemanticId = Region.Id;
	RegionItem->Category = Region.Kind;
	RegionItem->Span = Region.Span;
	if (bIndexItems)
	{
		SurfaceItemsById.Add(RegionItem->SemanticId, RegionItem);
	}

	struct FOrderedChild
	{
		int32 Line = 0;
		bool bRegion = false;
		FString Id;
	};
	TArray<FOrderedChild> Ordered;
	for (const FString& ActionId : Region.DirectActionIds)
	{
		if (const FFinareAuthoringAction* Action = Function.FindAction(ActionId))
		{
			Ordered.Add({Action->Span.StartLine, false, ActionId});
		}
	}
	for (const FString& ChildId : Region.ChildRegionIds)
	{
		if (const FFinareAuthoringRegion* Child = Function.FindRegion(ChildId))
		{
			Ordered.Add({Child->Span.StartLine, true, ChildId});
		}
	}
	Ordered.Sort([](const FOrderedChild& Left, const FOrderedChild& Right)
	{
		if (Left.Line != Right.Line)
		{
			return Left.Line < Right.Line;
		}
		return Left.bRegion < Right.bRegion;
	});
	for (const FOrderedChild& Child : Ordered)
	{
		if (Child.bRegion)
		{
			if (const FFinareAuthoringRegion* ChildRegion = Function.FindRegion(Child.Id))
			{
				AddRegionTree(Function, *ChildRegion, RegionItem, bIndexItems);
			}
		}
		else if (const FFinareAuthoringAction* Action = Function.FindAction(Child.Id))
		{
			FFinareSurfaceTreeItemPtr ActionItem = MakeShared<FFinareSurfaceTreeItem>();
			ActionItem->Kind = EFinareSurfaceTreeItemKind::Action;
			ActionItem->Label = Action->Title;
			ActionItem->Detail = Action->Summary;
			ActionItem->SemanticId = Action->Id;
			ActionItem->Category = Action->Category;
			ActionItem->GraphKind = Action->GraphKind;
			ActionItem->Span = Action->Span;
			ActionItem->Edits = Action->EditCapabilities;
			if (bIndexItems)
			{
				SurfaceItemsById.Add(ActionItem->SemanticId, ActionItem);
			}
			RegionItem->Children.Add(MoveTemp(ActionItem));
		}
	}
	if (Parent->Kind == EFinareSurfaceTreeItemKind::Region)
	{
		Parent->Children.Add(MoveTemp(RegionItem));
	}
}

void SFinareAuthoringSurface::RebuildGraph(
	const FFinareSurfaceTreeItemPtr& FunctionItem)
{
	if (!AuthoringGraph.IsValid() || !FunctionItem.IsValid())
	{
		return;
	}

	PersistCanvasView(true);
	PersistCurrentLayout(true);

	if (GraphEditor.IsValid())
	{
		GraphEditor->ClearSelectionSet();
	}
	AuthoringGraph->Nodes.Reset();
	GraphNodesBySemanticId.Reset();
	PersistedCanvasLayoutFingerprint.Reset();
	PersistedCanvasViewFingerprint.Reset();
	ActiveFunctionId = FunctionItem->SemanticId;
	ActiveBlockRegionId.Reset();
	ActiveFunctionSignature = FunctionItem->Detail;
	ActiveGraphActionCount = 0;
	AuthoringGraph->PaletteActions.Reset();
	ReflectedPaletteActions.Reset();
	RefreshNodePaletteItems();

	const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
	if (DebugPanel.IsValid())
	{
		DebugPanel->SetExecutionContext(Document, ActiveFunctionId);
	}
	if (Function != nullptr)
	{
		FFinareGraphFunctionLayout Layout;
		FString LayoutError;
		if (!LoadedLayoutPath.IsEmpty() &&
			!FFinareGraphLayoutStore::LoadFunction(
				LoadedLayoutPath, Function->Id, Layout, LayoutError))
		{
			SetStatus(MoveTemp(LayoutError), true);
		}
		if (const FFinareAuthoringRegion* Root = Function->FindRegion(Function->RootRegionId))
		{
			for (const FString& ChildId : Root->ChildRegionIds)
			{
				const FFinareAuthoringRegion* Child = Function->FindRegion(ChildId);
				if (Child != nullptr && Child->Kind == TEXT("block"))
				{
					ActiveBlockRegionId = Child->Id;
					break;
				}
			}
		}
		AuthoringGraph->ActiveBlockRegionId = ActiveBlockRegionId;
		RebuildNodePalette(*Function);
		TSet<FString> VisibleActionIds;
		for (const FFinareAuthoringAction& Action : Function->Actions)
		{
			if (!FFinareGraphPresentation::ShouldInlineAction(Action, *Function))
			{
				VisibleActionIds.Add(Action.Id);
			}
		}

		TMultiMap<FString, FString> IncomingNodes;
		for (const FFinareAuthoringEdge& Edge : Function->Edges)
		{
			if (VisibleActionIds.Contains(Edge.FromNode) && VisibleActionIds.Contains(Edge.ToNode))
			{
				IncomingNodes.Add(Edge.ToNode, Edge.FromNode);
			}
		}

		TMap<FString, int32> CachedDepths;
		TSet<FString> Visiting;
		TFunction<int32(const FString&)> ComputeDepth;
		ComputeDepth = [&IncomingNodes, &CachedDepths, &Visiting, &ComputeDepth](
			const FString& NodeId) -> int32
			{
				if (const int32* Cached = CachedDepths.Find(NodeId))
				{
					return *Cached;
				}
				if (Visiting.Contains(NodeId))
				{
					return 0;
				}

				Visiting.Add(NodeId);
				int32 Depth = 0;
				TArray<FString> Sources;
				IncomingNodes.MultiFind(NodeId, Sources);
				for (const FString& SourceId : Sources)
				{
					Depth = FMath::Max(Depth, ComputeDepth(SourceId) + 1);
				}
				Visiting.Remove(NodeId);
				CachedDepths.Add(NodeId, Depth);
				return Depth;
			};

		TMap<int32, int32> RowsByDepth;
		for (const FFinareAuthoringAction& Action : Function->Actions)
		{
			if (!VisibleActionIds.Contains(Action.Id))
			{
				continue;
			}
			const int32 Depth = ComputeDepth(Action.Id);
			int32& Row = RowsByDepth.FindOrAdd(Depth);
			const FVector2D* SavedPosition = Layout.NodePositions.Find(Action.Id);
			AddGraphNode(
				FindSurfaceItem(Action.Id),
				Action,
				*Function,
				SavedPosition != nullptr ? FMath::RoundToInt(SavedPosition->X) : Depth * 330,
				SavedPosition != nullptr ? FMath::RoundToInt(SavedPosition->Y) : Row * 180);
			++Row;
		}

		for (const FFinareAuthoringEdge& Edge : Function->Edges)
		{
			const TWeakObjectPtr<UFinareEdGraphNode>* FromWeak =
				GraphNodesBySemanticId.Find(Edge.FromNode);
			const TWeakObjectPtr<UFinareEdGraphNode>* ToWeak =
				GraphNodesBySemanticId.Find(Edge.ToNode);
			UFinareEdGraphNode* FromNode = FromWeak != nullptr ? FromWeak->Get() : nullptr;
			UFinareEdGraphNode* ToNode = ToWeak != nullptr ? ToWeak->Get() : nullptr;
			UEdGraphPin* FromPin = FromNode != nullptr
				                       ? FromNode->FindPin(Edge.FromPort, EGPD_Output)
				                       : nullptr;
			UEdGraphPin* ToPin = ToNode != nullptr
				                     ? ToNode->FindPin(Edge.ToPort, EGPD_Input)
				                     : nullptr;
			if (FromPin != nullptr && ToPin != nullptr)
			{
				UEdGraphPin* PreviousOutput = FromPin;
				const FFinareGraphRoutingHintLayout* Route =
					Layout.RoutingHints.FindByPredicate(
						[&Edge](const FFinareGraphRoutingHintLayout& Candidate)
						{
							return Candidate.EdgeId == Edge.Id;
						});
				if (Route != nullptr)
				{
					for (int32 PointIndex = 0;
					     PointIndex < Route->ControlPoints.Num();
					     ++PointIndex)
					{
						const FVector2D& Point = Route->ControlPoints[PointIndex];
						UFinareEdGraphRerouteNode* Reroute =
							NewObject<UFinareEdGraphRerouteNode>(
								AuthoringGraph.Get(), NAME_None, RF_Transient);
						Reroute->CreateNewGuid();
						Reroute->EdgeId = Edge.Id;
						Reroute->PointIndex = PointIndex;
						Reroute->RoutedPinCategory = FromPin->PinType.PinCategory;
						Reroute->RoutedPinSubCategory = FromPin->PinType.PinSubCategory;
						Reroute->NodePosX = FMath::RoundToInt(Point.X);
						Reroute->NodePosY = FMath::RoundToInt(Point.Y);
						Reroute->AllocateDefaultPins();
						AuthoringGraph->AddNode(Reroute, false, false);
						PreviousOutput->MakeLinkTo(
							Reroute->FindPinChecked(TEXT("in"), EGPD_Input), false);
						PreviousOutput = Reroute->FindPinChecked(TEXT("out"), EGPD_Output);
					}
				}
				PreviousOutput->MakeLinkTo(ToPin, false);
			}
		}
		for (const FFinareGraphCommentLayout& SavedComment : Layout.CommentRegions)
		{
			UFinareEdGraphCommentNode* Comment =
				NewObject<UFinareEdGraphCommentNode>(
					AuthoringGraph.Get(), NAME_None, RF_Transient);
			Comment->CreateNewGuid();
			Comment->LayoutId = SavedComment.Id;
			Comment->NodeComment = SavedComment.Title;
			Comment->NodePosX = FMath::RoundToInt(SavedComment.Position.X);
			Comment->NodePosY = FMath::RoundToInt(SavedComment.Position.Y);
			Comment->NodeWidth = FMath::RoundToInt(SavedComment.Size.X);
			Comment->NodeHeight = FMath::RoundToInt(SavedComment.Size.Y);
			Comment->bLayoutCollapsed = SavedComment.bCollapsed;
			Comment->MoveMode = ECommentBoxMode::GroupMovement;
			Comment->CommentColor = FLinearColor(0.10f, 0.24f, 0.42f, 0.35f);
			for (const FString& MemberId : SavedComment.NodeIds)
			{
				if (const TWeakObjectPtr<UFinareEdGraphNode>* Member =
					GraphNodesBySemanticId.Find(MemberId))
				{
					if (Member->IsValid())
					{
						Comment->AddNodeUnderComment(Member->Get());
					}
				}
			}
			AuthoringGraph->AddNode(Comment, false, false);
		}
		ActiveGraphActionCount = GraphNodesBySemanticId.Num();
		PersistedCanvasLayoutFingerprint = BuildCanvasLayoutFingerprint();
	}

	AuthoringGraph->NotifyGraphChanged();
	if (GraphEditor.IsValid())
	{
		GraphEditor->NotifyGraphChanged();
		const bool bHasNodes = !AuthoringGraph->Nodes.IsEmpty();
		bPendingGraphFocus = bHasNodes && !RestoreCanvasView();
	}
}

UFinareEdGraphNode* SFinareAuthoringSurface::AddGraphNode(
	const FFinareSurfaceTreeItemPtr& Item,
	const FFinareAuthoringAction& Action,
	const FFinareAuthoringFunction& Function,
	int32 NodePosX,
	int32 NodePosY)
{
	if (!AuthoringGraph.IsValid() || !Item.IsValid())
	{
		return nullptr;
	}

	UFinareEdGraphNode* Node = NewObject<UFinareEdGraphNode>(
		AuthoringGraph.Get(),
		NAME_None,
		RF_Transient);
	Node->CreateNewGuid();
	Node->SemanticId = Item->SemanticId;
	Node->DisplayTitle = FFinareGraphPresentation::GetNodeTitle(Action);
	Node->Summary = FFinareGraphPresentation::GetNodeSubtitle(Action);
	Node->NodeKind = Item->Kind == EFinareSurfaceTreeItemKind::Region
		                 ? TEXT("region")
		                 : Item->GraphKind;
	Node->Category = Item->Category;
	Node->SourceDisplay = Item->Span.ToDisplayString();
	Node->AdvancedTooltip = FFinareGraphPresentation::GetNodeTooltip(Action);
	Node->DebugTargetId = Action.DebugTargetId;
	Node->bBreakpointEnabled = DebugPanel.IsValid() &&
		DebugPanel->IsBreakpointEnabled(Action.DebugTargetId);
	Node->DebugBreakpointState = DebugPanel.IsValid()
		                             ? DebugPanel->GetBreakpointState(Action.DebugTargetId)
		                             : TEXT("disabled");
	Node->bDebugPaused = DebugPanel.IsValid() &&
		DebugPanel->IsPausedNode(Action.DebugTargetId);
	Node->bDebugFaulted = DebugPanel.IsValid() &&
		DebugPanel->IsRuntimeFailureNode(Action.DebugTargetId);
	Node->bShowSummary = FFinareGraphPresentation::ShouldShowSummary(Action);
	Node->bCompactPresentation = FFinareGraphPresentation::IsCompactNode(Action);
	Node->bCanDelete = Action.GraphKind == TEXT("switchCase") ||
		Function.Regions.ContainsByPredicate([&Action](
			const FFinareAuthoringRegion& Region)
			{
				return Region.DirectStatementIds.Contains(Action.Id);
			});
	Node->NodePosX = NodePosX;
	Node->NodePosY = NodePosY;
	Node->AllocateDefaultPins();
	for (const FFinareAuthoringPort& Port : Action.Ports)
	{
		FEdGraphPinType PinType;
		PinType.PinCategory = Port.IsControl() ? TEXT("exec") : TEXT("data");
		PinType.PinSubCategory = Port.TypeDisplayName.IsEmpty()
			                         ? NAME_None
			                         : FName(*Port.TypeDisplayName);
		UEdGraphPin* Pin = Node->CreatePin(
			Port.IsInput() ? EGPD_Input : EGPD_Output,
			PinType,
			FName(*Port.Name));
		Pin->PinFriendlyName = FText::FromString(
			FFinareGraphPresentation::GetPinLabel(Action, Port, Function));
		Pin->PinToolTip = FFinareGraphPresentation::GetPinTooltip(
			Action,
			Port,
			Function);
		Pin->bHidden = FFinareGraphPresentation::ShouldHidePin(
			Action,
			Port,
			Function);
	}
	AuthoringGraph->AddNode(Node, false, false);
	GraphNodesBySemanticId.Add(Item->SemanticId, Node);
	return Node;
}

void SFinareAuthoringSurface::HandleBreakpointToggleRequested(
	const FString& DebugTargetId)
{
	if (DebugPanel.IsValid())
	{
		DebugPanel->ToggleBreakpoint(DebugTargetId);
		RefreshDebugNodeStates();
	}
}

void SFinareAuthoringSurface::HandleDebugNodeFocused(
	const FString& MethodId,
	const FString& NodeId)
{
	if (NodeId.IsEmpty())
	{
		return;
	}
	FString ActionId;
	FString FunctionId;
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			if (!MethodId.IsEmpty() && Function.Id != MethodId)
			{
				continue;
			}
			if (const FFinareAuthoringAction* Action = Function.Actions.FindByPredicate(
				[&NodeId](const FFinareAuthoringAction& Candidate)
				{
					return Candidate.DebugTargetId == NodeId;
				}))
			{
				FunctionId = Function.Id;
				ActionId = Action->Id;
				break;
			}
		}
		if (!ActionId.IsEmpty())
		{
			break;
		}
	}
	if (ActionId.IsEmpty())
	{
		return;
	}
	if (FunctionId != ActiveFunctionId && !SelectFunction(FunctionId))
	{
		return;
	}
	const TWeakObjectPtr<UFinareEdGraphNode>* Node =
		GraphNodesBySemanticId.Find(ActionId);
	if (GraphEditor.IsValid() && Node != nullptr && Node->IsValid())
	{
		GraphEditor->ClearSelectionSet();
		GraphEditor->SetNodeSelection(Node->Get(), true);
		GraphEditor->JumpToNode(Node->Get(), false);
	}
	RefreshDebugNodeStates();
}

void SFinareAuthoringSurface::RefreshDebugNodeStates()
{
	for (TPair<FString, TWeakObjectPtr<UFinareEdGraphNode>>& Entry :
	     GraphNodesBySemanticId)
	{
		if (UFinareEdGraphNode* Node = Entry.Value.Get())
		{
			Node->bBreakpointEnabled = DebugPanel.IsValid() &&
				DebugPanel->IsBreakpointEnabled(Node->DebugTargetId);
			Node->DebugBreakpointState = DebugPanel.IsValid()
				                             ? DebugPanel->GetBreakpointState(Node->DebugTargetId)
				                             : TEXT("disabled");
			Node->bDebugPaused = DebugPanel.IsValid() &&
				DebugPanel->IsPausedNode(Node->DebugTargetId);
			Node->bDebugFaulted = DebugPanel.IsValid() &&
				DebugPanel->IsRuntimeFailureNode(Node->DebugTargetId);
		}
	}
	if (AuthoringGraph.IsValid())
	{
		AuthoringGraph->NotifyGraphChanged();
	}
	if (GraphEditor.IsValid())
	{
		GraphEditor->NotifyGraphChanged();
	}
}

const FFinareAuthoringFunction* SFinareAuthoringSurface::FindFunction(
	const FString& FunctionId) const
{
	const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(FunctionId);
	if (Owner != nullptr)
	{
		for (const FFinareAuthoringFunction& Function : Owner->Functions)
		{
			if (Function.Id == FunctionId)
			{
				return &Function;
			}
		}
		return nullptr;
	}
	const FFinareAuthoringFunction* Match = nullptr;
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		for (const FFinareAuthoringFunction& Function : Asset.Functions)
		{
			if (Function.Id == FunctionId)
			{
				if (Match != nullptr)
				{
					return nullptr;
				}
				Match = &Function;
			}
		}
	}
	return Match;
}

const FFinareAuthoringAsset* SFinareAuthoringSurface::FindAsset(
	const FString& AssetId) const
{
	return Document.Assets.FindByPredicate([&AssetId](
		const FFinareAuthoringAsset& Asset)
		{
			return Asset.Id == AssetId;
		});
}

const FFinareAuthoringAsset* SFinareAuthoringSurface::FindOwningAsset(
	const FString& DeclarationId) const
{
	if (const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(DeclarationId))
	{
		return Owner;
	}
	const FFinareAuthoringAsset* Match = nullptr;
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		if (Asset.Id == DeclarationId ||
			Asset.States.ContainsByPredicate([&DeclarationId](const FFinareAuthoringState& State)
			{
				return State.Id == DeclarationId;
			}) ||
			Asset.Functions.ContainsByPredicate([&DeclarationId](const FFinareAuthoringFunction& Function)
			{
				return Function.Id == DeclarationId;
			}))
		{
			if (Match != nullptr)
			{
				return nullptr;
			}
			Match = &Asset;
		}
	}
	return Match;
}

const FFinareAuthoringState* SFinareAuthoringSurface::FindState(
	const FString& StateId) const
{
	const FFinareAuthoringAsset* Owner = Document.FindDeclarationOwnerAsset(StateId);
	if (Owner != nullptr)
	{
		return Owner->States.FindByPredicate(
			[&StateId](const FFinareAuthoringState& Candidate)
			{
				return Candidate.Id == StateId;
			});
	}
	const FFinareAuthoringState* Match = nullptr;
	for (const FFinareAuthoringAsset& Asset : Document.Assets)
	{
		if (const FFinareAuthoringState* State = Asset.States.FindByPredicate(
			[&StateId](const FFinareAuthoringState& Candidate)
			{
				return Candidate.Id == StateId;
			}))
		{
			if (Match != nullptr)
			{
				return nullptr;
			}
			Match = State;
		}
	}
	return Match;
}

bool SFinareAuthoringSurface::IsLifecycleFunction(
	const FFinareAuthoringFunction& Function)
{
	return Function.Name == TEXT("OnBeginPlay") && Function.Parameters.IsEmpty() ||
		Function.Name == TEXT("OnTick") && Function.Parameters.Num() == 1 &&
		Function.Parameters[0].TypeMetadataName == TEXT("System.Single") ||
		Function.Name == TEXT("OnEndPlay") && Function.Parameters.IsEmpty();
}

bool SFinareAuthoringSurface::IsEventFunction(
	const FFinareAuthoringFunction& Function)
{
	return Function.Actions.ContainsByPredicate([](
		const FFinareAuthoringAction& Action)
		{
			return Action.GraphKind == TEXT("unrealEventEntry");
		});
}

bool SFinareAuthoringSurface::ParseFunctionParameters(
	const FString& Text,
	TArray<FFinareAuthoringParameter>& OutParameters,
	FString& OutError)
{
	OutParameters.Reset();
	FString Trimmed = Text;
	Trimmed.TrimStartAndEndInline();
	if (Trimmed.IsEmpty())
	{
		OutError.Reset();
		return true;
	}
	TArray<FString> Entries;
	Trimmed.ParseIntoArray(Entries, TEXT(","), true);
	TSet<FString> Names;
	for (FString Entry : Entries)
	{
		FString Name;
		FString Type;
		Entry.TrimStartAndEndInline();
		if (!Entry.Split(TEXT(":"), &Name, &Type) || Name.IsEmpty() || Type.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Parameter '%s' must use name:type syntax."),
				*Entry);
			return false;
		}
		Name.TrimStartAndEndInline();
		Type.TrimStartAndEndInline();
		if (Name.IsEmpty() || Type.IsEmpty() || Names.Contains(Name))
		{
			OutError = TEXT("Function parameter names and types must be non-empty and unique.");
			return false;
		}
		Names.Add(Name);
		FFinareAuthoringParameter Parameter;
		Parameter.Name = MoveTemp(Name);
		Parameter.TypeMetadataName = MoveTemp(Type);
		OutParameters.Add(MoveTemp(Parameter));
	}
	if (OutParameters.Num() > 16)
	{
		OutError = TEXT("A visually authored function supports at most 16 parameters.");
		return false;
	}
	OutError.Reset();
	return true;
}

const FFinareAuthoringRegion* SFinareAuthoringSurface::FindRegion(
	const FFinareAuthoringFunction& Function,
	const FString& RegionId) const
{
	return Function.FindRegion(RegionId);
}

const FFinareAuthoringRegion* SFinareAuthoringSurface::ResolveActiveBlockRegion(
	const FFinareAuthoringFunction& Function) const
{
	const FFinareAuthoringRegion* Region = FindRegion(Function, ActiveBlockRegionId);
	if (Region != nullptr && !Region->SourceNodeId.IsEmpty())
	{
		return Region;
	}
	const FFinareAuthoringRegion* Root = FindRegion(Function, Function.RootRegionId);
	if (Root != nullptr)
	{
		for (const FString& ChildId : Root->ChildRegionIds)
		{
			const FFinareAuthoringRegion* Child = FindRegion(Function, ChildId);
			if (Child != nullptr && Child->Kind == TEXT("block"))
			{
				return Child;
			}
		}
	}
	return nullptr;
}


#undef LOCTEXT_NAMESPACE
