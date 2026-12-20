#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::RequestWorkspaceRefresh(bool bReadDisk, bool bHasFreshRevision)
{
	if (bNativePublicationReservationPending)
	{
		SetStatus(
			TEXT(
				"A native publication reservation is awaiting a verified finish or cancel; resolve it before refreshing the workspace."),
			true);
		return;
	}
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("Wait for the active Workbench request before refreshing."), true);
		return;
	}
	if (bCodeEditDirty)
	{
		SetStatus(
			TEXT("Apply or revert the unsaved C# buffer before refreshing the canonical workspace."),
			true);
		return;
	}
	// Refresh is also the recovery action for a stale client. Fetch the latest
	// revision before importing disk inputs; a concurrent commit still conflicts.
	const bool bImportDisk = bReadDisk && bHasFreshRevision;
	const FString ServerUrl = ServerUrlTextBox.IsValid() ? ServerUrlTextBox->GetText().ToString() : FString();
	const FString Url = bImportDisk
		                    ? FFinareAuthoringWorkbench::BuildRefreshUrl(ServerUrl)
		                    : FFinareAuthoringWorkbench::BuildWorkspaceUrl(ServerUrl);
	if (Url.IsEmpty())
	{
		SetStatus(TEXT("Enter a Workbench loopback URL before refreshing."), true);
		return;
	}

	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(bImportDisk ? TEXT("POST") : TEXT("GET"));
	if (bImportDisk)
	{
		Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
		Request->SetHeader(TEXT("X-Finare-Transaction-Id"), FGuid::NewGuid().ToString(EGuidFormats::Digits));
		if (bHasCanonicalSourceSnapshot)
		{
			Request->SetHeader(TEXT("X-Finare-Baseline-Revision"), LexToString(WorkbenchRevision));
		}
		Request->SetContentAsString(TEXT("{}"));
	}
	const TWeakPtr<SFinareAuthoringSurface> WeakThis = SharedThis(this);
	Request->OnProcessRequestComplete().BindLambda(
		[WeakThis, bFetchBeforeImport = bReadDisk && !bHasFreshRevision](
		FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
			{
				const bool bAdopted = Pinned->HandleWorkspaceRefreshResponse(
					bSucceeded && Response.IsValid(),
					Response.IsValid() ? Response->GetResponseCode() : 0,
					Response.IsValid() ? Response->GetContentAsString() : FString());
				if (bFetchBeforeImport && bAdopted)
				{
					Pinned->RequestWorkspaceRefresh(true, true);
				}
			}
		});
	bPatchRequestPending = true;
	SetStatus(bReadDisk
		          ? TEXT("Reading current project sources and refreshing the Authoring Surface ...")
		          : TEXT("Refreshing the Authoring Surface from the Workbench ..."), false);
	if (!Request->ProcessRequest())
	{
		bPatchRequestPending = false;
		SetStatus(TEXT("The Workbench refresh request could not be started."), true);
	}
}

bool SFinareAuthoringSurface::HandleWorkspaceRefreshResponse(
	bool bRequestSucceeded,
	int32 StatusCode,
	FString ResponseJson)
{
	bPatchRequestPending = false;
	if (!bRequestSucceeded || StatusCode < 200 || StatusCode >= 300)
	{
		HandleAuthoringFailure(
			bRequestSucceeded,
			StatusCode,
			ResponseJson,
			TEXT("The Workbench refresh request failed; verify that the authoring host is running."));
		return false;
	}
	FFinareAuthoringWorkspaceResult Workspace;
	FString Error;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(
		ResponseJson,
		Workspace,
		Error))
	{
		SetStatus(MoveTemp(Error), true);
		return false;
	}
	const int64 Revision = Workspace.Revision;
	const int64 Generation = Workspace.Generation;
	AdoptWorkspace(MoveTemp(Workspace));
	bHasAuthoringFailure = false;
	RebuildDiagnosticsPanel();
	SetStatus(
		FString::Printf(
			TEXT("Refreshed Authoring Surface at revision %lld / generation %lld."),
			Revision,
			Generation),
		false);
	return true;
}

