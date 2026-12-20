#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::SubmitAuthoringTransaction(
	FString Payload,
	FString Url,
	FString Activity,
	FString TransactionId,
	FString GroupId,
	bool bPublishesRuntime)
{
	if (bNativePublicationReservationPending)
	{
		SetStatus(
			TEXT(
				"A native publication reservation is awaiting a verified finish or cancel; retry that recovery action before submitting another transaction."),
			true);
		return;
	}
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("An authoring transaction is already in flight; wait for it to finish."), true);
		return;
	}
	if (Url.IsEmpty())
	{
		SetStatus(TEXT("Enter a Workbench loopback URL before applying a patch."), true);
		return;
	}
	const bool bSourceTextTransaction = Url.EndsWith(
		TEXT("/api/authoring/source-text"),
		ESearchCase::CaseSensitive);
	if (bCodeEditDirty && !bSourceTextTransaction)
	{
		SetStatus(
			TEXT("Apply or revert the unsaved C# buffer before starting another authoring transaction."),
			true);
		return;
	}
	if (bPublishesRuntime && !PersistCurrentLayout(true))
	{
		return;
	}

	if (TransactionId.IsEmpty())
	{
		TransactionId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	}
	if (GroupId.IsEmpty() && !ActiveAuthoringGroupId.IsEmpty())
	{
		GroupId = ActiveAuthoringGroupId;
	}
	PendingAuthoringTransaction = FFinarePendingAuthoringTransaction{
		MoveTemp(Payload),
		MoveTemp(Url),
		MoveTemp(Activity),
		MoveTemp(TransactionId),
		MoveTemp(GroupId),
		bPublishesRuntime,
	};
	PendingNativePublicationContext.Reset();
	PendingNativePublicationContextCaptureError.Reset();
	FString InitialContextError;
	if (!CaptureNativePublicationContext(InitialContextError))
	{
		PendingNativePublicationContextCaptureError = MoveTemp(InitialContextError);
	}
	bHasAuthoringFailure = false;
	RebuildDiagnosticsPanel();
	if (FFinareAuthoringWorkbench::BuildPreviewUrl(
		PendingAuthoringTransaction->Url).IsEmpty())
	{
		DispatchAuthoringRequest(FString());
	}
	else
	{
		DispatchAuthoringPreview();
	}
}

void SFinareAuthoringSurface::HandlePreviewResponse(
	bool bRequestSucceeded,
	int32 StatusCode,
	FString ResponseJson)
{
	bPatchRequestPending = false;
	if (!bRequestSucceeded || StatusCode < 200 || StatusCode >= 300)
	{
		PendingNodePaletteActionId.Reset();
		HandleAuthoringFailure(
			bRequestSucceeded,
			StatusCode,
			ResponseJson,
			TEXT("The Workbench preview request failed; verify that the authoring host is running."));
		return;
	}

	FFinareAuthoringPreviewResult Preview;
	FString Error;
	if (!FFinareAuthoringWorkbench::ParsePreviewResponse(
		ResponseJson,
		Preview,
		Error))
	{
		PendingAuthoringTransaction.Reset();
		PendingNodePaletteActionId.Reset();
		SetStatus(MoveTemp(Error), true);
		return;
	}
	if (!PendingAuthoringTransaction.IsSet() ||
		Preview.TransactionId != PendingAuthoringTransaction->TransactionId)
	{
		PendingAuthoringTransaction.Reset();
		PendingNodePaletteActionId.Reset();
		SetStatus(TEXT("The Workbench preview does not match the pending transaction identity."), true);
		return;
	}

	if (!ShowDiffPreview(Preview))
	{
		const FString Activity = PendingAuthoringTransaction->Activity;
		PendingAuthoringTransaction.Reset();
		PendingNodePaletteActionId.Reset();
		SetStatus(
			FString::Printf(
				TEXT(
					"Cancelled '%s' after preview; the preview performed no source, artifact, history, or runtime write."),
				*Activity),
			false);
		return;
	}
	PendingAuthoringPreview = Preview;
	if (PendingNativePublicationContext.IsSet())
	{
		PendingNativePublicationContext->bHasExpectedPreviewRevisions = true;
		PendingNativePublicationContext->ExpectedBaselineRevision = Preview.BaselineRevision;
		PendingNativePublicationContext->ExpectedCandidateRevision = Preview.CandidateRevision;
	}
	if (!Preview.NativeBindingChanges.IsEmpty())
	{
		if (!PendingNativePublicationContext.IsSet())
		{
			PendingAuthoringPreview.Reset();
			PendingAuthoringTransaction.Reset();
			SetStatus(
				PendingNativePublicationContextCaptureError.IsEmpty()
					? TEXT(
						"Native publication preview has no captured owner context; reload the selected Script Asset and retry.")
					: MoveTemp(PendingNativePublicationContextCaptureError),
				true);
			return;
		}
		DispatchNativePublicationPrepare(Preview.PreviewToken);
	}
	else
	{
		DispatchAuthoringRequest(Preview.PreviewToken);
	}
}

