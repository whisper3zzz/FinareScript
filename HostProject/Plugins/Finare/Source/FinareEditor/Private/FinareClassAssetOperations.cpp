#include "FinareClassAssetOperations.h"
#include "AssetOperations/FinareClassAssetOperationsInternal.h"

namespace UE::Finare::ClassAssetOperations::Private
{
	bool GAssetToolsMutationActive = false;
}

bool FFinareClassAssetOperations::Rename(
	UFinareAsset* ScriptAsset,
	const FString& TargetBlueprintPackagePath,
	FFinareClassAssetOperationResult& OutResult,
	EFinareClassAssetOperationFailurePoint FailurePoint)
{
	using namespace UE::Finare::ClassAssetOperations::Private;
	OutResult = {};
	FClassOperationContext Context;
	FTargetIdentity Target;
	FString Error;
	if (!BuildContext(ScriptAsset, Context, Error) ||
		!BuildTarget(
			Context,
			TargetBlueprintPackagePath,
			ScriptAsset->ScriptClassId,
			Target,
			Error))
	{
		OutResult.Operation = TEXT("rename");
		OutResult.Error = Error;
		return false;
	}
	const FString TransactionId =
		FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	FillResult(
		TEXT("rename"),
		TransactionId,
		Target,
		Context.Blueprint,
		ScriptAsset,
		OutResult);

	FManagedReferencePlan ReferencePlan;
	TMap<FString, TArray<uint8>> ManagedSourceOutputs;
	TMap<FString, TArray<uint8>> ManagedSidecarOutputs;
	TArray<FString> ManagedSidecarDeletes;
	FManagedIdentityPlan ManagedIdentityPlan;
	FString Deployment;
	FString FirstPlayRequest;
	TArray<FFileSnapshot> FileSnapshots;
	TArray<FFileSnapshot> RecoverySnapshots;
	TArray<FName> UEReferencerPackages;
	UE::Finare::ClassOperationJournal::FReceipt Receipt;
	if (!RunManagedReferencePlanner(
		Context,
		Target.TypeName,
		OutResult.TransactionId,
		ReferencePlan,
		Error))
	{
		OutResult.Error = Error;
		return false;
	}
	TArray<FString> ReferencePaths;
	for (const FManagedReferenceDocument& Document : ReferencePlan.Documents)
	{
		ReferencePaths.Add(Document.Path);
		ReferencePaths.AddUnique(Document.Path + TEXT(".usids"));
	}
	ReferencePaths.AddUnique(Context.SourcePath + TEXT(".usids"));
	ReferencePaths.AddUnique(Target.SourcePath + TEXT(".usids"));
	if (IFileManager::Get().FileExists(*(Target.SourcePath + TEXT(".usids"))))
	{
		OutResult.Error = FString::Printf(
			TEXT("Target managed identity sidecar already exists: '%s'."),
			*(Target.SourcePath + TEXT(".usids")));
		return false;
	}
	if (!CollectExternalAssetReferencers(
			Context,
			UEReferencerPackages,
			Error) ||
		!BuildDeployment(Context, Target, false, Deployment, Error) ||
		!BuildFirstPlayRequest(Context, Target, FirstPlayRequest, Error) ||
		!CaptureExternalSnapshots(
			Context,
			Target,
			ReferencePaths,
			FileSnapshots,
			Error) ||
		!ValidateManagedReferencePlanSnapshots(
			ReferencePlan,
			FileSnapshots,
			Error) ||
		!BuildManagedRenameOutputs(
			Context,
			Target,
			ReferencePlan,
			FileSnapshots,
			ManagedSourceOutputs,
			Error) ||
		!RunManagedIdentityPlanner(
			Context,
			Target,
			ReferencePlan,
			ManagedSourceOutputs,
			FileSnapshots,
			OutResult.TransactionId,
			true,
			ManagedIdentityPlan,
			ManagedSidecarOutputs,
			ManagedSidecarDeletes,
			Error) ||
		!VerifyFilesUnchanged(FileSnapshots, Error) ||
		!BuildRecoverySnapshots(
			Context,
			Target,
			FileSnapshots,
			UEReferencerPackages,
			RecoverySnapshots,
			Error) ||
		!UE::Finare::ClassOperationJournal::Begin(
			TEXT("rename"),
			TransactionId,
			RecoverySnapshots,
			Receipt,
			Error))
	{
		OutResult.Error = Error;
		return false;
	}
	OutResult.RecoveryReceiptPath = Receipt.ReceiptPath;

	TArray<FAssetRenameData> Renames;
	Renames.Emplace(
		Context.Blueprint,
		Target.BlueprintPackageDirectory,
		Target.TypeName);
	Renames.Emplace(
		Context.ScriptAsset,
		Target.BlueprintPackageDirectory,
		Target.ScriptAssetName);
	{
		FScopedAssetToolsMutation Mutation;
		if (!FAssetToolsModule::GetModule().Get().RenameAssets(Renames))
		{
			OutResult.Error = TEXT("AssetTools could not rename the complete Script Class asset pair.");
			return false;
		}
	}

	ConfigureTargetScriptAsset(
		*ScriptAsset,
		Context,
		Target,
		ScriptAsset->ScriptClassId);
	FBlueprintEditorUtils::MarkBlueprintAsModified(Context.Blueprint);
	bool bExternalPublicationStarted = false;
	const auto PublishManagedExternalFiles = [&]()
	{
		bExternalPublicationStarted = true;
		return PublishManagedRenameExternalFiles(
			Context,
			Target,
			ManagedSourceOutputs,
			ManagedSidecarOutputs,
			ManagedSidecarDeletes,
			Deployment,
			FirstPlayRequest,
			Error);
	};
	if (!UE::Finare::ClassOperationJournal::Advance(
			Receipt,
			UE::Finare::ClassOperationJournal::EPhase::AssetsMutated,
			Error) ||
		ShouldFail(
			EFinareClassAssetOperationFailurePoint::AfterAssetMutation,
			FailurePoint,
			Error) ||
		!VerifyFilesUnchanged(FileSnapshots, Error) ||
		!PublishManagedExternalFiles() ||
		!UE::Finare::ClassOperationJournal::Advance(
			Receipt,
			UE::Finare::ClassOperationJournal::EPhase::ExternalPublished,
			Error) ||
		!SaveClassPackages(Context.Blueprint, ScriptAsset, Error) ||
		!FixupRedirectorsAndVerify(
			{
				GetBlueprintAssetPath(Context),
				GetScriptAssetObjectPath(Context),
			},
			UEReferencerPackages,
			BuildRenameSoftPathRedirects(Context, Target, false),
			OutResult.RepairedUEReferencerPackages,
			Error) ||
		ShouldFail(
			EFinareClassAssetOperationFailurePoint::AfterExternalPublication,
			FailurePoint,
			Error) ||
		!UE::Finare::ClassOperationJournal::Close(Receipt, Error))
	{
		FString RollbackError;
		OutResult.bRolledBack = RollbackRename(
			Context,
			Target,
			FileSnapshots,
			UEReferencerPackages,
			bExternalPublicationStarted,
			RollbackError);
		CloseReceiptAfterRollback(
			Receipt,
			OutResult.bRolledBack,
			RollbackError);
		OutResult.RepairedUEReferencerPackages.Reset();
		OutResult.Error = Error;
		if (!RollbackError.IsEmpty())
		{
			OutResult.Error += TEXT(" Rollback failed: ") + RollbackError;
		}
		return false;
	}

	OutResult.bSucceeded = true;
	return true;
}

