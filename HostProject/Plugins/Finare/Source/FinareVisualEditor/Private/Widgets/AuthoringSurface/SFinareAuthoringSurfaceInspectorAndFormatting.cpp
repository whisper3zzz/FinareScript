#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::RebuildInspector(
	const FFinareSurfaceTreeItemPtr& Item)
{
	InspectorBox->ClearChildren();
	if (!Item.IsValid())
	{
		InspectorBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock)
			.Text(LOCTEXT("EmptyInspector", "Load an Authoring Surface and select an item."))
			.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f))
		];
		return;
	}

	const FFinareAuthoringFunction* ActiveFunction = FindFunction(ActiveFunctionId);
	const FFinareAuthoringAction* ActiveAction =
		ActiveFunction != nullptr && Item->Kind == EFinareSurfaceTreeItemKind::Action
			? ActiveFunction->FindAction(Item->SemanticId)
			: nullptr;
	const FString InspectorSummary = ActiveAction != nullptr
		                                 ? FFinareGraphPresentation::GetNodeSubtitle(*ActiveAction)
		                                 : Item->Detail;

	InspectorBox->AddSlot().AutoHeight()
	[
		SNew(STextBlock)
		.Text(FText::FromString(Item->Label))
		.Font(FAppStyle::GetFontStyle(TEXT("HeadingExtraSmall")))
	];
	InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 14.0f)
	[
		SNew(STextBlock)
		.Text(FText::FromString(InspectorSummary))
		.Visibility(InspectorSummary.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
		.AutoWrapText(true)
		.ColorAndOpacity(FLinearColor(0.68f, 0.7f, 0.74f))
	];

	if ((Item->Kind == EFinareSurfaceTreeItemKind::State ||
			Item->Kind == EFinareSurfaceTreeItemKind::Function) &&
		!Item->SemanticId.IsEmpty())
	{
		if (const FFinareAuthoringAsset* Owner =
			Document.FindDeclarationOwnerAsset(Item->SemanticId))
		{
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
			[
				UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
					TEXT("SOURCE OWNER"),
					FString::Printf(TEXT("%s  ·  %s"), *Owner->QualifiedName, *Owner->AssetPath))
			];
		}
	}

	if (ActiveAction != nullptr)
	{
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(
				TEXT("Action") +
				(ActiveAction->Category.IsEmpty()
					 ? FString()
					 : TEXT("  ·  ") + ActiveAction->Category)))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
			.ColorAndOpacity(FLinearColor(0.48f, 0.53f, 0.60f))
		];
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 12.0f)
		[
			SNew(SExpandableArea)
			.InitiallyCollapsed(true)
			.AreaTitle(LOCTEXT(
				"AdvancedNodeDetails",
				"Advanced Node Details  ·  types, effects, source, IDs, API"))
			.Padding(FMargin(8.0f, 6.0f))
			.BodyContent()
			[
				BuildAdvancedNodeDetails(Item, *ActiveAction)
			]
		];
	}
	else
	{
		InspectorBox->AddSlot().AutoHeight()
		[
			UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
				TEXT("KIND"),
				GetKindLabel(Item->Kind) +
				(Item->Category.IsEmpty() ? FString() : TEXT("  ·  ") + Item->Category) +
				(Item->GraphKind.IsEmpty() ? FString() : TEXT("  ·  ") + Item->GraphKind))
		];
		if (!Item->SemanticId.IsEmpty())
		{
			InspectorBox->AddSlot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f)
				[
					UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorValue(
						TEXT("SEMANTIC ID"), Item->SemanticId)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SButton)
					.Text(LOCTEXT("CopyId", "Copy ID"))
					.OnClicked(this, &SFinareAuthoringSurface::HandleCopyId, Item->SemanticId)
				]
			];
		}
		if (Item->Span.IsValid())
		{
			InspectorBox->AddSlot().AutoHeight()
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
					.Text(LOCTEXT("OpenSource", "Open Source"))
					.OnClicked(this, &SFinareAuthoringSurface::HandleOpenSource, Item->Span)
				]
			];
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 14.0f)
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
	}

	if (Item->Kind == EFinareSurfaceTreeItemKind::Asset)
	{
		const FFinareAuthoringAsset* Asset = FindAsset(Item->SemanticId);
		if (Asset != nullptr)
		{
			TSharedPtr<SEditableTextBox> AssetPathEditor;
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 8.0f)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("AssetDeclarationAuthoring", "SCRIPT ASSET AUTHORING"))
				.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
			];
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
				.Padding(8.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorLabel(
							TEXT("ENGINE-FACING ASSET PATH"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f, 0.0f, 8.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f)
						[
							SAssignNew(AssetPathEditor, SEditableTextBox)
							.Text(FText::FromString(Asset->AssetPath))
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("ApplyAssetPath", "Preview Path"))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandleUpdateScriptAssetPath,
								Asset->Id,
								AssetPathEditor)
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.Text(LOCTEXT("AddAssetState", "+ State"))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandleAddState,
								Asset->Id)
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("AddAssetFunction", "+ Function"))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandleAddFunction,
								Asset->Id)
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.Text(LOCTEXT("RemoveScriptAsset", "Remove Asset"))
							.ToolTipText(LOCTEXT(
								"RemoveScriptAssetTip",
								"Preview removal of the complete C# Script Asset type before any source write."))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandleRemoveScriptAsset,
								Asset->Id)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 10.0f, 0.0f, 0.0f)
					[
						([&]() -> TSharedRef<SWidget>
						{
							FFinareClassBindingDeclaration Binding;
							const bool bEditableBinding = FindClassBinding(Asset->Id, Binding) &&
								(Binding.Kind == TEXT("Actor") || Binding.Kind == TEXT("ActorComponent"));
							if (!bEditableBinding)
							{
								return SNew(SWidgetSwitcher)
									.Visibility(EVisibility::Collapsed);
							}
							TSharedPtr<SEditableTextBox> BaseClassEditor;
							const FString CurrentBase = Binding.BaseClassPath.IsSet()
								                            ? Binding.BaseClassPath.GetValue()
								                            : FString();
							return SNew(SBorder)
								.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
								.Padding(8.0f)
								[
									SNew(SVerticalBox)
									+ SVerticalBox::Slot().AutoHeight()
									[
										UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorLabel(
											TEXT("NATIVE BASE CLASS (/Script/... or /Game/..._C)"))
									]
									+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f, 0.0f, 0.0f)
									[
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().FillWidth(1.0f)
										[
											SAssignNew(BaseClassEditor, SEditableTextBox)
											.Text(FText::FromString(CurrentBase))
											.HintText(LOCTEXT("NativeBaseClassHint", "/Script/Engine.Actor"))
										]
										+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
										[
											SNew(SButton)
											.Text(LOCTEXT("ApplyNativeBaseClass", "Preview Base"))
											.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
											.OnClicked(
												this,
												&SFinareAuthoringSurface::HandleUpdateScriptClassBase,
												Asset->Id,
												Binding,
												BaseClassEditor)
										]
										+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
										[
											SNew(SButton)
											.Text(LOCTEXT("ClearNativeBaseClass", "Clear"))
											.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
											.OnClicked_Lambda(
												[this, AssetId = Asset->Id, Binding, BaseClassEditor]() mutable
												{
													BaseClassEditor->SetText(FText::GetEmpty());
													return HandleUpdateScriptClassBase(
														AssetId, Binding, BaseClassEditor);
												})
										]
									]
								];
						}())
					]
				]
			];

			const auto HasFunction = [Asset](const TCHAR* Name)
			{
				return Asset->Functions.ContainsByPredicate([Name](
					const FFinareAuthoringFunction& Function)
					{
						return Function.Name == Name;
					});
			};
			const bool bHasAnyActorLifecycle = HasFunction(TEXT("OnBeginPlay")) ||
				HasFunction(TEXT("OnTick")) || HasFunction(TEXT("OnEndPlay"));
			if (bHasAnyActorLifecycle &&
				(!HasFunction(TEXT("OnBeginPlay")) || !HasFunction(TEXT("OnTick")) ||
					!HasFunction(TEXT("OnEndPlay"))))
			{
				InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
				[
					SNew(SBorder)
					.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
					.Padding(8.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							UE::Finare::AuthoringSurface::Slate::Private::MakeInspectorLabel(
								TEXT("ACTOR LIFECYCLE HOOKS"))
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 5.0f, 0.0f, 0.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton)
								.Text(LOCTEXT("AddBeginPlayHook", "+ BeginPlay"))
								.Visibility(HasFunction(TEXT("OnBeginPlay"))
									            ? EVisibility::Collapsed
									            : EVisibility::Visible)
								.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
								.OnClicked(
									this,
									&SFinareAuthoringSurface::HandleAddLifecycleHook,
									Asset->Id,
									FString(TEXT("beginPlay")))
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f)
							[
								SNew(SButton)
								.Text(LOCTEXT("AddTickHook", "+ Tick"))
								.Visibility(HasFunction(TEXT("OnTick"))
									            ? EVisibility::Collapsed
									            : EVisibility::Visible)
								.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
								.OnClicked(
									this,
									&SFinareAuthoringSurface::HandleAddLifecycleHook,
									Asset->Id,
									FString(TEXT("tick")))
							]
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton)
								.Text(LOCTEXT("AddEndPlayHook", "+ EndPlay"))
								.Visibility(HasFunction(TEXT("OnEndPlay"))
									            ? EVisibility::Collapsed
									            : EVisibility::Visible)
								.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
								.OnClicked(
									this,
									&SFinareAuthoringSurface::HandleAddLifecycleHook,
									Asset->Id,
									FString(TEXT("endPlay")))
							]
						]
					]
				];
			}
		}
	}
	else if (Item->Kind == EFinareSurfaceTreeItemKind::State)
	{
		if (const FFinareAuthoringState* State = FindState(Item->SemanticId))
		{
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 10.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.Text(LOCTEXT("EditScriptState", "Edit State..."))
					.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
					.OnClicked(
						this,
						&SFinareAuthoringSurface::HandleEditState,
						State->Id)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("RemoveScriptState", "Remove State"))
					.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
					.OnClicked(
						this,
						&SFinareAuthoringSurface::HandleRemoveState,
						State->Id)
				]
			];
		}
	}
	else if (Item->Kind == EFinareSurfaceTreeItemKind::Function)
	{
		if (const FFinareAuthoringFunction* Function = FindFunction(Item->SemanticId))
		{
			const bool bGeneratedSignature =
				IsEventFunction(*Function) || IsLifecycleFunction(*Function);
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 10.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.Text(LOCTEXT("EditVisualFunction", "Edit Function..."))
					.Visibility(bGeneratedSignature
						            ? EVisibility::Collapsed
						            : EVisibility::Visible)
					.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
					.OnClicked(
						this,
						&SFinareAuthoringSurface::HandleEditFunction,
						Function->Id)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f)
				[
					SNew(SButton)
					.Text(IsEventFunction(*Function)
						      ? LOCTEXT("RemoveEventEntry", "Remove Event Entry")
						      : LOCTEXT("RemoveVisualFunction", "Remove Function"))
					.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
					.OnClicked(
						this,
						&SFinareAuthoringSurface::HandleRemoveFunction,
						Function->Id)
				]
			];
		}
	}

	const FFinareAuthoringRegion* ActiveRegion =
		ActiveFunction != nullptr && Item->Kind == EFinareSurfaceTreeItemKind::Region
			? ActiveFunction->FindRegion(Item->SemanticId)
			: nullptr;
	const FFinareAuthoringRegion* ActiveRegionParent =
		ActiveFunction != nullptr && ActiveRegion != nullptr
			? ActiveFunction->FindRegion(ActiveRegion->ParentRegionId)
			: nullptr;
	if (ActiveFunction != nullptr && ActiveAction != nullptr)
	{
		TArray<const FFinareAuthoringEdge*> InputEdges;
		for (const FFinareAuthoringPort& Port : ActiveAction->Ports)
		{
			if (!Port.IsInput() || Port.IsControl())
			{
				continue;
			}
			if (const FFinareAuthoringEdge* Edge = ActiveFunction->Edges.FindByPredicate(
				[ActiveAction, &Port](const FFinareAuthoringEdge& Candidate)
				{
					return Candidate.Kind == TEXT("data") &&
						Candidate.ToNode == ActiveAction->Id &&
						Candidate.ToPort == Port.Name;
				}))
			{
				InputEdges.Add(Edge);
			}
		}

		if (!InputEdges.IsEmpty())
		{
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 8.0f)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("PinAuthoring", "PIN AUTHORING"))
				.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
			];
		}
		for (const FFinareAuthoringEdge* Edge : InputEdges)
		{
			const FFinareAuthoringPort* Port =
				ActiveAction->FindPort(Edge->ToPort, TEXT("input"));
			const FFinareAuthoringAction* Source =
				ActiveFunction->FindAction(Edge->FromNode);
			if (Port == nullptr || Source == nullptr)
			{
				continue;
			}

			const FString CurrentValue = Source->GraphKind == TEXT("literal")
				                             ? Source->Properties.FindRef(TEXT("value"))
				                             : FString();
			const FString SourceText = FString::Printf(
				TEXT("%s  ·  %s  ·  source %s"),
				*Port->Name,
				*Port->TypeDisplayName,
				*(Source->Summary.IsEmpty() ? Source->Title : Source->Summary));
			TSharedPtr<SEditableTextBox> ValueEditor;
			TSharedPtr<SEditableTextBox> NameEditor;
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
				.Padding(8.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text(FText::FromString(SourceText))
						.AutoWrapText(true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f)
						[
							SAssignNew(ValueEditor, SEditableTextBox)
							.Text(FText::FromString(CurrentValue))
							.HintText(LOCTEXT("PinLiteralHint", "C# literal, e.g. 42, 1.0f, false, \"text\""))
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("ApplyPinValue", "Set Value"))
							.ToolTipText(LOCTEXT(
								"ApplyPinValueTip",
								"Replace this exact compiler-owned input edge with a type-checked C# literal."))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandleApplyDataInputValue,
								ActiveAction->Id,
								Port->Name,
								ValueEditor)
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("ResetPinValue", "Reset"))
							.ToolTipText(LOCTEXT(
								"ResetPinValueTip",
								"Replace this input with its bounded typed default value."))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandleResetDataInputValue,
								ActiveAction->Id,
								Port->Name)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f)
						[
							SAssignNew(NameEditor, SEditableTextBox)
							.Text(FText::FromString(
								UE::Finare::AuthoringSurface::Slate::Private::
								SuggestPromotedLocalName(*ActiveFunction, *Port)))
							.HintText(LOCTEXT("PromotedLocalNameHint", "local name"))
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("PromotePinToLocal", "Promote to Local"))
							.ToolTipText(LOCTEXT(
								"PromotePinToLocalTip",
								"Introduce a typed local immediately before the containing statement and replace this source expression with the local reference."))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(
								this,
								&SFinareAuthoringSurface::HandlePromoteDataInput,
								ActiveAction->Id,
								Port->Name,
								NameEditor)
						]
					]
				]
			];
		}
	}
	if (ActiveRegion != nullptr && ActiveRegion->Kind == TEXT("block") &&
		ActiveRegionParent != nullptr && ActiveRegionParent->Kind != TEXT("function"))
	{
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 10.0f)
		[
			SNew(SButton)
			.Text(LOCTEXT("ExpandLexicalScope", "Expand Scope"))
			.ToolTipText(LOCTEXT(
				"ExpandLexicalScopeTip",
				"Move this lexical scope's statements back into its parent as one Workbench transaction."))
			.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
			.OnClicked(
				this,
				&SFinareAuthoringSurface::HandleExpandBlockRegion,
				ActiveRegion->Id)
		];
	}
	if (ActiveFunction != nullptr && ActiveAction != nullptr &&
		ActiveAction->GraphKind == TEXT("switch"))
	{
		TSharedPtr<SEditableTextBox> LabelEditor;
		const bool bHasDefault =
			ActiveAction->Properties.FindRef(TEXT("hasDefault")) == TEXT("true");
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 8.0f)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("SwitchSections", "SWITCH SECTIONS"))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		];
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(8.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(LOCTEXT(
						"SwitchPatternHelp",
						"Pattern: 0, > 10, int value, var value, _, not ..., (...), and/or; optional 'when boolParameter'."))
					.AutoWrapText(true)
					.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
					.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f)
					[
						SAssignNew(LabelEditor, SEditableTextBox)
						.Text(FText::FromString(
							UE::Finare::AuthoringSurface::Slate::Private::
							SuggestSwitchCaseLabel(*ActiveFunction, *ActiveAction)))
						.HintText(LOCTEXT("SwitchCaseHint", "case pattern"))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("AddSwitchCase", "Add Case"))
						.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
						.OnClicked(
							this,
							&SFinareAuthoringSurface::HandleAddSwitchSection,
							ActiveAction->Id,
							LabelEditor,
							false)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("AddSwitchDefault", "Add Default"))
						.IsEnabled_Lambda([this, bHasDefault]()
						{
							return !bPatchRequestPending && !bHasDefault;
						})
						.OnClicked(
							this,
							&SFinareAuthoringSurface::HandleAddSwitchSection,
							ActiveAction->Id,
							LabelEditor,
							true)
					]
				]
			]
		];
	}
	else if (ActiveFunction != nullptr && ActiveAction != nullptr &&
		ActiveAction->GraphKind == TEXT("switchCase"))
	{
		TSharedPtr<SEditableTextBox> LabelEditor;
		FString CurrentLabel = ActiveAction->Properties.FindRef(TEXT("displayText"));
		if (CurrentLabel.StartsWith(TEXT("case ")))
		{
			CurrentLabel.RightChopInline(5);
		}
		if (CurrentLabel.EndsWith(TEXT(":")))
		{
			CurrentLabel.LeftChopInline(1);
		}
		if (CurrentLabel.IsEmpty())
		{
			CurrentLabel = ActiveAction->Properties.FindRef(TEXT("isDefault")) == TEXT("true")
				               ? TEXT("default")
				               : ActiveAction->Properties.FindRef(TEXT("patternText"));
		}

		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 8.0f)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("SwitchSectionEdit", "SWITCH SECTION"))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		];
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(8.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(LabelEditor, SEditableTextBox)
					.Text(FText::FromString(CurrentLabel))
					.HintText(LOCTEXT("SwitchSectionLabelHint", "case pattern or default"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.Text(LOCTEXT("ApplySwitchLabel", "Apply Label"))
						.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
						.OnClicked(
							this,
							&SFinareAuthoringSurface::HandleReplaceSwitchSection,
							ActiveAction->Id,
							LabelEditor)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("MoveSwitchSectionUp", "Move Up"))
						.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
						.OnClicked(
							this,
							&SFinareAuthoringSurface::HandleMoveSwitchSection,
							ActiveAction->Id,
							-1)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("MoveSwitchSectionDown", "Move Down"))
						.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
						.OnClicked(
							this,
							&SFinareAuthoringSurface::HandleMoveSwitchSection,
							ActiveAction->Id,
							1)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.Text(LOCTEXT("DeleteSwitchSection", "Delete Section"))
						.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
						.OnClicked(
							this,
							&SFinareAuthoringSurface::HandleDeleteSwitchSection,
							ActiveAction->Id)
					]
				]
			]
		];
	}

	if (!Item->Edits.IsEmpty())
	{
		InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 8.0f)
		[
			SNew(STextBlock)
			.Text(LOCTEXT("SemanticEdits", "SEMANTIC EDITS"))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		];
		for (const FFinareAuthoringEdit& Edit : Item->Edits)
		{
			TSharedPtr<SEditableTextBox> ValueEditor;
			const FString Options = Edit.Options.IsEmpty()
				                        ? FString()
				                        : FString::Printf(
					                        TEXT("Options: %s"), *FString::Join(Edit.Options, TEXT("  ")));
			InspectorBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
				.Padding(8.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock).Text(FText::FromString(Edit.Label))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 5.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(Options))
						.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
						.ColorAndOpacity(FLinearColor(0.55f, 0.58f, 0.62f))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f)
						[
							SAssignNew(ValueEditor, SEditableTextBox)
							.Text(FText::FromString(Edit.CurrentValue))
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("CopyPatch", "Copy Patch"))
							.ToolTipText(LOCTEXT("CopyPatchTip",
							                     "Copy a typed semantic-patch v0.28 payload using this value."))
							.OnClicked(this, &SFinareAuthoringSurface::HandleCopyPatch, Edit, ValueEditor)
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.Text(LOCTEXT("ApplyPatch", "Apply & Reload"))
							.ToolTipText(LOCTEXT(
								"ApplyPatchTip",
								"Submit the typed patch to the transactional Workbench and reload matching components."))
							.IsEnabled_Lambda([this]() { return !bPatchRequestPending; })
							.OnClicked(this, &SFinareAuthoringSurface::HandleApplyPatch, Edit, ValueEditor)
						]
					]
				]
			];
		}
	}
}