bool SFinareAuthoringSurface::CaptureNativePublicationContext(FString& OutError)
{
	OutError.Reset();
	UFinareAsset* ScriptAsset = LoadedScriptAsset.Get();
	if (!IsValid(ScriptAsset) || !ScriptAsset->GeneratedClassPath.IsValid())
	{
		OutError = TEXT("Native publication preview requires the exact loaded Script Asset and generated class path.");
		return false;
	}
	UClass* GeneratedClass = ScriptAsset->GeneratedClassPath.TryLoadClass<UObject>();
	UFinareBlueprint* Blueprint = GeneratedClass != nullptr
		                              ? Cast<UFinareBlueprint>(GeneratedClass->ClassGeneratedBy)
		                              : nullptr;
	if (!IsValid(GeneratedClass) || !IsValid(Blueprint) ||
		Blueprint->GeneratedClass != GeneratedClass || Blueprint->ScriptAsset != ScriptAsset)
	{
		OutError = TEXT("Native publication preview could not resolve the exact generated owner Blueprint.");
		return false;
	}
	FFinareAuthoringWorkbench::FNativePublicationContext Context;
	Context.ScriptAsset = ScriptAsset;
	Context.Blueprint = Blueprint;
	Context.GeneratedClass = GeneratedClass;
	Context.ScriptAssetObjectPath = ScriptAsset->GetPathName();
	Context.ScriptClassId = ScriptAsset->ScriptClassId;
	Context.ScriptTypeName = ScriptAsset->ScriptTypeName;
	Context.GeneratedClassPath = ScriptAsset->GeneratedClassPath.ToString();
	Context.GeneratedOwnerPath = Blueprint->GetPathName();
	Context.NativeParentClassPath = Blueprint->ParentClass != nullptr
		                                ? Blueprint->ParentClass->GetPathName()
		                                : FString();
	PendingNativePublicationContext = MoveTemp(Context);
	return true;
}