bool FFinareClassAssetOperations::Duplicate(
	UFinareAsset* ScriptAsset,
	const FString& TargetBlueprintPackagePath,
	FFinareClassAssetOperationResult& OutResult,
	EFinareClassAssetOperationFailurePoint FailurePoint)
{
	using namespace UE::Finare::ClassAssetOperations::Private;
	OutResult = {};
	FClassOperationContext Context;
	FTargetIdentity Target;
	FString Error;
	const FGuid NewClassId = FGuid::NewGuid();
	if (!BuildContext(ScriptAsset, Context, Error) ||
		!BuildTarget(
			Context,
			TargetBlueprintPackagePath,
			NewClassId,
			Target,
			Error))
	{
		OutResult.Operation = TEXT("duplicate");
		OutResult.Error = Error;
		return false;
	}
	const FString TransactionId =
		FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	FillResult(
		TEXT("duplicate"),
		TransactionId,
		Target,
		nullptr,
		nullptr,
		OutResult);

	FString Deployment;
	FString FirstPlayRequest;
	FManagedReferencePlan IdentityReferencePlan;
	FManagedIdentityPlan ManagedIdentityPlan;
	TMap<FString, TArray<uint8>> ManagedSourceOutputs;
	TMap<FString, TArray<uint8>> ManagedSidecarOutputs;
	TArray<FString> ManagedSidecarDeletes;
	TArray<FFileSnapshot> FileSnapshots;
	TArray<FFileSnapshot> RecoverySnapshots;
	UE::Finare::ClassOperationJournal::FReceipt Receipt;
	if (!RunManagedReferencePlanner(
		Context,
		Target.TypeName,
		OutResult.TransactionId,
		IdentityReferencePlan,
		Error))
	{
		OutResult.Error = Error;
		return false;
	}
	TArray<FString> DuplicateReferencePaths;
	for (const FManagedReferenceDocument& Document : IdentityReferencePlan.Documents)
	{
		DuplicateReferencePaths.AddUnique(Document.Path);
		DuplicateReferencePaths.AddUnique(Document.Path + TEXT(".usids"));
	}
	DuplicateReferencePaths.AddUnique(Context.SourcePath + TEXT(".usids"));
	DuplicateReferencePaths.AddUnique(Target.SourcePath + TEXT(".usids"));
	if (!BuildDeployment(Context, Target, true, Deployment, Error) ||
		!BuildFirstPlayRequest(Context, Target, FirstPlayRequest, Error) ||
		!CaptureExternalSnapshots(
			Context,
			Target,
			DuplicateReferencePaths,
			FileSnapshots,
			Error))
	{
		OutResult.Error = Error;
		return false;
	}
	if (!ValidateManagedReferencePlanSnapshots(
		IdentityReferencePlan,
		FileSnapshots,
		Error))
	{
		OutResult.Error = Error;
		return false;
	}
	if (!BuildManagedDuplicateOutputs(
		Context,
		Target,
		IdentityReferencePlan,
		FileSnapshots,
		ManagedSourceOutputs,
		Error))
	{
		OutResult.Error = Error;
		return false;
	}
	for (const TPair<FString, TArray<uint8>>& Pair : ManagedSourceOutputs)
	{
		const FString OutputPaths[] = {Pair.Key, Pair.Key + TEXT(".usids")};
		for (const FString& OutputPath : OutputPaths)
		{
			if (IFileManager::Get().FileExists(*OutputPath))
			{
				Error = FString::Printf(
					TEXT("Managed duplicate target '%s' already exists."),
					*OutputPath);
				OutResult.Error = Error;
				return false;
			}
			if (!CaptureSnapshotIfMissing(OutputPath, FileSnapshots, Error))
			{
				OutResult.Error = Error;
				return false;
			}
		}
	}
	if (!RunManagedIdentityPlanner(
			Context,
			Target,
			IdentityReferencePlan,
			ManagedSourceOutputs,
			FileSnapshots,
			OutResult.TransactionId,
			false,
			ManagedIdentityPlan,
			ManagedSidecarOutputs,
			ManagedSidecarDeletes,
			Error) ||
		!BuildRecoverySnapshots(
			Context,
			Target,
			FileSnapshots,
			TArray<FName>(),
			RecoverySnapshots,
			Error) ||
		!VerifyFilesUnchanged(FileSnapshots, Error) ||
		!UE::Finare::ClassOperationJournal::Begin(
			TEXT("duplicate"),
			TransactionId,
			RecoverySnapshots,
			Receipt,
			Error))
	{
		OutResult.Error = Error;
		return false;
	}
	OutResult.RecoveryReceiptPath = Receipt.ReceiptPath;

	UBlueprint* NewBlueprint = nullptr;
	UFinareAsset* NewScriptAsset = nullptr;
	{
		FScopedAssetToolsMutation Mutation;
		IAssetTools& AssetTools = FAssetToolsModule::GetModule().Get();
		NewBlueprint = Cast<UBlueprint>(AssetTools.DuplicateAsset(
			Target.TypeName,
			Target.BlueprintPackageDirectory,
			Context.Blueprint));
		if (NewBlueprint != nullptr)
		{
			NewScriptAsset = Cast<UFinareAsset>(AssetTools.DuplicateAsset(
				Target.ScriptAssetName,
				Target.BlueprintPackageDirectory,
				ScriptAsset));
		}
	}
	OutResult.Blueprint = NewBlueprint;
	OutResult.ScriptAsset = NewScriptAsset;
	if (NewBlueprint == nullptr || NewScriptAsset == nullptr)
	{
		FString RollbackError;
		OutResult.bRolledBack = RollbackDuplicate(
			NewBlueprint,
			NewScriptAsset,
			FileSnapshots,
			false,
			RollbackError);
		CloseReceiptAfterRollback(
			Receipt,
			OutResult.bRolledBack,
			RollbackError);
		OutResult.Error = TEXT("AssetTools could not duplicate the complete Script Class asset pair.");
		if (!RollbackError.IsEmpty())
		{
			OutResult.Error += TEXT(" Rollback failed: ") + RollbackError;
		}
		return false;
	}

	ConfigureTargetScriptAsset(
		*NewScriptAsset,
		Context,
		Target,
		NewClassId);
	if (!SetBlueprintScriptAsset(NewBlueprint, NewScriptAsset, Error))
	{
		FString RollbackError;
		OutResult.bRolledBack = RollbackDuplicate(
			NewBlueprint,
			NewScriptAsset,
			FileSnapshots,
			false,
			RollbackError);
		CloseReceiptAfterRollback(
			Receipt,
			OutResult.bRolledBack,
			RollbackError);
		OutResult.Error = Error;
		if (!RollbackError.IsEmpty())
		{
			OutResult.Error += TEXT(" Rollback failed: ") + RollbackError;
		}
		return false;
	}
	FBlueprintEditorUtils::MarkBlueprintAsModified(NewBlueprint);
	FKismetEditorUtilities::CompileBlueprint(NewBlueprint);
	if (!SetBlueprintScriptAsset(NewBlueprint, NewScriptAsset, Error))
	{
		FString RollbackError;
		OutResult.bRolledBack = RollbackDuplicate(
			NewBlueprint,
			NewScriptAsset,
			FileSnapshots,
			false,
			RollbackError);
		CloseReceiptAfterRollback(
			Receipt,
			OutResult.bRolledBack,
			RollbackError);
		OutResult.Error = Error;
		if (!RollbackError.IsEmpty())
		{
			OutResult.Error += TEXT(" Rollback failed: ") + RollbackError;
		}
		return false;
	}

	bool bExternalPublicationStarted = false;
	const auto PublishDuplicateExternalFiles = [&]()
	{
		bExternalPublicationStarted = true;
		return PublishExternalFiles(
			Context,
			Target,
			ManagedSourceOutputs,
			ManagedSidecarOutputs,
			Deployment,
			FirstPlayRequest,
			false,
			Error);
	};
	if (!UE::Finare::ClassOperationJournal::Advance(
			Receipt,
			UE::Finare::ClassOperationJournal::EPhase::AssetsMutated,
			Error) ||
		ShouldFail(
			EFinareClassAssetOperationFailurePoint::AfterAssetMutation,
			FailurePoint,
			Error) ||
		!VerifyFilesUnchanged(FileSnapshots, Error) ||
		!PublishDuplicateExternalFiles() ||
		!UE::Finare::ClassOperationJournal::Advance(
			Receipt,
			UE::Finare::ClassOperationJournal::EPhase::ExternalPublished,
			Error) ||
		ShouldFail(
			EFinareClassAssetOperationFailurePoint::AfterExternalPublication,
			FailurePoint,
			Error) ||
		!SaveClassPackages(NewBlueprint, NewScriptAsset, Error) ||
		!UE::Finare::ClassOperationJournal::Close(Receipt, Error))
	{
		FString RollbackError;
		OutResult.bRolledBack = RollbackDuplicate(
			NewBlueprint,
			NewScriptAsset,
			FileSnapshots,
			bExternalPublicationStarted,
			RollbackError);
		CloseReceiptAfterRollback(
			Receipt,
			OutResult.bRolledBack,
			RollbackError);
		OutResult.Error = Error;
		if (!RollbackError.IsEmpty())
		{
			OutResult.Error += TEXT(" Rollback failed: ") + RollbackError;
		}
		return false;
	}

	OutResult.bSucceeded = true;
	return true;
}

