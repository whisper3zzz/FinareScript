#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::DispatchNativePublicationFinish()
{
	check(PendingAuthoringTransaction.IsSet());
	check(PendingAuthoringPreview.IsSet());
	const UFinareAsset* Asset = LoadedScriptAsset.Get();
	const FString Url = FFinareAuthoringWorkbench::BuildNativeFinishUrl(
		Asset != nullptr ? Asset->ResolveAuthoringServerUrl() : FString());
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json; charset=utf-8"));
	Request->SetHeader(TEXT("X-Finare-Transaction-Id"), PendingAuthoringTransaction->TransactionId);
	Request->SetHeader(TEXT("X-Finare-Transaction-Label"), PendingAuthoringTransaction->Activity);
	if (WorkbenchRevision > 0)
	{
		Request->SetHeader(TEXT("X-Finare-Baseline-Revision"), LexToString(WorkbenchRevision));
	}
	Request->SetHeader(TEXT("X-Finare-Preview-Token"), PendingAuthoringPreview->PreviewToken);
	Request->SetContentAsString(FString::Printf(
		TEXT("{\"previewToken\":\"%s\",\"succeeded\":true}"),
		*PendingAuthoringPreview->PreviewToken));
	const TWeakPtr<SFinareAuthoringSurface> WeakThis = SharedThis(this);
	Request->OnProcessRequestComplete().BindLambda(
		[WeakThis](FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
			{
				if (!bSucceeded || !Response.IsValid() || Response->GetResponseCode() < 200 ||
					Response->GetResponseCode() >= 300)
				{
					Pinned->SetStatus(
						TEXT(
							"Native publication was applied locally but its completion acknowledgement is uncertain; resolve the reserved transaction before editing again."),
						true);
					return;
				}
				FString MarkerError;
				if (!Pinned->PendingNativePublication.IsSet() ||
					!Pinned->PendingNativePublicationContext.IsSet() ||
					!FFinareAuthoringWorkbench::ValidateNativeCompletionMarker(
						Pinned->PendingNativePublicationContext.GetValue(),
						Pinned->PendingNativePublication.GetValue(),
						MarkerError))
				{
					Pinned->SetStatus(
						MarkerError.IsEmpty()
							? TEXT(
								"Native publication completed but its durable completion marker could not be resolved; keep the reservation for recovery.")
							: MoveTemp(MarkerError),
						true);
					return;
				}
				TSharedPtr<FJsonObject> Root;
				const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(
					Response->GetContentAsString());
				const TSharedPtr<FJsonObject>* Workspace = nullptr;
				if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() ||
					!Root->TryGetObjectField(TEXT("workspace"), Workspace) ||
					Workspace == nullptr || !Workspace->IsValid())
				{
					Pinned->SetStatus(TEXT("Native publication completed but returned no adoptable workspace."), true);
					return;
				}
				FString WorkspaceJson;
				const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&WorkspaceJson);
				if (!FJsonSerializer::Serialize(*Workspace, Writer))
				{
					Pinned->SetStatus(
						TEXT("Native publication completed but its workspace response was invalid."), true);
					return;
				}
				Pinned->PendingNativePublication.Reset();
				Pinned->PendingAuthoringPreview.Reset();
				Pinned->PendingNativePublicationContext.Reset();
				Pinned->PendingNativePublicationContextCaptureError.Reset();
				Pinned->bSkipDailyBuildForNativePublication = true;
				Pinned->HandlePatchResponse(true, 200, MoveTemp(WorkspaceJson));
			}
		});
	SetStatus(TEXT("Finalizing native publication ..."), false);
	if (!Request->ProcessRequest())
	{
		SetStatus(
			TEXT(
				"Native publication was applied locally but its completion acknowledgement is uncertain; resolve the reserved transaction before editing again."),
			true);
	}
}