bool SFinareAuthoringSurface::ShowDiffPreview(
	const FFinareAuthoringPreviewResult& Preview)
{
	bool bAccepted = false;
	const FString BeforeText =
		UE::Finare::AuthoringSurface::Slate::Private::BuildPreviewSideText(Preview, true);
	const FString AfterText =
		UE::Finare::AuthoringSurface::Slate::Private::BuildPreviewSideText(Preview, false);
	const FString DiagnosticsText =
		UE::Finare::AuthoringSurface::Slate::Private::BuildPreviewDiagnosticsText(Preview);
	const FString SemanticReviewText =
		UE::Finare::AuthoringSurface::Slate::Private::BuildSemanticReviewText(Preview);
	const FString LayoutRoundTripText = Preview.RoundTrip.bLayoutChecked
		                                    ? FString::Printf(
			                                    TEXT(
				                                    "layout %lld nodes + %lld graph comments + %lld routes kept; %lld new nodes unplaced"),
			                                    Preview.RoundTrip.PreservedNodeLayouts,
			                                    Preview.RoundTrip.PreservedGraphComments,
			                                    Preview.RoundTrip.PreservedRoutingHints,
			                                    Preview.RoundTrip.NewUnplacedNodes)
		                                    : FString(TEXT("layout not configured for this Workbench"));
	const FString RoundTripReviewText = FString::Printf(
		TEXT(
			"ROUND-TRIP GUARD  |  stable IDs %lld kept / +%lld / -%lld  |  source comments %lld kept / +%lld / -%lld  |  %s"),
		Preview.RoundTrip.PreservedSemanticIds,
		Preview.RoundTrip.IntroducedSemanticIds,
		Preview.RoundTrip.RetiredSemanticIds,
		Preview.RoundTrip.PreservedSourceComments,
		Preview.RoundTrip.AddedSourceComments,
		Preview.RoundTrip.RemovedSourceComments,
		*LayoutRoundTripText);
	const TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(FText::FromString(FString::Printf(
			TEXT("Finare Diff Preview - %s"),
			Preview.ProposalTitle.IsEmpty() ? *Preview.Description : *Preview.ProposalTitle)))
		.ClientSize(FVector2D(1180.0f, 720.0f))
		.SupportsMaximize(true)
		.SupportsMinimize(false);
	Window->SetContent(
		SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
		.Padding(12.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(FString::Printf(
					TEXT("%s%s  |  revision %lld -> %lld  |  %s"),
					Preview.ProposalId.IsEmpty() ? TEXT("") : TEXT("AI PROPOSAL  |  "),
					Preview.ProposalId.IsEmpty() ? *Preview.Description : *Preview.ProposalId,
					Preview.BaselineRevision,
					Preview.CandidateRevision,
					Preview.bPublishesRuntime
						? TEXT("publishes source + artifacts + runtime")
						: TEXT("stages draft only; runtime unchanged"))))
				.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
			]
			+ SVerticalBox::Slot()
			.FillHeight(0.28f)
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
				.Padding(8.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(FString::Printf(
							TEXT("SEMANTIC REVIEW  |  functions +%lld -%lld ~%lld  |  %lld stable-ID changes"),
							Preview.SemanticSummary.AddedFunctions,
							Preview.SemanticSummary.RemovedFunctions,
							Preview.SemanticSummary.ModifiedFunctions,
							Preview.SemanticSummary.ChangeCount)))
						.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
						.ColorAndOpacity(FLinearColor(0.32f, 0.68f, 0.95f))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 5.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(RoundTripReviewText))
						.AutoWrapText(true)
						.Font(FAppStyle::GetFontStyle(TEXT("SmallFont")))
						.ColorAndOpacity(FLinearColor(0.48f, 0.80f, 0.58f))
					]
					+ SVerticalBox::Slot().FillHeight(1.0f)
					[
						SNew(SMultiLineEditableTextBox)
						.Text(FText::FromString(SemanticReviewText))
						.IsReadOnly(true)
						.Font(FAppStyle::GetFontStyle(TEXT("MonoFont")))
					]
				]
			]
			+ SVerticalBox::Slot()
			.FillHeight(0.72f)
			[
				SNew(SSplitter)
				+ SSplitter::Slot()
				.Value(0.5f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("DiffBefore", "BEFORE"))
						.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
						.ColorAndOpacity(FLinearColor(0.88f, 0.36f, 0.30f))
					]
					+ SVerticalBox::Slot().FillHeight(1.0f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
					[
						SNew(SMultiLineEditableTextBox)
						.Text(FText::FromString(BeforeText))
						.IsReadOnly(true)
						.Font(FAppStyle::GetFontStyle(TEXT("MonoFont")))
					]
				]
				+ SSplitter::Slot()
				.Value(0.5f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("DiffAfter", "AFTER"))
						.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
						.ColorAndOpacity(FLinearColor(0.32f, 0.75f, 0.45f))
					]
					+ SVerticalBox::Slot().FillHeight(1.0f).Padding(4.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SMultiLineEditableTextBox)
						.Text(FText::FromString(AfterText))
						.IsReadOnly(true)
						.Font(FAppStyle::GetFontStyle(TEXT("MonoFont")))
					]
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 8.0f, 0.0f, 0.0f)
			[
				SNew(STextBlock)
				.Visibility(Preview.Diagnostics.IsEmpty()
					            ? EVisibility::Collapsed
					            : EVisibility::Visible)
				.Text(FText::FromString(DiagnosticsText))
				.AutoWrapText(true)
				.ColorAndOpacity(FLinearColor(0.95f, 0.68f, 0.20f))
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Right)
			.Padding(0.0f, 10.0f, 0.0f, 0.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 8.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("CancelDiff", "Cancel"))
					.OnClicked_Lambda([Window]()
					{
						Window->RequestDestroyWindow();
						return FReply::Handled();
					})
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.Text(Preview.bPublishesRuntime
						      ? LOCTEXT("ApplyDiff", "Apply Transaction")
						      : LOCTEXT("StageDiff", "Stage Edit"))
					.ButtonStyle(FAppStyle::Get(), TEXT("PrimaryButton"))
					.OnClicked_Lambda([Window, &bAccepted]()
					{
						bAccepted = true;
						Window->RequestDestroyWindow();
						return FReply::Handled();
					})
				]
			]
		]);
	FSlateApplication::Get().AddModalWindow(Window, SharedThis(this), false);
	return bAccepted;
}