bool FFinareClassAssetOperations::Delete(
	UFinareAsset* ScriptAsset,
	FFinareClassAssetOperationResult& OutResult,
	EFinareClassAssetOperationFailurePoint FailurePoint)
{
	using namespace UE::Finare::ClassAssetOperations::Private;
	OutResult = {};
	FClassOperationContext Context;
	FString Error;
	if (!BuildContext(ScriptAsset, Context, Error))
	{
		OutResult.Operation = TEXT("delete");
		OutResult.Error = Error;
		return false;
	}

	const FString TransactionId =
		FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	FillDeleteResult(Context, TransactionId, OutResult);
	FManagedReferencePlan ReferencePlan;
	if (!ValidateNoExternalAssetReferencers(Context, Error) ||
		!RunManagedReferencePlanner(
			Context,
			FString(),
			TransactionId,
			ReferencePlan,
			Error) ||
		!ValidateDeleteManagedReferencePlan(Context, ReferencePlan, Error))
	{
		OutResult.Error = Error;
		return false;
	}

	FString Deployment;
	bool bDeleteFirstPlayRequest = false;
	TArray<FFileSnapshot> FileSnapshots;
	TArray<FString> ReferencePaths;
	for (const FManagedReferenceDocument& Document : ReferencePlan.Documents)
	{
		ReferencePaths.Add(Document.Path);
	}
	if (!BuildDeleteDeployment(Context, Deployment, Error) ||
		!ShouldDeleteFirstPlayRequest(
			Context,
			bDeleteFirstPlayRequest,
			Error) ||
		!CaptureDeleteExternalSnapshots(
			Context,
			ReferencePaths,
			FileSnapshots,
			Error) ||
		!ValidateManagedReferencePlanSnapshots(
			ReferencePlan,
			FileSnapshots,
			Error))
	{
		OutResult.Error = Error;
		return false;
	}

	const FString TombstoneName = TEXT("USD_") +
		TransactionId.Replace(TEXT("-"), TEXT("")).Left(12);
	const FString TombstonePackagePath =
		FPackageName::GetLongPackagePath(Context.BlueprintPackagePath) /
		TombstoneName;
	FTargetIdentity Tombstone;
	if (!BuildTarget(
		Context,
		TombstonePackagePath,
		ScriptAsset->ScriptClassId,
		Tombstone,
		Error))
	{
		OutResult.Error = Error;
		return false;
	}
	TArray<FFileSnapshot> RecoverySnapshots;
	UE::Finare::ClassOperationJournal::FReceipt Receipt;
	if (!BuildRecoverySnapshots(
			Context,
			Tombstone,
			FileSnapshots,
			TArray<FName>(),
			RecoverySnapshots,
			Error) ||
		!VerifyFilesUnchanged(FileSnapshots, Error) ||
		!UE::Finare::ClassOperationJournal::Begin(
			TEXT("delete"),
			TransactionId,
			RecoverySnapshots,
			Receipt,
			Error))
	{
		OutResult.Error = Error;
		return false;
	}
	OutResult.RecoveryReceiptPath = Receipt.ReceiptPath;

	TArray<FAssetRenameData> TombstoneRenames;
	TombstoneRenames.Emplace(
		Context.Blueprint,
		Tombstone.BlueprintPackageDirectory,
		Tombstone.TypeName);
	TombstoneRenames.Emplace(
		Context.ScriptAsset,
		Tombstone.BlueprintPackageDirectory,
		Tombstone.ScriptAssetName);
	{
		FScopedAssetToolsMutation Mutation;
		if (!FAssetToolsModule::GetModule().Get().RenameAssets(TombstoneRenames))
		{
			OutResult.Error =
				TEXT("AssetTools could not stage the complete Script Class for deletion.");
			return false;
		}
	}

	bool bExternalPublicationStarted = false;
	const auto PublishDeleteExternal = [&]()
	{
		bExternalPublicationStarted = true;
		return PublishDeleteExternalFiles(
			Context,
			Deployment,
			bDeleteFirstPlayRequest,
			Error);
	};
	const auto Rollback = [&]()
	{
		FString RollbackError;
		OutResult.bRolledBack = RollbackRename(
			Context,
			Tombstone,
			FileSnapshots,
			TArray<FName>(),
			bExternalPublicationStarted,
			RollbackError);
		CloseReceiptAfterRollback(
			Receipt,
			OutResult.bRolledBack,
			RollbackError);
		if (!RollbackError.IsEmpty())
		{
			OutResult.Error += TEXT(" Rollback failed: ") + RollbackError;
		}
		return false;
	};

	if (!UE::Finare::ClassOperationJournal::Advance(
			Receipt,
			UE::Finare::ClassOperationJournal::EPhase::AssetsMutated,
			Error) ||
		ShouldFail(
			EFinareClassAssetOperationFailurePoint::AfterAssetMutation,
			FailurePoint,
			Error) ||
		!VerifyFilesUnchanged(FileSnapshots, Error) ||
		!PublishDeleteExternal() ||
		!UE::Finare::ClassOperationJournal::Advance(
			Receipt,
			UE::Finare::ClassOperationJournal::EPhase::ExternalPublished,
			Error) ||
		ShouldFail(
			EFinareClassAssetOperationFailurePoint::AfterExternalPublication,
			FailurePoint,
			Error))
	{
		OutResult.Error = Error;
		return Rollback();
	}

	TArray<UObject*> ObjectsToDelete = {
		Context.Blueprint,
		Context.ScriptAsset,
	};
	FCanDeleteAssetResult CanDeleteResult;
	{
		FScopedAssetToolsMutation Mutation;
		FEditorDelegates::OnAssetsCanDelete.Broadcast(
			ObjectsToDelete,
			CanDeleteResult);
	}
	if (!CanDeleteResult.Get())
	{
		OutResult.Error =
			TEXT("A registered UE editor guard rejected the complete Script Class deletion.");
		return Rollback();
	}

	int32 DeletedCount = 0;
	{
		FScopedAssetToolsMutation Mutation;
		DeletedCount = ObjectTools::DeleteObjectsUnchecked(ObjectsToDelete);
	}
	if (DeletedCount != ObjectsToDelete.Num())
	{
		OutResult.Error = FString::Printf(
			TEXT("UE deleted %d of %d staged Script Class assets; run Repair before continuing."),
			DeletedCount,
			ObjectsToDelete.Num());
		if (IsValid(Context.Blueprint) && IsValid(Context.ScriptAsset))
		{
			return Rollback();
		}
		return false;
	}

	OutResult.Blueprint = nullptr;
	OutResult.ScriptAsset = nullptr;
	if (!UE::Finare::ClassOperationJournal::Close(Receipt, Error))
	{
		OutResult.Error = Error;
		return false;
	}
	OutResult.bSucceeded = true;
	return true;
}