FFinareReloadBatchResult
SFinareAuthoringSurface::ReloadAllScriptClassComponents(
	const FString& ReloadTransactionJson)
{
	return FFinareEditorReload::ReloadAllScriptClassComponents(ReloadTransactionJson);
}

FFinareReloadBatchResult
SFinareAuthoringSurface::ReloadMatchingComponentsForAsset(
	const UFinareAsset* PreferredAsset,
	const FString& LoadedSurfacePath,
	const FString& ReloadTransactionJson)
{
	return FFinareEditorReload::ReloadMatchingComponentsForAsset(
		PreferredAsset,
		LoadedSurfacePath,
		ReloadTransactionJson);
}

void SFinareAuthoringSurface::ReloadMatchingComponents(
	const FString& ReloadTransactionJson,
	int32& OutMatched,
	int32& OutReloaded,
	int32& OutFailed,
	FString& OutObservedReloadTransactionJson)
{
	const FFinareReloadBatchResult Result = ReloadMatchingComponentsForAsset(
		LoadedScriptAsset.Get(),
		LoadedSurfacePath,
		ReloadTransactionJson);
	OutMatched = Result.Matched;
	OutReloaded = Result.Reloaded;
	OutFailed = Result.Failed;
	OutObservedReloadTransactionJson = Result.ObservedReloadTransactionJson;
}

EActiveTimerReturnType SFinareAuthoringSurface::HandleAutoReload(
	double CurrentTime,
	float DeltaTime)
{
	if (bPendingGraphFocus && GraphEditor.IsValid())
	{
		GraphEditor->ZoomToFit(false);
		bPendingGraphFocus = false;
	}
	if (bAutoReload && !LoadedSurfacePath.IsEmpty())
	{
		const FDateTime Timestamp = IFileManager::Get().GetTimeStamp(*LoadedSurfacePath);
		if (Timestamp != FDateTime::MinValue() && Timestamp != LoadedSurfaceTimestamp)
		{
			LoadSurface(LoadedSurfacePath);
		}
	}
	PersistCanvasView(true);
	PersistCurrentLayout(true);
	return EActiveTimerReturnType::Continue;
}

TSharedRef<ITableRow> SFinareAuthoringSurface::GenerateTreeRow(
	FFinareSurfaceTreeItemPtr Item,
	const TSharedRef<STableViewBase>& OwnerTable) const
{
	return SNew(STableRow<FFinareSurfaceTreeItemPtr>, OwnerTable)
		.Padding(FMargin(2.0f, 3.0f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 7.0f, 0.0f)
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush(TEXT("WhiteBrush")))
				.BorderBackgroundColor(GetKindColor(Item->Kind))
				.Padding(FMargin(3.0f, 7.0f))
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(Item->Label))
					.HighlightText(PathTextBox.IsValid() ? PathTextBox->GetText() : FText::GetEmpty())
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(Item->Detail))
					.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
					.ColorAndOpacity(FLinearColor(0.52f, 0.55f, 0.6f))
				]
			]
		];
}

void SFinareAuthoringSurface::GetTreeChildren(
	FFinareSurfaceTreeItemPtr Item,
	TArray<FFinareSurfaceTreeItemPtr>& OutChildren) const
{
	if (Item.IsValid())
	{
		OutChildren.Append(Item->Children);
	}
}

void SFinareAuthoringSurface::HandleSelectionChanged(
	FFinareSurfaceTreeItemPtr Item,
	ESelectInfo::Type SelectInfo)
{
	if (Item.IsValid() && Item->Kind == EFinareSurfaceTreeItemKind::Function)
	{
		RebuildGraph(Item);
	}
	else if (Item.IsValid() && !ActiveFunctionId.IsEmpty())
	{
		const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId);
		if (Function != nullptr)
		{
			const FString PreviousBlockRegionId = ActiveBlockRegionId;
			for (const FFinareAuthoringRegion& Region : Function->Regions)
			{
				if (Region.Id == Item->SemanticId ||
					Region.DirectStatementIds.Contains(Item->SemanticId))
				{
					ActiveBlockRegionId = Region.Id;
					if (AuthoringGraph.IsValid())
					{
						AuthoringGraph->ActiveBlockRegionId = ActiveBlockRegionId;
					}
					break;
				}
			}
			if (PreviousBlockRegionId != ActiveBlockRegionId)
			{
				RebuildNodePalette(*Function);
			}
		}
	}
	RebuildInspector(Item);
}

