#include "Widgets/SFinareAuthoringSurface.h"
#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

bool SFinareAuthoringSurface::HasProjectableInputDefault(
	const TSharedPtr<FJsonObject>& GeneratedNode,
	const TSharedPtr<FJsonObject>& ReflectedParameter,
	const FString& ParameterName)
{
	if (GeneratedNode.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
		if (!GeneratedNode->TryGetArrayField(TEXT("pins"), Pins) || Pins == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
		{
			const TSharedPtr<FJsonObject> Pin =
				PinValue.IsValid() ? PinValue->AsObject() : nullptr;
			FString PinName;
			FString PinDirection;
			FString GeneratedDefault;
			if (Pin.IsValid() &&
				Pin->TryGetStringField(TEXT("name"), PinName) &&
				PinName.Equals(ParameterName, ESearchCase::IgnoreCase) &&
				Pin->TryGetStringField(TEXT("direction"), PinDirection) &&
				PinDirection == TEXT("input") &&
				Pin->TryGetStringField(TEXT("defaultValue"), GeneratedDefault))
			{
				return true;
			}
		}
		return false;
	}

	FString ReflectedDefault;
	return ReflectedParameter.IsValid() &&
		ReflectedParameter->TryGetStringField(TEXT("defaultValue"), ReflectedDefault);
}


class SFinareCanvasMinimap final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SFinareCanvasMinimap)
		{
		}

		SLATE_ARGUMENT(SFinareAuthoringSurface*, Owner)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Owner = InArgs._Owner;
		SetCanTick(true);
	}

	virtual void Tick(
		const FGeometry& AllottedGeometry,
		const double InCurrentTime,
		const float InDeltaTime) override
	{
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	virtual FVector2D ComputeDesiredSize(float LayoutScaleMultiplier) const override
	{
		return FVector2D(184.0, 116.0);
	}

	virtual int32 OnPaint(
		const FPaintArgs& Args,
		const FGeometry& AllottedGeometry,
		const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements,
		int32 LayerId,
		const FWidgetStyle& InWidgetStyle,
		bool bParentEnabled) const override
	{
		FSnapshot Snapshot;
		FTransform Transform;
		if (!BuildSnapshot(Snapshot) || !BuildTransform(AllottedGeometry, Snapshot, Transform))
		{
			return LayerId;
		}

		const FSlateBrush* WhiteBrush = FAppStyle::GetBrush(TEXT("WhiteBrush"));
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(),
			WhiteBrush,
			ESlateDrawEffect::None,
			FLinearColor(0.018f, 0.024f, 0.034f, 0.94f));

		for (const TPair<FVector2f, FVector2f>& Wire : Snapshot.Wires)
		{
			const TArray<FVector2f> Points = {
				Transform.GraphToLocal(Wire.Key),
				Transform.GraphToLocal(Wire.Value)
			};
			FSlateDrawElement::MakeLines(
				OutDrawElements,
				LayerId + 1,
				AllottedGeometry.ToPaintGeometry(),
				Points,
				ESlateDrawEffect::None,
				FLinearColor(0.24f, 0.42f, 0.66f, 0.75f),
				true,
				1.0f);
		}

		for (const FItem& Item : Snapshot.Items)
		{
			const FVector2f TopLeft = Transform.GraphToLocal(
				FVector2f(Item.Bounds.Left, Item.Bounds.Top));
			const FVector2f BottomRight = Transform.GraphToLocal(
				FVector2f(Item.Bounds.Right, Item.Bounds.Bottom));
			const FVector2f Size(
				FMath::Max(2.0f, BottomRight.X - TopLeft.X),
				FMath::Max(2.0f, BottomRight.Y - TopLeft.Y));
			FSlateDrawElement::MakeBox(
				OutDrawElements,
				LayerId + 2,
				AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform(TopLeft)),
				WhiteBrush,
				ESlateDrawEffect::None,
				Item.Color);
		}

		const FVector2f ViewTopLeft = Transform.GraphToLocal(
			FVector2f(Snapshot.Viewport.Left, Snapshot.Viewport.Top));
		const FVector2f ViewBottomRight = Transform.GraphToLocal(
			FVector2f(Snapshot.Viewport.Right, Snapshot.Viewport.Bottom));
		const TArray<FVector2f> ViewOutline = {
			ViewTopLeft,
			FVector2f(ViewBottomRight.X, ViewTopLeft.Y),
			ViewBottomRight,
			FVector2f(ViewTopLeft.X, ViewBottomRight.Y),
			ViewTopLeft
		};
		FSlateDrawElement::MakeLines(
			OutDrawElements,
			LayerId + 3,
			AllottedGeometry.ToPaintGeometry(),
			ViewOutline,
			ESlateDrawEffect::None,
			FLinearColor(0.96f, 0.72f, 0.20f, 0.95f),
			true,
			1.5f);
		return LayerId + 3;
	}

	virtual FReply OnMouseButtonDown(
		const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
		{
			return FReply::Unhandled();
		}
		Navigate(MyGeometry, MouseEvent);
		return FReply::Handled().CaptureMouse(AsShared());
	}

	virtual FReply OnMouseMove(
		const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (!HasMouseCapture() || !MouseEvent.IsMouseButtonDown(EKeys::LeftMouseButton))
		{
			return FReply::Unhandled();
		}
		Navigate(MyGeometry, MouseEvent);
		return FReply::Handled();
	}

	virtual FReply OnMouseButtonUp(
		const FGeometry& MyGeometry,
		const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton && HasMouseCapture())
		{
			Navigate(MyGeometry, MouseEvent);
			return FReply::Handled().ReleaseMouseCapture();
		}
		return FReply::Unhandled();
	}