bool FFinareClassAssetOperations::RecoverPendingTransactions(
	FFinareClassAssetRecoveryResult& OutResult)
{
	OutResult = {};
	UE::Finare::ClassOperationJournal::FRecoveryReport Report;
	FString Error;
	const bool bRecovered =
		UE::Finare::ClassOperationJournal::RecoverPending(Report, Error);
	OutResult.PendingReceiptCount = Report.PendingReceiptCount;
	OutResult.RecoveredReceiptCount = Report.RecoveredReceiptCount;
	OutResult.CleanedCommittedReceiptCount =
		Report.CleanedCommittedReceiptCount;
	OutResult.DeferredLiveReceiptCount = Report.DeferredLiveReceiptCount;
	OutResult.RecoveredTransactionIds = MoveTemp(
		Report.RecoveredTransactionIds);
	OutResult.ArchivePaths = MoveTemp(Report.ArchivePaths);
	OutResult.Error = MoveTemp(Error);
	return bRecovered;
}

bool FFinareClassAssetOperations::IsCompleteClassAsset(const UObject* Asset)
{
	using namespace UE::Finare::ClassAssetOperations::Private;
	if (const UFinareAsset* ScriptAsset = Cast<UFinareAsset>(Asset))
	{
		return ScriptAsset->ScriptClassId.IsValid() &&
			ScriptAsset->ScriptClassKind != EFinareClassKind::None;
	}
	const UBlueprint* Blueprint = Cast<UBlueprint>(Asset);
	const UFinareAsset* ScriptAsset = GetBlueprintScriptAsset(
		const_cast<UBlueprint*>(Blueprint));
	return ScriptAsset != nullptr &&
		ScriptAsset->ScriptClassId.IsValid() &&
		ScriptAsset->ScriptClassKind != EFinareClassKind::None;
}