void SFinareAuthoringSurface::ConfigureAuthoringRequest(
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe>& Request,
	const FString& Url,
	const FString& PreviewToken) const
{
	check(PendingAuthoringTransaction.IsSet());
	const FFinarePendingAuthoringTransaction& Transaction =
		PendingAuthoringTransaction.GetValue();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json; charset=utf-8"));
	Request->SetHeader(TEXT("X-Finare-Transaction-Id"), Transaction.TransactionId);
	Request->SetHeader(TEXT("X-Finare-Transaction-Label"), Transaction.Activity);
	if (!Transaction.GroupId.IsEmpty())
	{
		Request->SetHeader(TEXT("X-Finare-Group-Id"), Transaction.GroupId);
	}
	if (WorkbenchRevision > 0)
	{
		Request->SetHeader(
			TEXT("X-Finare-Baseline-Revision"),
			LexToString(WorkbenchRevision));
	}
	if (!PreviewToken.IsEmpty())
	{
		Request->SetHeader(TEXT("X-Finare-Preview-Token"), PreviewToken);
	}
	Request->SetContentAsString(Transaction.Payload);
}

void SFinareAuthoringSurface::DispatchAuthoringPreview()
{
	check(PendingAuthoringTransaction.IsSet());
	const FString PreviewUrl = FFinareAuthoringWorkbench::BuildPreviewUrl(
		PendingAuthoringTransaction->Url);
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	ConfigureAuthoringRequest(Request, PreviewUrl, FString());
	const TWeakPtr<SFinareAuthoringSurface> WeakThis = SharedThis(this);
	Request->OnProcessRequestComplete().BindLambda(
		[WeakThis](FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
			{
				Pinned->HandlePreviewResponse(
					bSucceeded && Response.IsValid(),
					Response.IsValid() ? Response->GetResponseCode() : 0,
					Response.IsValid() ? Response->GetContentAsString() : FString());
			}
		});

	bPatchRequestPending = true;
	SetStatus(
		FString::Printf(
			TEXT("Preparing exact C# diff for %s ..."),
			*PendingAuthoringTransaction->Activity),
		false);
	if (!Request->ProcessRequest())
	{
		bPatchRequestPending = false;
		HandleAuthoringFailure(
			false,
			0,
			FString(),
			TEXT("The Workbench preview request could not be started."));
	}
}

void SFinareAuthoringSurface::DispatchAuthoringRequest(const FString& PreviewToken)
{
	check(PendingAuthoringTransaction.IsSet());
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	ConfigureAuthoringRequest(Request, PendingAuthoringTransaction->Url, PreviewToken);
	const TWeakPtr<SFinareAuthoringSurface> WeakThis = SharedThis(this);
	Request->OnProcessRequestComplete().BindLambda(
		[WeakThis](FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
			{
				Pinned->HandlePatchResponse(
					bSucceeded && Response.IsValid(),
					Response.IsValid() ? Response->GetResponseCode() : 0,
					Response.IsValid() ? Response->GetContentAsString() : FString());
			}
		});

	bPatchRequestPending = true;
	bPendingRequestPublishesRuntime = PendingAuthoringTransaction->bPublishesRuntime &&
	(ActiveAuthoringGroupId.IsEmpty() ||
		PendingAuthoringTransaction->Url.EndsWith(TEXT("/api/authoring/group/commit")));
	SetStatus(
		FString::Printf(
			TEXT("%s via %s ..."),
			*PendingAuthoringTransaction->Activity,
			*PendingAuthoringTransaction->Url),
		false);
	if (!Request->ProcessRequest())
	{
		bPatchRequestPending = false;
		HandleAuthoringFailure(
			false,
			0,
			FString(),
			TEXT("The Workbench HTTP request could not be started."));
	}
}