private:
	struct FItem
	{
		FSlateRect Bounds;
		FLinearColor Color;
	};

	struct FSnapshot
	{
		TArray<FItem> Items;
		TArray<TPair<FVector2f, FVector2f>> Wires;
		FSlateRect Bounds;
		FSlateRect Viewport;
	};

	struct FTransform
	{
		FVector2f GraphOrigin = FVector2f::ZeroVector;
		FVector2f LocalOrigin = FVector2f::ZeroVector;
		float Scale = 1.0f;

		FVector2f GraphToLocal(const FVector2f& Point) const
		{
			return LocalOrigin + (Point - GraphOrigin) * Scale;
		}

		FVector2f LocalToGraph(const FVector2f& Point) const
		{
			return GraphOrigin + (Point - LocalOrigin) / Scale;
		}
	};

	bool BuildSnapshot(FSnapshot& Out) const
	{
		if (Owner == nullptr || !Owner->AuthoringGraph.IsValid() ||
			!Owner->GraphEditor.IsValid() || Owner->AuthoringGraph->Nodes.IsEmpty())
		{
			return false;
		}

		bool bHasBounds = false;
		FVector2f Min = FVector2f::ZeroVector;
		FVector2f Max = FVector2f::ZeroVector;
		const auto AddBounds = [&bHasBounds, &Min, &Max](const FSlateRect& Bounds)
		{
			const FVector2f CandidateMin(Bounds.Left, Bounds.Top);
			const FVector2f CandidateMax(Bounds.Right, Bounds.Bottom);
			if (!bHasBounds)
			{
				Min = CandidateMin;
				Max = CandidateMax;
				bHasBounds = true;
			}
			else
			{
				Min.X = FMath::Min(Min.X, CandidateMin.X);
				Min.Y = FMath::Min(Min.Y, CandidateMin.Y);
				Max.X = FMath::Max(Max.X, CandidateMax.X);
				Max.Y = FMath::Max(Max.Y, CandidateMax.Y);
			}
		};

		TMap<const UEdGraphNode*, FSlateRect> NodeBounds;
		for (const UEdGraphNode* Node : Owner->AuthoringGraph->Nodes)
		{
			if (Node == nullptr)
			{
				continue;
			}
			FSlateRect Bounds;
			if (!Owner->GraphEditor->GetBoundsForNode(Node, Bounds, 0.0f))
			{
				FVector2f Size(240.0f, 120.0f);
				if (const UFinareEdGraphCommentNode* Comment =
					Cast<UFinareEdGraphCommentNode>(Node))
				{
					Size = FVector2f(Comment->NodeWidth, Comment->NodeHeight);
				}
				else if (Cast<UFinareEdGraphRerouteNode>(Node) != nullptr)
				{
					Size = FVector2f(20.0f, 20.0f);
				}
				Bounds = FSlateRect(
					Node->NodePosX,
					Node->NodePosY,
					Node->NodePosX + Size.X,
					Node->NodePosY + Size.Y);
			}
			NodeBounds.Add(Node, Bounds);
			AddBounds(Bounds);

			FLinearColor Color(0.16f, 0.42f, 0.72f, 0.88f);
			if (Cast<UFinareEdGraphCommentNode>(Node) != nullptr)
			{
				Color = FLinearColor(0.18f, 0.34f, 0.52f, 0.34f);
			}
			else if (Cast<UFinareEdGraphRerouteNode>(Node) != nullptr)
			{
				Color = FLinearColor(0.72f, 0.76f, 0.82f, 0.95f);
			}
			Out.Items.Add({Bounds, Color});
		}

		for (const UEdGraphNode* Node : Owner->AuthoringGraph->Nodes)
		{
			const FSlateRect* SourceBounds = NodeBounds.Find(Node);
			if (Node == nullptr || SourceBounds == nullptr)
			{
				continue;
			}
			const FVector2f SourceCenter(
				(SourceBounds->Left + SourceBounds->Right) * 0.5f,
				(SourceBounds->Top + SourceBounds->Bottom) * 0.5f);
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (Pin == nullptr || Pin->Direction != EGPD_Output)
				{
					continue;
				}
				for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
				{
					const UEdGraphNode* TargetNode = LinkedPin != nullptr
						                                 ? LinkedPin->GetOwningNode()
						                                 : nullptr;
					const FSlateRect* TargetBounds = NodeBounds.Find(TargetNode);
					if (TargetBounds != nullptr)
					{
						Out.Wires.Emplace(
							SourceCenter,
							FVector2f(
								(TargetBounds->Left + TargetBounds->Right) * 0.5f,
								(TargetBounds->Top + TargetBounds->Bottom) * 0.5f));
					}
				}
			}
		}

		FVector2f ViewLocation = FVector2f::ZeroVector;
		float ViewZoom = 1.0f;
		Owner->GraphEditor->GetViewLocation(ViewLocation, ViewZoom);
		ViewZoom = FMath::Max(ViewZoom, 0.01f);
		FVector2f ViewSize = Owner->GraphEditor->GetCachedGeometry().GetLocalSize() / ViewZoom;
		if (ViewSize.X <= 1.0f || ViewSize.Y <= 1.0f)
		{
			ViewSize = FVector2f(1280.0f, 720.0f) / ViewZoom;
		}
		Out.Viewport = FSlateRect(
			ViewLocation.X,
			ViewLocation.Y,
			ViewLocation.X + ViewSize.X,
			ViewLocation.Y + ViewSize.Y);
		AddBounds(Out.Viewport);
		if (!bHasBounds)
		{
			return false;
		}
		constexpr float GraphPadding = 80.0f;
		Out.Bounds = FSlateRect(
			Min.X - GraphPadding,
			Min.Y - GraphPadding,
			Max.X + GraphPadding,
			Max.Y + GraphPadding);
		return true;
	}

	static bool BuildTransform(
		const FGeometry& Geometry,
		const FSnapshot& Snapshot,
		FTransform& Out)
	{
		constexpr float Padding = 7.0f;
		const FVector2f LocalSize = Geometry.GetLocalSize();
		const FVector2f GraphSize(
			Snapshot.Bounds.Right - Snapshot.Bounds.Left,
			Snapshot.Bounds.Bottom - Snapshot.Bounds.Top);
		if (LocalSize.X <= Padding * 2.0f || LocalSize.Y <= Padding * 2.0f ||
			GraphSize.X <= 0.0f || GraphSize.Y <= 0.0f)
		{
			return false;
		}
		const FVector2f Available = LocalSize - FVector2f(Padding * 2.0f);
		Out.Scale = FMath::Min(Available.X / GraphSize.X, Available.Y / GraphSize.Y);
		if (!FMath::IsFinite(Out.Scale) || Out.Scale <= 0.0f)
		{
			return false;
		}
		Out.GraphOrigin = FVector2f(Snapshot.Bounds.Left, Snapshot.Bounds.Top);
		Out.LocalOrigin = FVector2f(Padding) + (Available - GraphSize * Out.Scale) * 0.5f;
		return true;
	}

	void Navigate(const FGeometry& Geometry, const FPointerEvent& MouseEvent)
	{
		FSnapshot Snapshot;
		FTransform Transform;
		if (Owner == nullptr || !BuildSnapshot(Snapshot) ||
			!BuildTransform(Geometry, Snapshot, Transform))
		{
			return;
		}
		FVector2f ViewLocation = FVector2f::ZeroVector;
		float ViewZoom = 1.0f;
		Owner->GraphEditor->GetViewLocation(ViewLocation, ViewZoom);
		ViewZoom = FMath::Max(ViewZoom, 0.01f);
		FVector2f ViewSize = Owner->GraphEditor->GetCachedGeometry().GetLocalSize() / ViewZoom;
		if (ViewSize.X <= 1.0f || ViewSize.Y <= 1.0f)
		{
			ViewSize = FVector2f(1280.0f, 720.0f) / ViewZoom;
		}
		const FVector2f LocalPoint = Geometry.AbsoluteToLocal(
			MouseEvent.GetScreenSpacePosition());
		const FVector2f GraphCenter = Transform.LocalToGraph(LocalPoint);
		Owner->GraphEditor->SetViewLocation(GraphCenter - ViewSize * 0.5f, ViewZoom);
		Owner->PersistCanvasView(false);
	}

	SFinareAuthoringSurface* Owner = nullptr;
};