void SFinareAuthoringSurface::HandleTreeDoubleClick(
	FFinareSurfaceTreeItemPtr Item)
{
	if (Item.IsValid() && Item->Span.IsValid())
	{
		HandleOpenSource(Item->Span);
	}
}

void SFinareAuthoringSurface::HandleGraphSelectionChanged(
	const FGraphPanelSelectionSet& Selection)
{
	for (UObject* Object : Selection)
	{
		if (const UFinareEdGraphNode* Node = Cast<UFinareEdGraphNode>(Object))
		{
			if (const FFinareAuthoringFunction* Function = FindFunction(ActiveFunctionId))
			{
				const FString PreviousBlockRegionId = ActiveBlockRegionId;
				const FFinareAuthoringAction* Action = Function->FindAction(Node->SemanticId);
				for (const FFinareAuthoringRegion& Region : Function->Regions)
				{
					if (Region.DirectStatementIds.Contains(Node->SemanticId) ||
						(Action != nullptr && Region.Id == Action->RegionId &&
							(Region.Kind == TEXT("block") || Region.Kind == TEXT("then") ||
								Region.Kind == TEXT("else") || Region.Kind == TEXT("loopBody") ||
								Region.Kind == TEXT("switchSection"))))
					{
						ActiveBlockRegionId = Region.Id;
						if (AuthoringGraph.IsValid())
						{
							AuthoringGraph->ActiveBlockRegionId = ActiveBlockRegionId;
						}
						break;
					}
				}
				if (PreviousBlockRegionId != ActiveBlockRegionId)
				{
					RebuildNodePalette(*Function);
				}
			}
			RebuildInspector(FindSurfaceItem(Node->SemanticId));
			return;
		}
	}
}

void SFinareAuthoringSurface::HandleGraphNodeDoubleClicked(UEdGraphNode* Node)
{
	if (const UFinareEdGraphNode* FinareNode = Cast<UFinareEdGraphNode>(Node))
	{
		const FFinareSurfaceTreeItemPtr Item = FindSurfaceItem(FinareNode->SemanticId);
		if (Item.IsValid() && Item->Span.IsValid())
		{
			HandleOpenSource(Item->Span);
		}
	}
}