FReply SFinareAuthoringSurface::HandleRetryNativePublicationFinish()
{
	if (!PendingNativePublication.IsSet() || !PendingAuthoringTransaction.IsSet() ||
		!PendingAuthoringPreview.IsSet())
	{
		SetStatus(TEXT("There is no pending native publication finish to retry."), true);
		return FReply::Handled();
	}
	FString MarkerError;
	if (!PendingNativePublicationContext.IsSet() ||
		!FFinareAuthoringWorkbench::ValidateNativeCompletionMarker(
			PendingNativePublicationContext.GetValue(),
			PendingNativePublication.GetValue(),
			MarkerError))
	{
		SetStatus(
			MarkerError.IsEmpty()
				? TEXT("Native publication completion is not recoverable yet; keep the reservation pending.")
				: MoveTemp(MarkerError),
			true);
		return FReply::Handled();
	}
	DispatchNativePublicationFinish();
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleRetryNativePublicationCancel()
{
	if (!PendingNativePublication.IsSet() ||
		!PendingAuthoringTransaction.IsSet() ||
		!PendingAuthoringPreview.IsSet() ||
		!bNativePublicationReservationPending)
	{
		SetStatus(TEXT("There is no native publication reservation ready for cancellation."), true);
		return FReply::Handled();
	}
	if (bPatchRequestPending)
	{
		SetStatus(TEXT("The native publication recovery request is still in flight."), true);
		return FReply::Handled();
	}
	FString BaselineError;
	if (!FFinareAuthoringWorkbench::CanCancelNativePublication(
		PendingNativePublication.GetValue(),
		BaselineError))
	{
		SetStatus(
			BaselineError.IsEmpty()
				? TEXT("Native publication rollback is not confirmed; keep the reservation pending.")
				: MoveTemp(BaselineError),
			true);
		return FReply::Handled();
	}
	DispatchNativePublicationCancel(
		TEXT("Retrying native publication cancellation after verified rollback."));
	return FReply::Handled();
}

void SFinareAuthoringSurface::DispatchNativePublicationCancel(const FString& ErrorMessage)
{
	check(PendingAuthoringTransaction.IsSet());
	bNativePublicationReservationPending = true;
	bNativePublicationCancelRecoveryPending = true;
	const UFinareAsset* Asset = LoadedScriptAsset.Get();
	const FString Url = FFinareAuthoringWorkbench::BuildNativeCancelUrl(
		Asset != nullptr ? Asset->ResolveAuthoringServerUrl() : FString());
	if (Url.IsEmpty())
	{
		HandleNativePublicationCancel(false, 0, FString(), ErrorMessage);
		return;
	}
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json; charset=utf-8"));
	Request->SetHeader(TEXT("X-Finare-Transaction-Id"), PendingAuthoringTransaction->TransactionId);
	Request->SetHeader(TEXT("X-Finare-Transaction-Label"), PendingAuthoringTransaction->Activity);
	if (WorkbenchRevision > 0)
	{
		Request->SetHeader(TEXT("X-Finare-Baseline-Revision"), LexToString(WorkbenchRevision));
	}
	if (PendingAuthoringPreview.IsSet())
	{
		Request->SetHeader(TEXT("X-Finare-Preview-Token"), PendingAuthoringPreview->PreviewToken);
	}
	Request->SetContentAsString(TEXT("{}"));
	const TWeakPtr<SFinareAuthoringSurface> WeakThis = SharedThis(this);
#if WITH_DEV_AUTOMATION_TESTS
	if (NativePublicationTestTransport.IsSet())
	{
		bPatchRequestPending = true;
		SetStatus(TEXT("Cancelling native publication ..."), false);
		const bool bStarted = NativePublicationTestTransport.GetValue()(
			TEXT("POST"),
			Url,
			PendingAuthoringTransaction->TransactionId,
			PendingAuthoringPreview.IsSet()
				? PendingAuthoringPreview->PreviewToken
				: FString(),
			TEXT("{}"),
			[WeakThis, ErrorMessage](bool bSucceeded, int32 ResponseCode, FString ResponseJson)
			{
				if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
				{
					Pinned->HandleNativePublicationCancel(
						bSucceeded,
						ResponseCode,
						MoveTemp(ResponseJson),
						ErrorMessage);
				}
			});
		if (!bStarted)
		{
			bPatchRequestPending = false;
			HandleNativePublicationCancel(
				false,
				0,
				FString(),
				ErrorMessage);
		}
		return;
	}
#endif
	Request->OnProcessRequestComplete().BindLambda(
		[WeakThis, ErrorMessage](FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			if (const TSharedPtr<SFinareAuthoringSurface> Pinned = WeakThis.Pin())
			{
				Pinned->HandleNativePublicationCancel(
					bSucceeded && Response.IsValid(),
					Response.IsValid() ? Response->GetResponseCode() : 0,
					Response.IsValid() ? Response->GetContentAsString() : FString(),
					ErrorMessage);
			}
		});
	bPatchRequestPending = true;
	SetStatus(TEXT("Cancelling native publication ..."), false);
	if (!Request->ProcessRequest())
	{
		HandleNativePublicationCancel(false, 0, FString(), ErrorMessage);
	}
}

void SFinareAuthoringSurface::HandleNativePublicationCancelResponse(
	bool bRequestSucceeded,
	int32 StatusCode,
	FString ResponseJson,
	FString ErrorMessage)
{
	bNativePublicationReservationPending = true;
	bNativePublicationCancelRecoveryPending = true;
	bPatchRequestPending = false;
	if (!bRequestSucceeded || StatusCode < 200 || StatusCode >= 300)
	{
		HandleAuthoringFailure(
			bRequestSucceeded,
			StatusCode,
			MoveTemp(ResponseJson),
			TEXT("Native publication was rejected and its reservation could not be cancelled."),
			true);
		return;
	}
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ResponseJson);
	const TSharedPtr<FJsonObject>* Prepare = nullptr;
	FString Schema;
	FString State;
	FString TransactionId;
	FString PreparedTransactionId;
	FString PreparedPreviewToken;
	const bool bValidCancelAck =
		FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid() &&
		Root->TryGetStringField(TEXT("schemaVersion"), Schema) &&
		Schema == TEXT("unifiedscript.native-publication-finish/v0.1") &&
		Root->TryGetStringField(TEXT("state"), State) &&
		State == TEXT("cancelled") &&
		Root->TryGetStringField(TEXT("transactionId"), TransactionId) &&
		PendingAuthoringTransaction.IsSet() &&
		TransactionId == PendingAuthoringTransaction->TransactionId &&
		Root->TryGetObjectField(TEXT("prepare"), Prepare) &&
		Prepare != nullptr && Prepare->IsValid() &&
		(*Prepare)->TryGetStringField(TEXT("transactionId"), PreparedTransactionId) &&
		(*Prepare)->TryGetStringField(TEXT("previewToken"), PreparedPreviewToken) &&
		PreparedTransactionId == TransactionId &&
		PendingAuthoringPreview.IsSet() &&
		PreparedPreviewToken == PendingAuthoringPreview->PreviewToken;
	if (!bValidCancelAck)
	{
		const FString ValidationError =
			State == TEXT("adopted")
				? TEXT(
					"Native publication cancel returned an adopted completion; keep the reservation and resolve the completed transaction.")
				: TEXT(
					"Native publication cancel returned a malformed, foreign, or non-cancelled acknowledgement; keep the reservation for recovery.");
		FString AckError = ValidationError;
		if (!ErrorMessage.IsEmpty())
		{
			AckError += TEXT(" ");
			AckError += ErrorMessage;
		}
		HandleAuthoringFailure(
			false,
			StatusCode,
			MoveTemp(ResponseJson),
			MoveTemp(AckError),
			true);
		return;
	}
	PendingNativePublication.Reset();
	PendingAuthoringPreview.Reset();
	PendingNativePublicationContext.Reset();
	PendingNativePublicationContextCaptureError.Reset();
	bNativePublicationReservationPending = false;
	bNativePublicationPrepareRecoveryPending = false;
	bNativePublicationCancelRecoveryPending = false;
	const FString Activity = PendingAuthoringTransaction.IsSet()
		                         ? PendingAuthoringTransaction->Activity
		                         : FString(TEXT("native publication"));
	PendingAuthoringTransaction.Reset();
	SetStatus(
		FString::Printf(TEXT("Cancelled '%s'; no source, artifact, history, or UE package was adopted."),
		                *Activity),
		true);
}