void SFinareAuthoringSurface::SetStatus(FString Message, bool bError)
{
	StatusMessage = MoveTemp(Message);
	bStatusError = bError;
}

FString SFinareAuthoringSurface::ResolveSourcePath(const FString& SourcePath) const
{
	TArray<FString> Candidates;
	if (!FPaths::IsRelative(SourcePath))
	{
		Candidates.Add(SourcePath);
	}
	else
	{
		Candidates.Add(FPaths::Combine(FPaths::ProjectDir(), SourcePath));
		Candidates.Add(FPaths::Combine(FPaths::ProjectDir(), TEXT(".."), SourcePath));
		if (!LoadedSurfacePath.IsEmpty())
		{
			Candidates.Add(FPaths::Combine(FPaths::GetPath(LoadedSurfacePath), SourcePath));
		}
	}
	for (FString Candidate : Candidates)
	{
		Candidate = FPaths::ConvertRelativePathToFull(Candidate);
		FPaths::NormalizeFilename(Candidate);
		if (IFileManager::Get().FileExists(*Candidate))
		{
			return Candidate;
		}
	}
	return FString();
}

FString SFinareAuthoringSurface::BuildSourcePreview(
	const FFinareAuthoringSpan& Span) const
{
	const FString Path = ResolveSourcePath(Span.FilePath);
	FString Source;
	if (Path.IsEmpty() || !FFileHelper::LoadFileToString(Source, *Path))
	{
		return FString::Printf(TEXT("Source preview unavailable\n%s"), *Span.ToDisplayString());
	}
	TArray<FString> Lines;
	Source.ParseIntoArrayLines(Lines, false);
	const int32 FirstLine = FMath::Max(1, Span.StartLine - 2);
	const int32 LastLine = FMath::Min(Lines.Num(), FMath::Max(Span.EndLine, Span.StartLine) + 2);
	TArray<FString> Preview;
	for (int32 Line = FirstLine; Line <= LastLine; ++Line)
	{
		Preview.Add(FString::Printf(
			TEXT("%s %4d  %s"),
			Line >= Span.StartLine && Line <= Span.EndLine ? TEXT(">") : TEXT(" "),
			Line,
			*Lines[Line - 1]));
	}
	return FString::Join(Preview, TEXT("\n"));
}

