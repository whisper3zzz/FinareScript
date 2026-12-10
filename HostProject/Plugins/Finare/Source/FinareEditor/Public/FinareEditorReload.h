#pragma once

#include "CoreMinimal.h"

class UFinareAsset;

struct FINAREEDITOR_API FFinareReloadBatchResult
{
	int32 Matched = 0;
	int32 Reloaded = 0;
	int32 Failed = 0;
	int32 PreflightRejected = 0;
	int32 Prepared = 0;
	int32 PrepareRejected = 0;
	int32 Committed = 0;
	int32 CommitRejected = 0;
	int32 Aborted = 0;
	int32 FinalizeFailed = 0;
	FString ObservedReloadTransactionJson;
};

struct FINAREEDITOR_API FFinareEditorReload
{
	/** Executes one all-matching-instance preflight barrier before any reload. */
	static FFinareReloadBatchResult ReloadMatchingComponentsForAsset(
		const UFinareAsset* PreferredAsset,
		const FString& LoadedSurfacePath,
		const FString& ReloadTransactionJson);

	/** Reloads every exact Script Class asset currently represented by a World component. */
	static FFinareReloadBatchResult ReloadAllScriptClassComponents(
		const FString& ReloadTransactionJson);
};