void SFinareAuthoringSurface::HandleNativePublicationCancel(
	bool bRequestSucceeded,
	int32 StatusCode,
	FString ResponseJson,
	FString ErrorMessage)
{
	if (!PendingAuthoringTransaction.IsSet())
	{
		bNativePublicationReservationPending = false;
		bNativePublicationPrepareRecoveryPending = false;
		bNativePublicationCancelRecoveryPending = false;
		bPatchRequestPending = false;
		SetStatus(MoveTemp(ErrorMessage), true);
		return;
	}
	bNativePublicationReservationPending = true;
	bNativePublicationCancelRecoveryPending = true;
	if (bRequestSucceeded && StatusCode >= 200 && StatusCode < 300)
	{
		HandleNativePublicationCancelResponse(
			bRequestSucceeded,
			StatusCode,
			MoveTemp(ResponseJson),
			MoveTemp(ErrorMessage));
		return;
	}
	bPatchRequestPending = false;
	HandleAuthoringFailure(
		bRequestSucceeded,
		StatusCode,
		MoveTemp(ResponseJson),
		MoveTemp(ErrorMessage),
		true);
}

void SFinareAuthoringSurface::HandlePatchResponse(
	bool bRequestSucceeded,
	int32 StatusCode,
	FString ResponseJson)
{
	const bool bPublishedRuntime = bPendingRequestPublishesRuntime;
	const bool bSkipDailyBuild = bSkipDailyBuildForNativePublication;
	bSkipDailyBuildForNativePublication = false;
	const FString CompletedNodePaletteActionId = MoveTemp(PendingNodePaletteActionId);
	PendingNodePaletteActionId.Reset();
	bPatchRequestPending = false;
	bPendingRequestPublishesRuntime = true;
	if (!bRequestSucceeded || StatusCode < 200 || StatusCode >= 300)
	{
		HandleAuthoringFailure(
			bRequestSucceeded,
			StatusCode,
			ResponseJson,
			TEXT("The Workbench loopback request failed; verify that the authoring host is running."));
		return;
	}

	FFinareAuthoringWorkspaceResult Workspace;
	FString Error;
	if (!FFinareAuthoringWorkbench::ParseWorkspaceResponse(
		ResponseJson,
		Workspace,
		Error))
	{
		PendingAuthoringTransaction.Reset();
		SetStatus(MoveTemp(Error), true);
		return;
	}
	const bool bWorkspaceGroupActive = Workspace.Group.bActive;
	const int64 WorkspaceRevision = Workspace.Revision;
	const int64 WorkspaceGeneration = Workspace.Generation;
	const FString ReloadTransactionJson = Workspace.ReloadTransactionJson;
	AdoptWorkspace(MoveTemp(Workspace));
	PendingAuthoringPreview.Reset();
	PendingNativePublication.Reset();
	PendingNativePublicationContext.Reset();
	PendingNativePublicationContextCaptureError.Reset();
	bNativePublicationReservationPending = false;
	bNativePublicationPrepareRecoveryPending = false;
	bNativePublicationCancelRecoveryPending = false;
	PendingAuthoringTransaction.Reset();
	bHasAuthoringFailure = false;
	RebuildDiagnosticsPanel();
	if (!CompletedNodePaletteActionId.IsEmpty())
	{
		RecordNodePaletteUsage(CompletedNodePaletteActionId);
	}
	RebuildTree();

	int32 Matched = 0;
	int32 Reloaded = 0;
	int32 Failed = 0;
	FString ObservedReloadTransactionJson;
	const bool bDailyBuildQueued = bPublishedRuntime && !bSkipDailyBuild &&
		IFinareEditorModule::Get().RequestDailyBuild(
			EFinareDailyBuildReason::GraphPublication,
			bReloadMatchingComponents);
	const TCHAR* DailyBuildStatus = bSkipDailyBuild
		                                ? TEXT("not requested for native publication")
		                                : (bDailyBuildQueued ? TEXT("queued") : TEXT("failed to queue"));
	const FString HistoryPersistenceDetail = HistoryPersistenceMessage.IsEmpty()
		                                         ? FString()
		                                         : FString::Printf(TEXT(" (%s)"), *HistoryPersistenceMessage);
	if (bWorkspaceGroupActive)
	{
		SetStatus(
			FString::Printf(
				TEXT(
					"Grouped draft '%s': %lld staged edit%s at draft revision %lld; source, history, runtime generation %lld, and components are unchanged."),
				*ActiveAuthoringGroupDescription,
				ActiveAuthoringGroupStagedCount,
				ActiveAuthoringGroupStagedCount == 1 ? TEXT("") : TEXT("s"),
				WorkspaceRevision,
				WorkspaceGeneration),
			false);
		return;
	}
	FString CompletionStatus = bPublishedRuntime
		                           ? FString::Printf(
			                           TEXT(
				                           "Applied revision %lld / Workbench generation %lld; history %lld undo / %lld redo; journal %s%s; Surface refreshed; shared daily Build & Reload %s."),
			                           WorkspaceRevision,
			                           WorkspaceGeneration,
			                           UndoAuthoringDepth,
			                           RedoAuthoringDepth,
			                           *HistoryPersistenceState,
			                           *HistoryPersistenceDetail,
			                           DailyBuildStatus)
		                           : FString::Printf(
			                           TEXT(
				                           "Grouped draft discarded; committed revision %lld / Workbench generation %lld remains active; history %lld undo / %lld redo; journal %s%s; Surface restored; %d reload targets matched, %d updated, %d failed."),
			                           WorkspaceRevision,
			                           WorkspaceGeneration,
			                           UndoAuthoringDepth,
			                           RedoAuthoringDepth,
			                           *HistoryPersistenceState,
			                           *HistoryPersistenceDetail,
			                           Matched,
			                           Reloaded,
			                           Failed);
	const FString& TransactionJson = ObservedReloadTransactionJson.IsEmpty()
		                                 ? ReloadTransactionJson
		                                 : ObservedReloadTransactionJson;
	if (!TransactionJson.IsEmpty())
	{
		FFinareReloadTransactionResult ObservedTransaction;
		FString TransactionError;
		if (FFinareAuthoringWorkbench::ParseReloadTransaction(
			TransactionJson,
			ObservedTransaction,
			TransactionError))
		{
			CompletionStatus += TEXT("\n");
			CompletionStatus += ObservedTransaction.ToDisplayString();
			if (Failed > 0 || ObservedTransaction.State == TEXT("restartRequired") ||
				ObservedTransaction.State == TEXT("rolledBack"))
			{
				FFinareEditorDiagnostics::Publish(
					LOCTEXT("ReloadDiagnosticsPage", "Script Class reload"),
					{
						FFinareAuthoringWorkbench::BuildReloadDiagnostic(
							ObservedTransaction,
							WorkbenchSourcePath)
					});
			}
		}
	}
	SetStatus(
		CompletionStatus,
		(bPublishedRuntime && !bSkipDailyBuild && !bDailyBuildQueued) || Failed > 0 ||
		HistoryPersistenceState == TEXT("rejected"));
}