void SFinareAuthoringSurface::Construct(const FArguments& InArgs)
{
	InitialSurfacePath = InArgs._InitialSurfacePath;
	DailyBuildCompletedHandle = IFinareEditorModule::Get().OnDailyBuildCompleted().AddSP(
		this, &SFinareAuthoringSurface::HandleDailyBuildCompleted);
	LoadNodePalettePreferences();
	LoadCanvasPreferences();

	AuthoringGraph.Reset(NewObject<UFinareEdGraph>(
		GetTransientPackage(),
		NAME_None,
		RF_Transient));
	AuthoringGraph->Schema = UFinareEdGraphSchema::StaticClass();
	AuthoringGraph->OnDataRewireRequested =
		FOnFinareDataRewireRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleDataRewireRequested);
	AuthoringGraph->OnControlRewireRequested =
		FOnFinareControlRewireRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleControlRewireRequested);
	AuthoringGraph->OnDataDisconnectRequested =
		FOnFinareDataDisconnectRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleDataDisconnectRequested);
	AuthoringGraph->OnRerouteRequested =
		FOnFinareRerouteRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleRerouteRequested);
	AuthoringGraph->OnNodeCreateRequested =
		FOnFinareNodeCreateRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleNodeCreateRequested);
	AuthoringGraph->OnStatementDeleteRequested =
		FOnFinareStatementDeleteRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleStatementDeleteRequested);
	AuthoringGraph->OnBreakpointToggleRequested =
		FOnFinareBreakpointToggleRequested::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleBreakpointToggleRequested);

	FGraphAppearanceInfo GraphAppearance;
	GraphAppearance.CornerText = LOCTEXT("GraphCorner", "FINARE  /  VISUAL BEHAVIOR");
	GraphAppearance.InstructionText = LOCTEXT(
		"GraphInstruction",
		"Select a function in My Script to inspect its visual behavior.");
	SGraphEditor::FGraphEditorEvents GraphEvents;
	GraphEvents.OnSelectionChanged = SGraphEditor::FOnSelectionChanged::CreateSP(
		this,
		&SFinareAuthoringSurface::HandleGraphSelectionChanged);
	GraphEvents.OnNodeDoubleClicked = FSingleNodeEvent::CreateSP(
		this,
		&SFinareAuthoringSurface::HandleGraphNodeDoubleClicked);

	GraphCommands = MakeShared<FUICommandList>();
	GraphCommands->MapAction(
		FGenericCommands::Get().Copy,
		FExecuteAction::CreateSP(this, &SFinareAuthoringSurface::HandleCopySelectedStatement),
		FCanExecuteAction::CreateSP(this, &SFinareAuthoringSurface::CanCopySelectedStatement));
	GraphCommands->MapAction(
		FGenericCommands::Get().Paste,
		FExecuteAction::CreateSP(this, &SFinareAuthoringSurface::HandlePasteStatement),
		FCanExecuteAction::CreateSP(this, &SFinareAuthoringSurface::CanPasteStatement));
	GraphCommands->MapAction(
		FGenericCommands::Get().Undo,
		FExecuteAction::CreateSP(this, &SFinareAuthoringSurface::HandleUndoAuthoringCommand),
		FCanExecuteAction::CreateSP(this, &SFinareAuthoringSurface::CanUndoAuthoringCommand));
	GraphCommands->MapAction(
		FGenericCommands::Get().Redo,
		FExecuteAction::CreateSP(this, &SFinareAuthoringSurface::HandleRedoAuthoringCommand),
		FCanExecuteAction::CreateSP(this, &SFinareAuthoringSurface::CanRedoAuthoringCommand));

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
		.Padding(10.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SNew(STextBlock)
						.Text(LOCTEXT("Title", "Finare Script Asset"))
						.Font(FAppStyle::GetFontStyle(TEXT("HeadingExtraSmall")))
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SNew(STextBlock)
						.Text_Lambda([this]()
						{
							return FText::Format(
								LOCTEXT("Counts",
								        "C# <-> Visual  |  {0} assets  |  {1} states  |  {2} functions  |  {3} graph nodes  |  {4}  |  {5} source-only"),
								Document.Assets.Num(),
								Document.GetStateCount(),
								Document.GetFunctionCount(),
								Document.GetActionCount(),
								FText::FromString(VisualProfileDisplayName.IsEmpty()
									                  ? TEXT("profile pending")
									                  : VisualProfileDisplayName),
								OpaqueMethodCount);
						})
						.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f))
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(4.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("SelectedAsset", "Selected Script Asset"))
					.ToolTipText(LOCTEXT("SelectedAssetTip",
					                     "Load the AuthoringSurfacePath from the selected Finare Data Asset."))
					.OnClicked(this, &SFinareAuthoringSurface::HandleLoadSelectedAsset)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(4.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("InitialSurface", "Initial Surface"))
					.ToolTipText(LOCTEXT(
						"InitialSurfaceTip",
						"Reload the surface path supplied by the project integration."))
					.Visibility_Lambda([this]()
					{
						return InitialSurfacePath.IsEmpty()
							       ? EVisibility::Collapsed
							       : EVisibility::Visible;
					})
					.OnClicked(
						this,
						&SFinareAuthoringSurface::HandleLoadInitialSurface)
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2.0f, 8.0f, 2.0f, 0.0f)
			[
				SAssignNew(DebugPanel, SFinareDebugPanel)
				.ServerUrl_Lambda([this]()
				{
					return ServerUrlTextBox.IsValid()
						       ? ServerUrlTextBox->GetText().ToString()
						       : FString();
				})
				.OnNodeFocused(FOnFinareDebugNodeFocused::CreateSP(
					this,
					&SFinareAuthoringSurface::HandleDebugNodeFocused))
				.OnDebugStateChanged(FSimpleDelegate::CreateSP(
					this,
					&SFinareAuthoringSurface::RefreshDebugNodeStates))
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2.0f, 8.0f, 2.0f, 0.0f)
			[
				SAssignNew(DiagnosticsBox, SVerticalBox)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0.0f, 0.0f, 8.0f, 0.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("WorkbenchUrl", "Workbench"))
					.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				[
					SAssignNew(ServerUrlTextBox, SEditableTextBox)
					.Text(FText::FromString(TEXT("http://127.0.0.1:4173")))
					.HintText(LOCTEXT("WorkbenchUrlHint", "http://127.0.0.1:4173"))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(6.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SBox)
					.WidthOverride(132.0f)
					[
						SAssignNew(AuthoringGroupLabelTextBox, SEditableTextBox)
						.Text(LOCTEXT("DefaultAuthoringGroupLabel", "Grouped edit"))
						.HintText(LOCTEXT("AuthoringGroupLabelHint", "Transaction label"))
						.IsEnabled_Lambda([this]()
						{
							return !bPatchRequestPending && ActiveAuthoringGroupId.IsEmpty();
						})
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(4.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text_Lambda([this]()
					{
						return ActiveAuthoringGroupId.IsEmpty()
							       ? LOCTEXT("BeginAuthoringGroup", "Begin Group")
							       : FText::Format(
								       LOCTEXT("CommitAuthoringGroup", "Commit ({0})"),
								       ActiveAuthoringGroupStagedCount);
					})
					.ToolTipText_Lambda([this]()
					{
						return ActiveAuthoringGroupId.IsEmpty()
							       ? LOCTEXT(
								       "BeginAuthoringGroupTip",
								       "Start an in-memory draft. Following edits are staged without source writes or runtime reload until Commit.")
							       : FText::Format(
								       LOCTEXT(
									       "CommitAuthoringGroupTip",
									       "Atomically publish {0} staged edit(s) as one named Undo/Redo transaction: {1}"),
								       ActiveAuthoringGroupStagedCount,
								       FText::FromString(ActiveAuthoringGroupDescription));
					})
					.IsEnabled_Lambda([this]()
					{
						return !bPatchRequestPending &&
						(ActiveAuthoringGroupId.IsEmpty()
							 ? AuthoringGroupLabelTextBox.IsValid() &&
							 !AuthoringGroupLabelTextBox->GetText().IsEmpty()
							 : ActiveAuthoringGroupStagedCount > 0);
					})
					.OnClicked_Lambda([this]()
					{
						return ActiveAuthoringGroupId.IsEmpty()
							       ? HandleBeginAuthoringGroup()
							       : HandleCommitAuthoringGroup();
					})
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(4.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("CancelAuthoringGroup", "Cancel Group"))
					.Visibility_Lambda([this]()
					{
						return ActiveAuthoringGroupId.IsEmpty()
							       ? EVisibility::Collapsed
							       : EVisibility::Visible;
					})
					.IsEnabled_Lambda([this]()
					{
						return !bPatchRequestPending && !ActiveAuthoringGroupId.IsEmpty();
					})
					.OnClicked(this, &SFinareAuthoringSurface::HandleCancelAuthoringGroup)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(6.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("UndoAuthoring", "Undo"))
					.IsEnabled_Lambda([this]()
					{
						return !bPatchRequestPending && ActiveAuthoringGroupId.IsEmpty() && bCanUndoAuthoring;
					})
					.ToolTipText_Lambda([this]()
					{
						return FText::FromString(
							bCanUndoAuthoring
								? FString::Printf(
									TEXT("Undo %s (%lld transaction%s available)"),
									UndoAuthoringDescription.IsEmpty()
										? TEXT("the latest authoring edit")
										: *UndoAuthoringDescription,
									UndoAuthoringDepth,
									UndoAuthoringDepth == 1 ? TEXT("") : TEXT("s"))
								: TEXT("No committed authoring transaction is available to undo."));
					})
					.OnClicked(this, &SFinareAuthoringSurface::HandleUndoAuthoringTransaction)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(4.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("RedoAuthoring", "Redo"))
					.IsEnabled_Lambda([this]()
					{
						return !bPatchRequestPending && ActiveAuthoringGroupId.IsEmpty() && bCanRedoAuthoring;
					})
					.ToolTipText_Lambda([this]()
					{
						return FText::FromString(
							bCanRedoAuthoring
								? FString::Printf(
									TEXT("Redo %s (%lld transaction%s available)"),
									RedoAuthoringDescription.IsEmpty()
										? TEXT("the next authoring edit")
										: *RedoAuthoringDescription,
									RedoAuthoringDepth,
									RedoAuthoringDepth == 1 ? TEXT("") : TEXT("s"))
								: TEXT("No undone authoring transaction is available to redo."));
					})
					.OnClicked(this, &SFinareAuthoringSurface::HandleRedoAuthoringTransaction)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(10.0f, 0.0f, 0.0f, 0.0f)
				.VAlign(VAlign_Center)
				[
					SNew(SCheckBox)
					.IsChecked(ECheckBoxState::Checked)
					.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
					{
						bReloadMatchingComponents = State == ECheckBoxState::Checked;
					})
					[
						SNew(STextBlock).Text(LOCTEXT("LiveReload", "Reload Components"))
					]
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				[
					SAssignNew(PathTextBox, SEditableTextBox)
					.HintText(LOCTEXT("PathHint", "Authoring Surface .surface.json path"))
					.OnTextCommitted_Lambda([this](const FText&, ETextCommit::Type CommitType)
					{
						if (CommitType == ETextCommit::OnEnter)
						{
							HandleLoad();
						}
					})
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(6.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("Browse", "Browse..."))
					.OnClicked(this, &SFinareAuthoringSurface::HandleBrowse)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(6.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("Reload", "Reload"))
					.OnClicked(this, &SFinareAuthoringSurface::HandleLoad)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(10.0f, 0.0f, 0.0f, 0.0f)
				.VAlign(VAlign_Center)
				[
					SNew(SCheckBox)
					.IsChecked(ECheckBoxState::Checked)
					.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
					{
						bAutoReload = State == ECheckBoxState::Checked;
					})
					[
						SNew(STextBlock).Text(LOCTEXT("AutoReload", "Auto Reload"))
					]
				]
			]
			+ SVerticalBox::Slot()
			.FillHeight(1.0f)
			[
				SNew(SSplitter)
				+ SSplitter::Slot()
				.Value(0.20f)
				[
					SNew(SBorder)
					.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
					.Padding(0.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						.Padding(10.0f, 8.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot()
							.FillWidth(1.0f)
							.VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("MyScript", "MY SCRIPT"))
								.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
								.ColorAndOpacity(FLinearColor(0.62f, 0.66f, 0.72f))
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							[
								SNew(SButton)
								.Text(LOCTEXT("NewScriptAsset", "+ Asset"))
								.ToolTipText(LOCTEXT(
									"NewScriptAssetTip",
									"Create a C#-owned Script Asset with visual Actor lifecycle hooks through the Workbench transaction."))
								.IsEnabled_Lambda([this]()
								{
									return !bPatchRequestPending &&
									(!WorkbenchSourcePath.IsEmpty() ||
										(!Document.Assets.IsEmpty() &&
											!Document.Assets[0].Span.FilePath.IsEmpty()));
								})
								.OnClicked(this, &SFinareAuthoringSurface::HandleCreateScriptAsset)
							]
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(SSeparator)
						]
						+ SVerticalBox::Slot()
						.FillHeight(0.58f)
						.Padding(3.0f, 4.0f)
						[
							SAssignNew(TreeView, STreeView<FFinareSurfaceTreeItemPtr>)
							.TreeItemsSource(&RootItems)
							.OnGenerateRow(this, &SFinareAuthoringSurface::GenerateTreeRow)
							.OnGetChildren(this, &SFinareAuthoringSurface::GetTreeChildren)
							.OnSelectionChanged(this, &SFinareAuthoringSurface::HandleSelectionChanged)
							.OnMouseButtonDoubleClick(this, &SFinareAuthoringSurface::HandleTreeDoubleClick)
							.SelectionMode(ESelectionMode::Single)
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(SSeparator)
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						.Padding(10.0f, 8.0f, 10.0f, 3.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot()
							.FillWidth(1.0f)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot()
								.AutoHeight()
								[
									SNew(STextBlock)
									.Text(LOCTEXT("NodePalette", "PALETTE"))
									.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
									.ColorAndOpacity(FLinearColor(0.62f, 0.66f, 0.72f))
								]
								+ SVerticalBox::Slot()
								.AutoHeight()
								.Padding(0.0f, 2.0f, 0.0f, 0.0f)
								[
									SNew(STextBlock)
									.Text(this, &SFinareAuthoringSurface::GetNodePaletteContextText)
									.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
									.ColorAndOpacity(FLinearColor(0.45f, 0.49f, 0.54f))
									.Clipping(EWidgetClipping::ClipToBounds)
								]
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.VAlign(VAlign_Top)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("NodePaletteShortcut", "Ctrl+Space"))
								.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
								.ColorAndOpacity(FLinearColor(0.42f, 0.46f, 0.51f))
							]
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						.Padding(6.0f, 2.0f, 6.0f, 4.0f)
						[
							SAssignNew(NodePaletteSearchBox, SSearchBox)
							.HintText(LOCTEXT("NodePaletteSearchHint", "Search nodes, APIs, events..."))
							.OnTextChanged(this, &SFinareAuthoringSurface::HandleNodePaletteSearchChanged)
							.OnTextCommitted(this, &SFinareAuthoringSurface::HandleNodePaletteSearchCommitted)
						]
						+ SVerticalBox::Slot()
						.FillHeight(0.42f)
						.Padding(3.0f, 0.0f, 3.0f, 4.0f)
						[
							SAssignNew(NodePaletteListView, SListView<FFinareNodePaletteItemPtr>)
							.ListItemsSource(&FilteredNodePaletteItems)
							.OnGenerateRow(this, &SFinareAuthoringSurface::GenerateNodePaletteRow)
							.OnMouseButtonDoubleClick(this, &SFinareAuthoringSurface::HandleNodePaletteDoubleClick)
							.SelectionMode(ESelectionMode::Single)
						]
					]
				]
				+ SSplitter::Slot()
				.Value(0.57f)
				[
					SNew(SBorder)
					.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
					.Padding(0.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						.Padding(10.0f, 6.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot()
							.FillWidth(1.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot()
								.AutoHeight()
								[
									SNew(STextBlock)
									.Text_Lambda([this]()
									{
										if (ViewMode == EFinareAuthoringViewMode::Code)
										{
											return FText::FromString(WorkbenchSourcePath.IsEmpty()
												                         ? TEXT("C# Source")
												                         : FPaths::GetCleanFilename(
													                         WorkbenchSourcePath));
										}
										return FText::FromString(
											ActiveFunctionId.IsEmpty()
												? TEXT("Visual Behavior")
												: ActiveFunctionSignature);
									})
									.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
								]
								+ SVerticalBox::Slot()
								.AutoHeight()
								[
									SNew(STextBlock)
									.Text_Lambda([this]()
									{
										if (ViewMode == EFinareAuthoringViewMode::Code)
										{
											return bHasCanonicalSourceSnapshot
												       ? FText::Format(
													       LOCTEXT(
														       "CodeSnapshotStatus",
														       "Canonical workspace snapshot  /  revision {0}  /  {1} characters  /  {2}"),
													       WorkbenchRevision,
													       CodeEditBuffer.Len(),
													       bCodeEditDirty
														       ? LOCTEXT("CodeSnapshotDirty", "unsaved edit")
														       : LOCTEXT("CodeSnapshotClean", "in sync"))
												       : LOCTEXT(
													       "CodeSnapshotPending",
													       "Canonical C# snapshot pending  /  switch or refresh to request the Workbench");
										}
										return FText::Format(
											LOCTEXT("GraphNodeCount",
											        "{0} visual nodes  /  {1} wires  /  Presentation v1"),
											ActiveGraphActionCount,
											GetVisibleGraphEdgeCount());
									})
									.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
									.ColorAndOpacity(FLinearColor(0.48f, 0.52f, 0.58f))
								]
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 8.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SBorder)
								.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
								.Padding(1.0f)
								[
									SNew(SHorizontalBox)
									+ SHorizontalBox::Slot()
									.AutoWidth()
									[
										SNew(SButton)
										.Text(LOCTEXT("GraphViewMode", "Graph"))
										.ToolTipText(LOCTEXT(
											"GraphViewModeTip",
											"Show the visual projection of this Script Asset."))
										.ButtonColorAndOpacity_Lambda([this]()
										{
											return ViewMode == EFinareAuthoringViewMode::Graph
												       ? FSlateColor(FLinearColor(0.10f, 0.36f, 0.64f))
												       : FSlateColor(FLinearColor(0.12f, 0.13f, 0.15f));
										})
										.OnClicked(
											this,
											&SFinareAuthoringSurface::HandleSetViewMode,
											EFinareAuthoringViewMode::Graph)
									]
									+ SHorizontalBox::Slot()
									.AutoWidth()
									[
										SNew(SButton)
										.Text(LOCTEXT("CodeViewMode", "C#"))
										.ToolTipText(LOCTEXT(
											"CodeViewModeTip",
											"Show the exact C# source from the same canonical Workbench snapshot."))
										.ButtonColorAndOpacity_Lambda([this]()
										{
											return ViewMode == EFinareAuthoringViewMode::Code
												       ? FSlateColor(FLinearColor(0.10f, 0.36f, 0.64f))
												       : FSlateColor(FLinearColor(0.12f, 0.13f, 0.15f));
										})
										.OnClicked(
											this,
											&SFinareAuthoringSurface::HandleSetViewMode,
											EFinareAuthoringViewMode::Code)
									]
								]
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 6.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SBox)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.WidthOverride(144.0f)
								[
									SAssignNew(ExtractionNameTextBox, SEditableTextBox)
									.Text(LOCTEXT("DefaultExtractionName", "ExtractedBlock"))
									.HintText(LOCTEXT("ExtractionNameHint", "New method name"))
									.ToolTipText(LOCTEXT(
										"ExtractionNameTip",
										"Name for the private Visual method created from the selected statements."))
								]
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 6.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SButton)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.Text(LOCTEXT("ExtractFunction", "Extract Function"))
								.ToolTipText(LOCTEXT(
									"ExtractFunctionTip",
									"Extract consecutive selected statements into a typed private Visual method; inputs and one optional output are inferred."))
								.IsEnabled(this, &SFinareAuthoringSurface::CanExtractSelectedStatements)
								.OnClicked(this, &SFinareAuthoringSurface::HandleExtractSelectedStatements)
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 6.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SButton)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.Text(LOCTEXT("CollapseScope", "Collapse Scope"))
								.ToolTipText(LOCTEXT(
									"CollapseScopeTip",
									"Wrap two or more consecutive selected statements in one identity-stable C# lexical scope."))
								.IsEnabled(this, &SFinareAuthoringSurface::CanCollapseSelectedStatements)
								.OnClicked(this, &SFinareAuthoringSurface::HandleCollapseSelectedStatements)
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 6.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SButton)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.Text(LOCTEXT("AddComment", "Add Comment"))
								.ToolTipText(LOCTEXT(
									"AddCommentTip",
									"Create a .usgraph-only comment around the selected nodes. Double-click its title to rename it."))
								.IsEnabled_Lambda([this]()
								{
									return GraphEditor.IsValid() && !ActiveFunctionId.IsEmpty();
								})
								.OnClicked(this, &SFinareAuthoringSurface::HandleAddComment)
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 8.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SCheckBox)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.IsChecked_Lambda([this]()
								{
									return bShowCanvasMinimap
										       ? ECheckBoxState::Checked
										       : ECheckBoxState::Unchecked;
								})
								.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
								{
									bShowCanvasMinimap = State == ECheckBoxState::Checked;
									SaveCanvasPreferences();
								})
								.ToolTipText(LOCTEXT(
									"MinimapTip",
									"Show the interactive canvas overview. Click or drag it to navigate."))
								[
									SNew(STextBlock).Text(LOCTEXT("Minimap", "Minimap"))
								]
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.Padding(0.0f, 0.0f, 6.0f, 0.0f)
							.VAlign(VAlign_Center)
							[
								SNew(SButton)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.Text(LOCTEXT("FocusSelection", "Focus Selection"))
								.ToolTipText(LOCTEXT(
									"FocusSelectionTip",
									"Frame the selected nodes (F)."))
								.IsEnabled_Lambda([this]()
								{
									return GraphEditor.IsValid() &&
										!GraphEditor->GetSelectedNodes().IsEmpty();
								})
								.OnClicked(this, &SFinareAuthoringSurface::HandleFocusSelection)
							]
							+ SHorizontalBox::Slot()
							.AutoWidth()
							.VAlign(VAlign_Center)
							[
								SNew(SButton)
								.Visibility_Lambda([this]()
								{
									return ViewMode == EFinareAuthoringViewMode::Graph
										       ? EVisibility::Visible
										       : EVisibility::Collapsed;
								})
								.Text(LOCTEXT("FocusGraph", "Focus All"))
								.ToolTipText(LOCTEXT(
									"FocusGraphTip",
									"Frame every node in the current function (Home)."))
								.OnClicked(this, &SFinareAuthoringSurface::HandleFocusGraph)
							]
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(SSeparator)
						]
						+ SVerticalBox::Slot()
						.FillHeight(1.0f)
						[
							SNew(SWidgetSwitcher)
							.WidgetIndex_Lambda([this]()
							{
								return ViewMode == EFinareAuthoringViewMode::Graph ? 0 : 1;
							})
							+ SWidgetSwitcher::Slot()
							[
								SNew(SOverlay)
								+ SOverlay::Slot()
								[
									SAssignNew(GraphEditor, SGraphEditor)
									.AdditionalCommands(GraphCommands)
									.GraphToEdit(AuthoringGraph.Get())
									.GraphEvents(GraphEvents)
									.Appearance(GraphAppearance)
									.IsEditable_Lambda([this]()
									{
										return !bPatchRequestPending && !bCodeEditDirty;
									})
									.IsEmpty_Lambda([this]()
									{
										return AuthoringGraph.IsValid() && AuthoringGraph->Nodes.IsEmpty();
									})
									.ShowGraphStateOverlay(false)
									.AllowConnectionSlicing(false)
								]
								+ SOverlay::Slot()
								.HAlign(HAlign_Right)
								.VAlign(VAlign_Bottom)
								.Padding(0.0f, 0.0f, 12.0f, 12.0f)
								[
									SNew(SBorder)
									.Visibility_Lambda([this]()
									{
										return bShowCanvasMinimap && AuthoringGraph.IsValid() &&
										       !AuthoringGraph->Nodes.IsEmpty()
											       ? EVisibility::Visible
											       : EVisibility::Collapsed;
									})
									.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
									.Padding(1.0f)
									.ToolTipText(LOCTEXT(
										"CanvasMinimapNavigationTip",
										"Canvas Minimap - click or drag to center the graph view."))
									[
										SNew(SBox)
										.WidthOverride(184.0f)
										.HeightOverride(116.0f)
										[
											SNew(SFinareCanvasMinimap)
											.Owner(this)
										]
									]
								]
							]
							+ SWidgetSwitcher::Slot()
							[
								SNew(SBorder)
								.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
								.Padding(10.0f)
								[
									SNew(SVerticalBox)
									+ SVerticalBox::Slot()
									.AutoHeight()
									.Padding(0.0f, 0.0f, 0.0f, 8.0f)
									[
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot()
										.FillWidth(1.0f)
										.VAlign(VAlign_Center)
										[
											SNew(STextBlock)
											.Text_Lambda([this]()
											{
												return FText::FromString(WorkbenchSourcePath.IsEmpty()
													                         ? TEXT(
														                         "No canonical source snapshot loaded")
													                         : WorkbenchSourcePath);
											})
											.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
											.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f))
											.Clipping(EWidgetClipping::ClipToBounds)
										]
										+ SHorizontalBox::Slot()
										.AutoWidth()
										.Padding(8.0f, 0.0f, 0.0f, 0.0f)
										[
											SNew(SButton)
											.Text(LOCTEXT("ApplyCodeSource", "Preview & Apply"))
											.ToolTipText(LOCTEXT(
												"ApplyCodeSourceTip",
												"Compile this bounded C# buffer, review its semantic/source diff, then atomically publish the confirmed candidate."))
											.ButtonStyle(FAppStyle::Get(), TEXT("PrimaryButton"))
											.IsEnabled_Lambda([this]()
											{
												return bHasCanonicalSourceSnapshot &&
													bCodeEditDirty && !bPatchRequestPending;
											})
											.OnClicked(
												this,
												&SFinareAuthoringSurface::HandleApplyCodeSource)
										]
										+ SHorizontalBox::Slot()
										.AutoWidth()
										.Padding(6.0f, 0.0f, 0.0f, 0.0f)
										[
											SNew(SButton)
											.Text(LOCTEXT("RevertCodeSource", "Revert"))
											.ToolTipText(LOCTEXT(
												"RevertCodeSourceTip",
												"Discard this local C# edit buffer and restore the loaded canonical revision."))
											.IsEnabled_Lambda([this]()
											{
												return bCodeEditDirty && !bPatchRequestPending;
											})
											.OnClicked(
												this,
												&SFinareAuthoringSurface::HandleRevertCodeSource)
										]
										+ SHorizontalBox::Slot()
										.AutoWidth()
										.Padding(6.0f, 0.0f, 0.0f, 0.0f)
										[
											SNew(SButton)
											.Text(LOCTEXT("RefreshCodeSnapshot", "Refresh Snapshot"))
											.ToolTipText(LOCTEXT(
												"RefreshCodeSnapshotTip",
												"Fetch C# and Graph again from one canonical Workbench revision. Revert local edits first."))
											.IsEnabled_Lambda([this]()
											{
												return !bPatchRequestPending && !bCodeEditDirty;
											})
											.OnClicked(
												this,
												&SFinareAuthoringSurface::HandleRefreshSourceSnapshot)
										]
									]
									+ SVerticalBox::Slot()
									.FillHeight(1.0f)
									[
										SNew(SMultiLineEditableTextBox)
										.Text_Lambda([this]()
										{
											return bHasCanonicalSourceSnapshot
												       ? FText::FromString(CodeEditBuffer)
												       : LOCTEXT(
													       "CanonicalSourceUnavailable",
													       "The C# view is bound to the Workbench snapshot, not a second editor buffer.\n\nStart the authoring host, then choose Refresh Snapshot.");
										})
										.IsReadOnly_Lambda([this]()
										{
											return !bHasCanonicalSourceSnapshot || bPatchRequestPending;
										})
										.OnTextChanged(
											this,
											&SFinareAuthoringSurface::HandleCodeTextChanged)
										.AutoWrapText(false)
										.Font(FAppStyle::GetFontStyle(TEXT("MonoFont")))
									]
								]
							]
						]
					]
				]
				+ SSplitter::Slot()
				.Value(0.23f)
				[
					SNew(SBorder)
					.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
					.Padding(0.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						.Padding(10.0f, 8.0f)
						[
							SNew(STextBlock)
							.Text(LOCTEXT("Details", "DETAILS"))
							.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
							.ColorAndOpacity(FLinearColor(0.62f, 0.66f, 0.72f))
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(SSeparator)
						]
						+ SVerticalBox::Slot()
						.FillHeight(1.0f)
						.Padding(10.0f, 8.0f)
						[
							SNew(SScrollBox)
							+ SScrollBox::Slot()
							[
								SAssignNew(InspectorBox, SVerticalBox)
							]
						]
					]
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2.0f, 8.0f, 2.0f, 0.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				[
					SAssignNew(StatusText, STextBlock)
					.Text_Lambda([this]() { return FText::FromString(StatusMessage); })
					.ColorAndOpacity_Lambda([this]()
					{
						return bStatusError
							       ? FSlateColor(FLinearColor(0.95f, 0.28f, 0.22f))
							       : FSlateColor(FLinearColor(0.32f, 0.72f, 0.46f));
					})
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(8.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("RetryNativePublicationFinish", "Retry native finish"))
					.Visibility_Lambda([this]()
					{
						return PendingNativePublication.IsSet() && bPatchRequestPending
							       ? EVisibility::Visible
							       : EVisibility::Collapsed;
					})
					.OnClicked(this, &SFinareAuthoringSurface::HandleRetryNativePublicationFinish)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(8.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("RetryNativePublicationPrepare", "Retry native prepare"))
					.Visibility_Lambda([this]()
					{
						return bNativePublicationPrepareRecoveryPending &&
						       bNativePublicationReservationPending &&
						       !bPatchRequestPending
							       ? EVisibility::Visible
							       : EVisibility::Collapsed;
					})
					.OnClicked(this, &SFinareAuthoringSurface::HandleRetryNativePublicationPrepare)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(8.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("RetryNativePublicationCancel", "Retry native cancel"))
					.Visibility_Lambda([this]()
					{
						return bNativePublicationCancelRecoveryPending &&
						       bNativePublicationReservationPending &&
						       !bPatchRequestPending
							       ? EVisibility::Visible
							       : EVisibility::Collapsed;
					})
					.OnClicked(this, &SFinareAuthoringSurface::HandleRetryNativePublicationCancel)
				]
			]
		]
	];

	RegisterActiveTimer(
		1.0f,
		FWidgetActiveTimerDelegate::CreateSP(
			this,
			&SFinareAuthoringSurface::HandleAutoReload));
	PathTextBox->SetText(FText::FromString(InitialSurfacePath));
	if (InitialSurfacePath.IsEmpty())
	{
		SetStatus(
			TEXT("Select a Finare Data Asset or browse to an Authoring Surface."),
			false);
		RebuildInspector(nullptr);
	}
	else if (!LoadSurface(InitialSurfacePath))
	{
		RebuildInspector(nullptr);
	}
}

SFinareAuthoringSurface::~SFinareAuthoringSurface()
{
	if (FModuleManager::Get().IsModuleLoaded(TEXT("FinareEditor")))
	{
		IFinareEditorModule::Get().OnDailyBuildCompleted().Remove(DailyBuildCompletedHandle);
	}
	PersistCanvasView(true);
	PersistCurrentLayout(true);
}


#undef LOCTEXT_NAMESPACE