void SFinareAuthoringSurface::DispatchNativePublicationPrepare(const FString& PreviewToken)
{
	check(PendingAuthoringTransaction.IsSet());
	const UFinareAsset* Asset = LoadedScriptAsset.Get();
	const FString ServerUrl = Asset != nullptr
		                          ? Asset->ResolveAuthoringServerUrl()
		                          : FString();
	const FString Url = FFinareAuthoringWorkbench::BuildNativePrepareUrl(ServerUrl);
	if (Url.IsEmpty())
	{
		HandleNativePublicationPrepareResponse(false, 0, FString());
		return;
	}
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json; charset=utf-8"));
	Request->SetHeader(TEXT("X-Finare-Transaction-Id"), PendingAuthoringTransaction->TransactionId);
	Request->SetHeader(TEXT("X-Finare-Transaction-Label"), PendingAuthoringTransaction->Activity);
	if (PendingAuthoringTransaction->GroupId.IsEmpty() == false)
	{
		Request->SetHeader(TEXT("X-Finare-Group-Id"), PendingAuthoringTransaction->GroupId);
	}
	if (WorkbenchRevision > 0)
	{
		Request->SetHeader(TEXT("X-Finare-Baseline-Revision"), LexToString(WorkbenchRevision));
	}
	Request->SetHeader(TEXT("X-Finare-Preview-Token"), PreviewToken);
	Request->SetContentAsString(TEXT("{}"));
	const TWeakPtr<SFinareAuthoringSurface> WeakThis = SharedThis(this);
#if WITH_DEV_AUTOMATION_TESTS
	if (NativePublicationTestTransport.IsSet())
	{
		bPatchRequestPending = true;
		SetStatus(
			FString::Printf(TEXT("Preparing native publication for %s ..."),
			                *PendingAuthoringTransaction->Activity),
			false);
		const bool bStarted = NativePublicationTestTransport.GetValue()(
			TEXT("POST"),
			Url,
			PendingAuthoringTransaction->TransactionId,
			PreviewToken,
			TEXT("{}"),
			[WeakThis](bool bSucceeded, int32 ResponseCode, FString ResponseJson)
			{
				if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
				{
					Pinned->HandleNativePublicationPrepareResponse(
						bSucceeded,
						ResponseCode,
						MoveTemp(ResponseJson));
				}
			});
		if (!bStarted)
		{
			HandleNativePublicationPrepareResponse(false, 0, FString());
		}
		return;
	}
#endif
	Request->OnProcessRequestComplete().BindLambda(
		[WeakThis](FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
			{
				Pinned->HandleNativePublicationPrepareResponse(
					bSucceeded && Response.IsValid(),
					Response.IsValid() ? Response->GetResponseCode() : 0,
					Response.IsValid() ? Response->GetContentAsString() : FString());
			}
		});
	bPatchRequestPending = true;
	SetStatus(
		FString::Printf(TEXT("Preparing native publication for %s ..."),
		                *PendingAuthoringTransaction->Activity),
		false);
	if (!Request->ProcessRequest())
	{
		HandleNativePublicationPrepareResponse(false, 0, FString());
	}
}

FReply SFinareAuthoringSurface::HandleRetryNativePublicationPrepare()
{
	if (!PendingAuthoringTransaction.IsSet() ||
		!PendingAuthoringPreview.IsSet() ||
		!bNativePublicationReservationPending ||
		!bNativePublicationPrepareRecoveryPending)
	{
		SetStatus(TEXT("There is no native publication prepare recovery to retry."), true);
		return FReply::Handled();
	}
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("The native publication recovery request is still in flight."), true);
		return FReply::Handled();
	}
	DispatchNativePublicationPrepare(PendingAuthoringPreview->PreviewToken);
	return FReply::Handled();
}