void SFinareAuthoringSurface::AdoptWorkspace(
	FFinareAuthoringWorkspaceResult Workspace)
{
	WorkbenchSourcePath = MoveTemp(Workspace.SourcePath);
	WorkbenchSourceText = MoveTemp(Workspace.SourceText);
	WorkbenchScriptAssetsJson = MoveTemp(Workspace.ScriptAssetsJson);
	CodeEditBuffer = WorkbenchSourceText;
	bHasCanonicalSourceSnapshot = true;
	bCodeEditDirty = false;
	Document = MoveTemp(Workspace.Surface);
	WorkbenchRevision = Workspace.Revision;
	bCanUndoAuthoring = Workspace.History.bCanUndo;
	bCanRedoAuthoring = Workspace.History.bCanRedo;
	UndoAuthoringDepth = Workspace.History.UndoDepth;
	RedoAuthoringDepth = Workspace.History.RedoDepth;
	UndoAuthoringDescription = MoveTemp(Workspace.History.UndoDescription);
	RedoAuthoringDescription = MoveTemp(Workspace.History.RedoDescription);
	HistoryPersistenceState = MoveTemp(Workspace.History.PersistenceState);
	HistoryPersistenceMessage = MoveTemp(Workspace.History.PersistenceMessage);
	VisualProfileDisplayName = MoveTemp(Workspace.Profile.DisplayName);
	OpaqueMethodCount = Workspace.Profile.OpaqueMethodCount;
	ActiveAuthoringGroupId = Workspace.Group.bActive ? MoveTemp(Workspace.Group.Id) : FString();
	ActiveAuthoringGroupDescription = Workspace.Group.bActive
		                                  ? MoveTemp(Workspace.Group.Description)
		                                  : FString();
	ActiveAuthoringGroupStagedCount = Workspace.Group.bActive
		                                  ? Workspace.Group.StagedOperationCount
		                                  : 0;
	if (!LoadedSurfacePath.IsEmpty())
	{
		LoadedSurfaceTimestamp = IFileManager::Get().GetTimeStamp(*LoadedSurfacePath);
	}
	RebuildTree();
}