FString SFinareAuthoringSurface::BuildFunctionSignature(
	const FFinareAuthoringFunction& Function) const
{
	TArray<FString> Parameters;
	for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
	{
		Parameters.Add(Parameter.TypeMetadataName + TEXT(" ") + Parameter.Name);
	}
	return FString::Printf(
		TEXT("%s(%s) -> %s"),
		*Function.Name,
		*FString::Join(Parameters, TEXT(", ")),
		*Function.ReturnTypeMetadataName);
}

FString SFinareAuthoringSurface::GetKindLabel(
	EFinareSurfaceTreeItemKind Kind)
{
	switch (Kind)
	{
	case EFinareSurfaceTreeItemKind::Asset: return TEXT("SCRIPT ASSET");
	case EFinareSurfaceTreeItemKind::Group: return TEXT("GROUP");
	case EFinareSurfaceTreeItemKind::State: return TEXT("STATE");
	case EFinareSurfaceTreeItemKind::Function: return TEXT("FUNCTION");
	case EFinareSurfaceTreeItemKind::Region: return TEXT("REGION");
	case EFinareSurfaceTreeItemKind::Action: return TEXT("ACTION");
	default: return TEXT("ITEM");
	}
}

FSlateColor SFinareAuthoringSurface::GetKindColor(
	EFinareSurfaceTreeItemKind Kind)
{
	switch (Kind)
	{
	case EFinareSurfaceTreeItemKind::Asset: return FLinearColor(0.2f, 0.55f, 0.95f);
	case EFinareSurfaceTreeItemKind::State: return FLinearColor(0.65f, 0.38f, 0.92f);
	case EFinareSurfaceTreeItemKind::Function: return FLinearColor(0.15f, 0.72f, 0.62f);
	case EFinareSurfaceTreeItemKind::Region: return FLinearColor(0.95f, 0.62f, 0.18f);
	case EFinareSurfaceTreeItemKind::Action: return FLinearColor(0.88f, 0.32f, 0.34f);
	default: return FLinearColor(0.42f, 0.45f, 0.5f);
	}
}

#undef LOCTEXT_NAMESPACE