void SFinareAuthoringSurface::HandleNativePublicationPrepareResponse(
	bool bRequestSucceeded,
	int32 StatusCode,
	FString ResponseJson)
{
	if (!bRequestSucceeded || StatusCode < 200 || StatusCode >= 300)
	{
		PendingNativePublication.Reset();
		bPatchRequestPending = false;
		bNativePublicationReservationPending = true;
		bNativePublicationPrepareRecoveryPending = true;
		bNativePublicationCancelRecoveryPending = false;
		SetStatus(
			TEXT(
				"The native publication prepare response was uncertain; keep the reservation and retry native prepare."),
			true);
		return;
	}
	FFinareNativePublicationPrepareResult Prepare;
	FString Error;
	const bool bParsed = FFinareAuthoringWorkbench::ParseNativePublicationPrepareResponse(
		ResponseJson,
		Prepare,
		Error);
	const bool bMatchesPendingIdentity =
		bParsed && PendingAuthoringTransaction.IsSet() &&
		PendingAuthoringPreview.IsSet() &&
		Prepare.TransactionId == PendingAuthoringTransaction->TransactionId &&
		Prepare.PreviewToken == PendingAuthoringPreview->PreviewToken;
	if (!bMatchesPendingIdentity ||
		!PendingAuthoringTransaction.IsSet() ||
		!PendingAuthoringPreview.IsSet() ||
		Prepare.BaselineRevision != PendingAuthoringPreview->BaselineRevision ||
		Prepare.CandidateRevision != PendingAuthoringPreview->CandidateRevision)
	{
		if (Error.IsEmpty())
		{
			Error = TEXT("The native publication prepare response does not match the pending authoring transaction.");
		}
		// Keep a same-transaction prepare candidate so a rejected revision
		// response can still be cancelled after the output baseline is
		// proven. Foreign or malformed candidates are never retained.
		if (bMatchesPendingIdentity)
		{
			PendingNativePublication = Prepare;
			bNativePublicationReservationPending = true;
			bNativePublicationPrepareRecoveryPending = false;
		}
		else
		{
			PendingNativePublication.Reset();
			bPatchRequestPending = false;
			bNativePublicationReservationPending = true;
			bNativePublicationPrepareRecoveryPending = true;
			bNativePublicationCancelRecoveryPending = false;
			SetStatus(
				TEXT(
					"The native publication prepare response was malformed or foreign; keep the reservation and retry native prepare."),
				true);
			return;
		}
		// The server reservation is real even though this response was not
		// accepted.  A local success-shaped cancel response is not an ACK;
		// send the cancel request and retain the reservation on transport
		// failure.
		DispatchNativePublicationCancel(Error);
		return;
	}
	PendingNativePublication = Prepare;
	bNativePublicationReservationPending = true;
	bNativePublicationPrepareRecoveryPending = false;
	bNativePublicationCancelRecoveryPending = false;
	if (!ApplyNativePublication(Prepare, Error))
	{
		FString CancelError;
		if (!FFinareAuthoringWorkbench::CanCancelNativePublication(
			Prepare,
			CancelError))
		{
			bPatchRequestPending = false;
			SetStatus(
				FString::Printf(
					TEXT(
						"Native publication failed and its rollback is uncertain; keep the reservation for recovery. %s"),
					*CancelError),
				true);
			bNativePublicationCancelRecoveryPending = true;
			return;
		}
		DispatchNativePublicationCancel(
			Error.IsEmpty()
				? TEXT("Native publication failed after returning to its prepared baseline.")
				: Error);
		return;
	}
	if (!PendingNativePublicationContext.IsSet() ||
		!FFinareAuthoringWorkbench::ValidateNativeCompletionMarker(
			PendingNativePublicationContext.GetValue(),
			Prepare,
			Error))
	{
		SetStatus(
			Error.IsEmpty()
				? TEXT(
					"Native publication was materialized but its durable completion marker could not be resolved; keep the reservation for recovery.")
				: MoveTemp(Error),
			true);
		return;
	}
	DispatchNativePublicationFinish();
}

bool SFinareAuthoringSurface::ApplyNativePublication(
	const FFinareNativePublicationPrepareResult& Prepare,
	FString& OutError)
{
	if (!PendingAuthoringPreview.IsSet() || !PendingNativePublicationContext.IsSet())
	{
		OutError = TEXT("The native publication candidate has no captured owner context or accepted preview.");
		return false;
	}
	return FFinareAuthoringWorkbench::ApplyNativePublication(
		PendingNativePublicationContext.GetValue(),
		Prepare,
		PendingAuthoringPreview->PreviewToken,
		OutError);
}


#undef LOCTEXT_NAMESPACE