bool SFinareAuthoringSurface::FindClassBinding(
	const FString& AssetId,
	FFinareClassBindingDeclaration& OutBinding) const
{
	OutBinding = FFinareClassBindingDeclaration();
	if (WorkbenchScriptAssetsJson.IsEmpty() || AssetId.IsEmpty())
	{
		return false;
	}
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(
			TJsonReaderFactory<>::Create(WorkbenchScriptAssetsJson), Root) ||
		!Root.IsValid())
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
	if (!Root->TryGetArrayField(TEXT("assets"), Assets) || Assets == nullptr)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Assets)
	{
		const TSharedPtr<FJsonObject> Asset = Value.IsValid() ? Value->AsObject() : nullptr;
		FString CurrentId;
		if (!Asset.IsValid() || !Asset->TryGetStringField(TEXT("id"), CurrentId) ||
			CurrentId != AssetId)
		{
			continue;
		}
		TOptional<FFinareClassBindingDeclaration> Binding;
		FString Error;
		if (!FFinareClassBindingDeclaration::ReadJson(Asset, Binding, Error) || !Binding.IsSet())
		{
			return false;
		}
		OutBinding = Binding.GetValue();
		return true;
	}
	return false;
}

void SFinareAuthoringSurface::HandleAuthoringFailure(
	bool bRequestSucceeded,
	int32 StatusCode,
	const FString& ResponseJson,
	const FString& NetworkMessage,
	bool bPreserveNativeReservation)
{
	if (!bPreserveNativeReservation)
	{
		PendingAuthoringTransaction.Reset();
		PendingAuthoringPreview.Reset();
		PendingNativePublication.Reset();
		PendingNativePublicationContext.Reset();
		PendingNativePublicationContextCaptureError.Reset();
		bNativePublicationReservationPending = false;
		bNativePublicationPrepareRecoveryPending = false;
		bNativePublicationCancelRecoveryPending = false;
	}
	FFinareAuthoringErrorResult Failure;
	FString ParseError;
	if (bRequestSucceeded && FFinareAuthoringWorkbench::ParseErrorResponse(
		ResponseJson,
		StatusCode,
		Failure,
		ParseError))
	{
		LastAuthoringFailure = MoveTemp(Failure);
	}
	else
	{
		LastAuthoringFailure = FFinareAuthoringErrorResult{};
		LastAuthoringFailure.StatusCode = StatusCode;
		LastAuthoringFailure.Code = bRequestSucceeded ? TEXT("INVALID_RESPONSE") : TEXT("NO_RESPONSE");
		LastAuthoringFailure.Message = bRequestSucceeded && !ParseError.IsEmpty()
			                               ? MoveTemp(ParseError)
			                               : NetworkMessage;
	}
	bHasAuthoringFailure = true;
	RebuildDiagnosticsPanel();
	FFinareEditorDiagnostics::Publish(
		LOCTEXT("AuthoringDiagnosticsPage", "Authoring transaction"),
		FFinareAuthoringWorkbench::BuildEditorDiagnostics(LastAuthoringFailure));
	SetStatus(LastAuthoringFailure.ToDisplayString(), true);
}