TSharedRef<ITableRow> SFinareAuthoringSurface::GenerateNodePaletteRow(
	FFinareNodePaletteItemPtr Item,
	const TSharedRef<STableViewBase>& OwnerTable)
{
	check(Item.IsValid());
	return SNew(STableRow<FFinareNodePaletteItemPtr>, OwnerTable)
		.Padding(FMargin(2.0f, 1.0f))
		.ToolTipText(FText::FromString(Item->Action.Tooltip))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 3.0f, 0.0f)
			[
				SNew(SButton)
				.Text_Lambda([Item]()
				{
					return FText::FromString(Item->bFavorite ? TEXT("\u2605") : TEXT("\u2606"));
				})
				.ToolTipText_Lambda([Item]()
				{
					return Item->bFavorite
						       ? LOCTEXT("RemovePaletteFavorite", "Remove from Favorites")
						       : LOCTEXT("AddPaletteFavorite", "Add to Favorites");
				})
				.ContentPadding(FMargin(3.0f, 0.0f))
				.OnClicked(this, &SFinareAuthoringSurface::HandleToggleNodePaletteFavorite, Item)
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(Item->Action.Title))
					.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
					.ColorAndOpacity(Item->Action.bEnabled
						                 ? FSlateColor::UseForeground()
						                 : FSlateColor(FLinearColor(0.42f, 0.44f, 0.48f)))
					.HighlightText_Lambda([this]()
					{
						return FText::FromString(NodePaletteSearchText);
					})
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(Item->Action.Category))
					.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
					.ColorAndOpacity(FLinearColor(0.46f, 0.50f, 0.55f))
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(3.0f, 0.0f)
			[
				SNew(STextBlock)
				.Text_Lambda([Item]()
				{
					if (!Item->Action.bEnabled)
					{
						return LOCTEXT("UnavailablePaletteAction", "UNAVAILABLE");
					}
					if (Item->Action.bDeprecated)
					{
						return LOCTEXT("DeprecatedPaletteAction", "DEPRECATED");
					}
					return Item->Action.bLatent
						       ? LOCTEXT("LatentPaletteAction", "LATENT")
						       : FText::GetEmpty();
				})
				.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
				.ColorAndOpacity(Item->Action.bDeprecated
					                 ? FLinearColor(0.90f, 0.52f, 0.20f)
					                 : FLinearColor(0.48f, 0.62f, 0.82f))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(3.0f, 0.0f)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("RecentPaletteAction", "RECENT"))
				.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
				.ColorAndOpacity(FLinearColor(0.34f, 0.62f, 0.86f))
				.Visibility(Item->RecentRank == INDEX_NONE
					            ? EVisibility::Collapsed
					            : EVisibility::Visible)
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(SButton)
				.Text(LOCTEXT("InsertPaletteAction", "+"))
				.ToolTipText(LOCTEXT(
					"InsertPaletteActionTip",
					"Submit this node through the active Workbench transaction."))
				.IsEnabled_Lambda([this, Item]()
				{
					return !bPatchRequestPending && Item->Action.bEnabled;
				})
				.ContentPadding(FMargin(5.0f, 0.0f))
				.OnClicked(this, &SFinareAuthoringSurface::HandleInsertNodePaletteItem, Item)
			]
		];
}

void SFinareAuthoringSurface::HandleNodePaletteSearchChanged(const FText& Text)
{
	NodePaletteSearchText = Text.ToString();
	RefreshNodePaletteItems();
}

void SFinareAuthoringSurface::HandleNodePaletteSearchCommitted(
	const FText& Text,
	ETextCommit::Type CommitType)
{
	NodePaletteSearchText = Text.ToString();
	if (CommitType == ETextCommit::OnEnter && !FilteredNodePaletteItems.IsEmpty())
	{
		HandleInsertNodePaletteItem(FilteredNodePaletteItems[0]);
	}
}

void SFinareAuthoringSurface::HandleNodePaletteDoubleClick(
	FFinareNodePaletteItemPtr Item)
{
	HandleInsertNodePaletteItem(MoveTemp(Item));
}

FReply SFinareAuthoringSurface::HandleInsertNodePaletteItem(
	FFinareNodePaletteItemPtr Item)
{
	if (!Item.IsValid())
	{
		return FReply::Handled();
	}
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("Wait for the active authoring transaction before placing another node."), true);
		return FReply::Handled();
	}
	if (!Item->Action.bEnabled)
	{
		SetStatus(
			Item->Action.UnavailableReason.IsEmpty()
				? TEXT("This generated API node is unavailable in the active function context.")
				: Item->Action.UnavailableReason,
			true);
		return FReply::Handled();
	}
	HandleNodeCreateRequested(Item->Action.ActionId, FVector2D::ZeroVector);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleToggleNodePaletteFavorite(
	FFinareNodePaletteItemPtr Item)
{
	if (Item.IsValid())
	{
		const bool bFavorite = FFinareNodePaletteModel::ToggleFavorite(
			FavoriteNodePaletteActionIds,
			Item->Action.ActionId);
		SaveNodePalettePreferences();
		RefreshNodePaletteItems();
		SetStatus(
			bFavorite
				? FString::Printf(
					TEXT("Added '%s' to the node Palette favorites."),
					*Item->Action.Title)
				: FString::Printf(
					TEXT("Removed '%s' from the node Palette favorites."),
					*Item->Action.Title),
			false);
	}
	return FReply::Handled();
}


#undef LOCTEXT_NAMESPACE