bool FFinareClassAssetOperations::IsAssetToolsMutationActive()
{
	return UE::Finare::ClassAssetOperations::Private::GAssetToolsMutationActive;
}

bool FFinareClassAssetOperations::IsOrphanedGeneratedBlueprintDuplicate(
	const UBlueprint* Blueprint)
{
	using namespace UE::Finare::ClassAssetOperations::Private;
	if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
	{
		return false;
	}
	const UFinareAsset* ScriptAsset = GetBlueprintScriptAsset(
		const_cast<UBlueprint*>(Blueprint));
	if (ScriptAsset == nullptr || !ScriptAsset->ScriptClassId.IsValid() ||
		ScriptAsset->ScriptClassKind == EFinareClassKind::None)
	{
		return false;
	}
	return ScriptAsset->GeneratedClassPath.ToString() !=
		Blueprint->GeneratedClass->GetPathName();
}

bool FFinareClassAssetOperations::DeleteOrphanedGeneratedBlueprintDuplicate(
	UBlueprint* Blueprint,
	FString& OutError)
{
	using namespace UE::Finare::ClassAssetOperations::Private;
	OutError.Reset();
	if (!IsOrphanedGeneratedBlueprintDuplicate(Blueprint))
	{
		OutError = TEXT("The Blueprint is not an orphaned Finare proxy duplicate.");
		return false;
	}
	TArray<UObject*> Objects{Blueprint};
	FScopedAssetToolsMutation Mutation;
	const int32 DeletedCount = ObjectTools::DeleteObjectsUnchecked(Objects);
	if (DeletedCount != 1)
	{
		OutError = FString::Printf(
			TEXT("UE deleted %d of 1 orphaned Finare Blueprint proxies."),
			DeletedCount);
		return false;
	}
	return true;
}