void SFinareAuthoringSurface::RebuildDiagnosticsPanel()
{
	if (!DiagnosticsBox.IsValid())
	{
		return;
	}
	DiagnosticsBox->ClearChildren();
	if (!bHasAuthoringFailure)
	{
		return;
	}

	const bool bRollbackConfirmed = LastAuthoringFailure.Rollback.IsConfirmed();
	const bool bRollbackFailed = LastAuthoringFailure.Rollback.State == TEXT("failed");
	const FString RollbackTitle = bRollbackConfirmed
		                              ? FString::Printf(
			                              TEXT("ROLLBACK CONFIRMED  ·  %s  ·  revision %lld / generation %lld"),
			                              *LastAuthoringFailure.Rollback.State.ToUpper(),
			                              LastAuthoringFailure.Rollback.Revision,
			                              LastAuthoringFailure.Rollback.Generation)
		                              : bRollbackFailed
		                              ? TEXT("ROLLBACK FAILED  ·  stop authoring and inspect the host")
		                              : TEXT("ROLLBACK NOT CONFIRMED  ·  no server receipt was returned");
	const FLinearColor RollbackColor = bRollbackConfirmed
		                                   ? FLinearColor(0.30f, 0.78f, 0.45f)
		                                   : FLinearColor(0.95f, 0.28f, 0.22f);

	const TSharedRef<SVerticalBox> Body = SNew(SVerticalBox);
	Body->AddSlot().AutoHeight()
	[
		SNew(STextBlock)
		.Text(FText::FromString(LastAuthoringFailure.ToDisplayString()))
		.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		.AutoWrapText(true)
		.ColorAndOpacity(FLinearColor(0.96f, 0.40f, 0.34f))
	];
	Body->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 2.0f)
	[
		SNew(STextBlock)
		.Text(FText::FromString(RollbackTitle))
		.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
		.ColorAndOpacity(RollbackColor)
	];
	if (!LastAuthoringFailure.Rollback.Message.IsEmpty())
	{
		Body->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(LastAuthoringFailure.Rollback.Message))
			.AutoWrapText(true)
			.ColorAndOpacity(FLinearColor(0.64f, 0.67f, 0.72f))
		];
	}
	if (LastAuthoringFailure.ReloadTransaction.IsValid())
	{
		Body->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 2.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(
				LastAuthoringFailure.ReloadTransaction.ToDisplayString()))
			.Font(FAppStyle::GetFontStyle(TEXT("SmallFontBold")))
			.AutoWrapText(true)
			.ColorAndOpacity(FLinearColor(0.42f, 0.72f, 0.96f))
		];
		for (const FFinareReloadPhaseResult& Phase :
		     LastAuthoringFailure.ReloadTransaction.Phases)
		{
			Body->AddSlot().AutoHeight().Padding(8.0f, 1.0f, 0.0f, 1.0f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(FString::Printf(
					TEXT("%s  ·  %s  ·  %lld us  ·  %s"),
					*Phase.Name,
					*Phase.State,
					Phase.DurationMicroseconds,
					*Phase.Detail)))
				.AutoWrapText(true)
				.ColorAndOpacity(FLinearColor(0.68f, 0.71f, 0.76f))
			];
		}
	}
	if (!LastAuthoringFailure.QuickFixes.IsEmpty())
	{
		const TSharedRef<SHorizontalBox> Fixes = SNew(SHorizontalBox);
		for (const FFinareAuthoringQuickFix& Fix : LastAuthoringFailure.QuickFixes)
		{
			Fixes->AddSlot().AutoWidth().Padding(0.0f, 3.0f, 6.0f, 4.0f)
			[
				SNew(SButton)
				.Text(FText::FromString(Fix.Label))
				.OnClicked(this, &SFinareAuthoringSurface::HandleQuickFix, Fix.Kind)
			];
		}
		Body->AddSlot().AutoHeight()[Fixes];
	}

	for (const FFinareAuthoringDiagnostic& Diagnostic :
	     LastAuthoringFailure.Diagnostics)
	{
		const bool bError = Diagnostic.Severity == TEXT("error");
		Body->AddSlot().AutoHeight().Padding(0.0f, 3.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("Brushes.Panel")))
			.Padding(6.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Diagnostic.ToDisplayString()))
					.AutoWrapText(true)
					.ColorAndOpacity(bError
						                 ? FLinearColor(0.96f, 0.42f, 0.35f)
						                 : FLinearColor(0.95f, 0.70f, 0.24f))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(8.0f, 0.0f, 4.0f, 0.0f)
				[
					SNew(SButton)
					.Text(LOCTEXT("OpenDiagnosticSource", "Open Source"))
					.IsEnabled(Diagnostic.Span.FilePath != TEXT("<unknown>"))
					.OnClicked(this, &SFinareAuthoringSurface::HandleOpenSource, Diagnostic.Span)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.Text(LOCTEXT("CopyDiagnostic", "Copy"))
					.OnClicked(
						this,
						&SFinareAuthoringSurface::HandleCopyDiagnostic,
						Diagnostic)
				]
			]
		];
	}

	DiagnosticsBox->AddSlot().AutoHeight()
	[
		SNew(SBox)
		.MaxDesiredHeight(220.0f)
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
			.Padding(8.0f)
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot()
				[
					Body
				]
			]
		]
	];
}

FReply SFinareAuthoringSurface::HandleCopyDiagnostic(
	FFinareAuthoringDiagnostic Diagnostic)
{
	const FString Text = Diagnostic.ToDisplayString();
	FPlatformApplicationMisc::ClipboardCopy(*Text);
	SetStatus(FString::Printf(TEXT("Copied diagnostic %s."), *Diagnostic.Code), false);
	return FReply::Handled();
}

FReply SFinareAuthoringSurface::HandleQuickFix(FString Kind)
{
	if (Kind == TEXT("openFirstDiagnostic"))
	{
		const FFinareAuthoringDiagnostic* Diagnostic =
			LastAuthoringFailure.Diagnostics.FindByPredicate([](
				const FFinareAuthoringDiagnostic& Candidate)
				{
					return Candidate.Span.IsValid();
				});
		return Diagnostic != nullptr
			       ? HandleOpenSource(Diagnostic->Span)
			       : FReply::Handled();
	}
	if (Kind == TEXT("refreshWorkspace"))
	{
		RequestWorkspaceRefresh();
		return FReply::Handled();
	}
	SetStatus(FString::Printf(TEXT("Unsupported authoring quick fix '%s'."), *Kind), true);
	return FReply::Handled();
}

void SFinareAuthoringSurface::HandleDailyBuildCompleted(const FFinareDailyBuildResult& Result)
{
	if (Result.IsSuccess() && (bHasCanonicalSourceSnapshot || LoadedScriptAsset.IsValid()))
	{
		RequestWorkspaceRefresh(true);
	}
}


#undef LOCTEXT_NAMESPACE
