#include "AssetOperations/FinareClassAssetOperationsInternal.h"

namespace UE::Finare::ClassAssetOperations::Private
{
	bool FixupRedirectorsAndVerify(
		const TArray<FString>& RedirectorObjectPaths,
		const TArray<FName>& ExpectedReferencerPackages,
		const TMap<FSoftObjectPath, FSoftObjectPath>& SoftPathRedirects,
		TArray<FString>& OutRepairedPackages,
		FString& OutError)
	{
		IAssetTools& AssetTools = FAssetToolsModule::GetModule().Get();
		TArray<UPackage*> ReferencerPackages;
		TArray<FString> ReferencerFiles;
		for (const FName PackageName : ExpectedReferencerPackages)
		{
			UPackage* Package = LoadPackage(nullptr, *PackageName.ToString(), LOAD_None);
			if (Package == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Cannot load UE referencer package '%s' for repair."),
					*PackageName.ToString());
				return false;
			}
			ReferencerPackages.Add(Package);
		}
		if (!ReferencerPackages.IsEmpty() && !SoftPathRedirects.IsEmpty())
		{
			AssetTools.RenameReferencingSoftObjectPaths(
				ReferencerPackages,
				SoftPathRedirects);
			FSavePackageArgs SaveArguments;
			SaveArguments.TopLevelFlags = RF_Public | RF_Standalone;
			SaveArguments.SaveFlags = SAVE_None;
			for (UPackage* Package : ReferencerPackages)
			{
				const FString Filename = FPackageName::LongPackageNameToFilename(
					Package->GetName(),
					FPackageName::GetAssetPackageExtension());
				if (!UPackage::SavePackage(
					Package,
					nullptr,
					*Filename,
					SaveArguments))
				{
					OutError = FString::Printf(
						TEXT("Cannot save repaired UE referencer package '%s'."),
						*Package->GetName());
					return false;
				}
				ReferencerFiles.Add(Filename);
			}
		}

		TArray<UObjectRedirector*> Redirectors;
		TArray<FName> RedirectorPackages;
		for (const FString& ObjectPath : RedirectorObjectPaths)
		{
			RedirectorPackages.AddUnique(FName(*FPackageName::ObjectPathToPackageName(ObjectPath)));
			if (UObjectRedirector* Redirector = LoadObject<UObjectRedirector>(
				nullptr,
				*ObjectPath,
				nullptr,
				LOAD_NoWarn | LOAD_Quiet))
			{
				Redirectors.AddUnique(Redirector);
			}
		}

		if (!Redirectors.IsEmpty())
		{
			FScopedAssetToolsMutation Mutation;
			AssetTools.FixupReferencers(
				Redirectors,
				false,
				ERedirectFixupMode::DeleteFixedUpRedirectors);
			if (AssetTools.IsFixupReferencersInProgress())
			{
				OutError = TEXT("UE redirector fixup did not complete synchronously.");
				return false;
			}
		}

		IAssetRegistry& AssetRegistry =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		if (!ReferencerFiles.IsEmpty())
		{
			AssetRegistry.ScanModifiedAssetFiles(ReferencerFiles);
		}
		TArray<FString> Failures;
		for (const FName RedirectorPackage : RedirectorPackages)
		{
			const FString Filename = FPackageName::LongPackageNameToFilename(
				RedirectorPackage.ToString(),
				FPackageName::GetAssetPackageExtension());
			if (IFileManager::Get().FileExists(*Filename))
			{
				Failures.Add(FString::Printf(
					TEXT("redirector package remains at '%s'"),
					*RedirectorPackage.ToString()));
			}
			TArray<FName> RemainingReferencers;
			AssetRegistry.GetReferencers(
				RedirectorPackage,
				RemainingReferencers,
				UE::AssetRegistry::EDependencyCategory::Package);
			if (!RemainingReferencers.IsEmpty())
			{
				TArray<FString> Names;
				for (const FName Referencer : RemainingReferencers)
				{
					Names.Add(Referencer.ToString());
				}
				Names.Sort();
				Failures.Add(FString::Printf(
					TEXT("'%s' still has referencers: %s"),
					*RedirectorPackage.ToString(),
					*FString::Join(Names, TEXT(", "))));
			}
		}
		for (const FName ReferencerPackage : ExpectedReferencerPackages)
		{
			TArray<FName> Dependencies;
			AssetRegistry.GetDependencies(
				ReferencerPackage,
				Dependencies,
				UE::AssetRegistry::EDependencyCategory::Package);
			for (const FName RedirectorPackage : RedirectorPackages)
			{
				if (Dependencies.Contains(RedirectorPackage))
				{
					Failures.Add(FString::Printf(
						TEXT("referencer '%s' still depends on '%s'"),
						*ReferencerPackage.ToString(),
						*RedirectorPackage.ToString()));
				}
			}
		}
		if (!Failures.IsEmpty())
		{
			OutError = TEXT("UE reference repair failed: ") +
				FString::Join(Failures, TEXT("; "));
			return false;
		}

		TArray<FString> RepairedPackages;
		for (const FName Package : ExpectedReferencerPackages)
		{
			RepairedPackages.Add(Package.ToString());
		}
		RepairedPackages.Sort();
		OutRepairedPackages = MoveTemp(RepairedPackages);
		return true;
	}
	TMap<FSoftObjectPath, FSoftObjectPath> BuildRenameSoftPathRedirects(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		bool bReverse)
	{
		const FSoftObjectPath OriginalBlueprint(GetBlueprintAssetPath(Context));
		const FSoftObjectPath OriginalClass(FString::Printf(
			TEXT("%s.%s_C"),
			*Context.BlueprintPackagePath,
			*Context.OldTypeName));
		const FSoftObjectPath OriginalScriptAsset(GetScriptAssetObjectPath(Context));
		const FSoftObjectPath TargetBlueprint(Target.BlueprintAssetPath);
		const FSoftObjectPath TargetClass(Target.BlueprintClassPath);
		const FSoftObjectPath TargetScriptAsset(Target.ScriptAssetObjectPath);
		TMap<FSoftObjectPath, FSoftObjectPath> Redirects;
		if (bReverse)
		{
			Redirects.Add(TargetBlueprint, OriginalBlueprint);
			Redirects.Add(TargetClass, OriginalClass);
			Redirects.Add(TargetScriptAsset, OriginalScriptAsset);
		}
		else
		{
			Redirects.Add(OriginalBlueprint, TargetBlueprint);
			Redirects.Add(OriginalClass, TargetClass);
			Redirects.Add(OriginalScriptAsset, TargetScriptAsset);
		}
		return Redirects;
	}
	const FFileSnapshot* FindSnapshot(
		const TArray<FFileSnapshot>& Snapshots,
		const FString& Path)
	{
		return Snapshots.FindByPredicate(
			[&Path](const FFileSnapshot& Snapshot)
			{
				return FPaths::IsSamePath(Snapshot.Path, Path);
			});
	}
	bool EncodeTextLikeSnapshot(
		const FString& Text,
		const FFileSnapshot& Snapshot,
		TArray<uint8>& OutBytes,
		FString& OutError)
	{
		OutBytes.Reset();
		const TArray<uint8>& Original = Snapshot.Bytes;
		if (Original.Num() >= 2 && Original[0] == 0xff && Original[1] == 0xfe)
		{
			OutBytes.Add(0xff);
			OutBytes.Add(0xfe);
			for (const TCHAR Character : Text)
			{
				OutBytes.Add(static_cast<uint8>(Character & 0xff));
				OutBytes.Add(static_cast<uint8>((Character >> 8) & 0xff));
			}
			return true;
		}
		if (Original.Num() >= 2 && Original[0] == 0xfe && Original[1] == 0xff)
		{
			OutBytes.Add(0xfe);
			OutBytes.Add(0xff);
			for (const TCHAR Character : Text)
			{
				OutBytes.Add(static_cast<uint8>((Character >> 8) & 0xff));
				OutBytes.Add(static_cast<uint8>(Character & 0xff));
			}
			return true;
		}
		const bool bUtf8Bom = Original.Num() >= 3 &&
			Original[0] == 0xef && Original[1] == 0xbb && Original[2] == 0xbf;
		if (bUtf8Bom)
		{
			OutBytes.Append({0xef, 0xbb, 0xbf});
		}
		FTCHARToUTF8 Utf8(*Text);
		OutBytes.Append(
			reinterpret_cast<const uint8*>(Utf8.Get()),
			Utf8.Length());
		if (OutBytes.IsEmpty() && !Text.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Cannot encode managed source '%s'."),
				*Snapshot.Path);
			return false;
		}
		return true;
	}
	bool ValidateManagedReferencePlanSnapshots(
		const FManagedReferencePlan& Plan,
		const TArray<FFileSnapshot>& Snapshots,
		FString& OutError)
	{
		for (const FManagedReferenceDocument& Document : Plan.Documents)
		{
			const FFileSnapshot* Snapshot = FindSnapshot(Snapshots, Document.Path);
			FString Digest;
			if (Snapshot == nullptr || !Snapshot->bExisted ||
				!ComputeSourceDigest(Snapshot->Bytes, Digest) ||
				Digest != Document.SourceDigest)
			{
				OutError = FString::Printf(
					TEXT("Managed reference plan is stale for '%s'."),
					*Document.Path);
				return false;
			}
		}
		return true;
	}
	bool BuildManagedRenameOutputs(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FManagedReferencePlan& Plan,
		const TArray<FFileSnapshot>& Snapshots,
		TMap<FString, TArray<uint8>>& OutOutputs,
		FString& OutError)
	{
		TMap<FString, TArray<uint8>> Outputs;
		bool bFoundPrimarySource = false;
		for (const FManagedReferenceDocument& Document : Plan.Documents)
		{
			const FFileSnapshot* Snapshot = FindSnapshot(Snapshots, Document.Path);
			if (Snapshot == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed reference source '%s' was not snapshotted."),
					*Document.Path);
				return false;
			}
			FString Source;
			FFileHelper::BufferToString(
				Source,
				Snapshot->Bytes.GetData(),
				Snapshot->Bytes.Num());
			for (int32 EditIndex = Document.Edits.Num() - 1; EditIndex >= 0; --EditIndex)
			{
				const FManagedReferenceEdit& Edit = Document.Edits[EditIndex];
				if (Edit.Start < 0 || Edit.Length <= 0 ||
					Edit.Start + Edit.Length > Source.Len() ||
					Source.Mid(Edit.Start, Edit.Length) != Edit.OriginalText ||
					Edit.Replacement != Target.TypeName)
				{
					OutError = FString::Printf(
						TEXT("Managed reference edit is stale at %s(%d,%d)."),
						*Document.Path,
						Edit.Line,
						Edit.Column);
					return false;
				}
				Source = Source.Left(Edit.Start) +
					Edit.Replacement +
					Source.Mid(Edit.Start + Edit.Length);
			}

			FString OutputPath = Document.Path;
			if (FPaths::IsSamePath(Document.Path, Context.SourcePath))
			{
				bFoundPrimarySource = true;
				OutputPath = Target.SourcePath;
				FString IdentityTransformed;
				if (!TransformSourceText(
					Context,
					Target,
					MoveTemp(Source),
					false,
					IdentityTransformed,
					OutError))
				{
					return false;
				}
				Source = MoveTemp(IdentityTransformed);
			}
			TArray<uint8> Bytes;
			if (!EncodeTextLikeSnapshot(Source, *Snapshot, Bytes, OutError))
			{
				return false;
			}
			if (Outputs.Contains(OutputPath))
			{
				OutError = FString::Printf(
					TEXT("Managed reference plan writes '%s' more than once."),
					*OutputPath);
				return false;
			}
			Outputs.Add(OutputPath, MoveTemp(Bytes));
		}
		if (!bFoundPrimarySource)
		{
			OutError = TEXT("Managed reference plan did not include the Script Class declaration source.");
			return false;
		}
		OutOutputs = MoveTemp(Outputs);
		return true;
	}
	bool BuildManagedDuplicateOutputs(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FManagedReferencePlan& InOutPlan,
		const TArray<FFileSnapshot>& Snapshots,
		TMap<FString, TArray<uint8>>& OutOutputs,
		FString& OutError)
	{
		TArray<FManagedReferenceDocument> DeclarationDocuments;
		for (const FManagedReferenceDocument& Document : InOutPlan.Documents)
		{
			if (Document.Edits.ContainsByPredicate(
				[](const FManagedReferenceEdit& Edit)
				{
					return Edit.Kind == TEXT("typeDeclaration");
				}))
			{
				DeclarationDocuments.Add(Document);
			}
		}
		if (DeclarationDocuments.IsEmpty())
		{
			OutError = TEXT("Managed duplicate plan contains no selected TypeDeclaration source.");
			return false;
		}
		DeclarationDocuments.Sort(
			[](const FManagedReferenceDocument& Left, const FManagedReferenceDocument& Right)
			{
				return Left.Path < Right.Path;
			});

		TMap<FString, TArray<uint8>> Outputs;
		int32 PartIndex = 1;
		bool bFoundPrimary = false;
		TArray<FManagedReferenceDocument> FilteredPlan;
		for (FManagedReferenceDocument Document : DeclarationDocuments)
		{
			const FFileSnapshot* Snapshot = FindSnapshot(Snapshots, Document.Path);
			if (Snapshot == nullptr || !Snapshot->bExisted)
			{
				OutError = FString::Printf(
					TEXT("Managed duplicate source '%s' was not snapshotted."),
					*Document.Path);
				return false;
			}
			FString Source;
			FFileHelper::BufferToString(
				Source,
				Snapshot->Bytes.GetData(),
				Snapshot->Bytes.Num());
			for (int32 EditIndex = Document.Edits.Num() - 1; EditIndex >= 0; --EditIndex)
			{
				const FManagedReferenceEdit& Edit = Document.Edits[EditIndex];
				if (Edit.Start < 0 || Edit.Length <= 0 ||
					Edit.Start + Edit.Length > Source.Len() ||
					Source.Mid(Edit.Start, Edit.Length) != Edit.OriginalText ||
					Edit.Replacement != Target.TypeName)
				{
					OutError = FString::Printf(
						TEXT("Managed duplicate edit is stale at %s(%d,%d)."),
						*Document.Path,
						Edit.Line,
						Edit.Column);
					return false;
				}
				Source = Source.Left(Edit.Start) +
					Edit.Replacement +
					Source.Mid(Edit.Start + Edit.Length);
			}

			FString OutputPath;
			if (FPaths::IsSamePath(Document.Path, Context.SourcePath))
			{
				OutputPath = Target.SourcePath;
				FString TransformedSource;
				if (!TransformSourceText(
					Context,
					Target,
					MoveTemp(Source),
					false,
					TransformedSource,
					OutError))
				{
					return false;
				}
				Source = MoveTemp(TransformedSource);
				bFoundPrimary = true;
			}
			else
			{
				OutputPath = FPaths::Combine(
					FPaths::GetPath(Target.SourcePath),
					FString::Printf(TEXT("%s.part%d.cs"), *Target.TypeName, PartIndex++));
			}
			FPaths::NormalizeFilename(OutputPath);
			if (Outputs.Contains(OutputPath))
			{
				OutError = FString::Printf(
					TEXT("Managed duplicate plan writes '%s' more than once."),
					*OutputPath);
				return false;
			}
			TArray<uint8> Bytes;
			if (!EncodeTextLikeSnapshot(Source, *Snapshot, Bytes, OutError))
			{
				return false;
			}
			Outputs.Add(OutputPath, MoveTemp(Bytes));
			Document.TargetPath = OutputPath;
			FilteredPlan.Add(MoveTemp(Document));
		}
		if (!bFoundPrimary)
		{
			OutError = TEXT("Managed duplicate plan did not include the selected source declaration.");
			return false;
		}
		InOutPlan.Documents = MoveTemp(FilteredPlan);
		OutOutputs = MoveTemp(Outputs);
		return true;
	}
	bool ValidateDeleteManagedReferencePlan(
		const FClassOperationContext& Context,
		const FManagedReferencePlan& Plan,
		FString& OutError)
	{
		TArray<FString> ExternalReferences;
		for (const FManagedReferenceDocument& Document : Plan.Documents)
		{
			if (FPaths::IsSamePath(Document.Path, Context.SourcePath))
			{
				continue;
			}
			for (const FManagedReferenceEdit& Edit : Document.Edits)
			{
				ExternalReferences.Add(FString::Printf(
					TEXT("%s(%d,%d)"),
					*Document.Path,
					Edit.Line,
					Edit.Column));
			}
		}
		if (!ExternalReferences.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Cannot delete Script Class '%s'; managed semantic references remain: %s"),
				*Context.ManagedTypeName,
				*FString::Join(ExternalReferences, TEXT(", ")));
			return false;
		}
		return true;
	}
	bool CaptureDeleteExternalSnapshots(
		const FClassOperationContext& Context,
		const TArray<FString>& AdditionalPaths,
		TArray<FFileSnapshot>& OutSnapshots,
		FString& OutError)
	{
		TArray<FString> Paths = {
			Context.SourcePath,
			Context.SourcePath + TEXT(".usids"),
			Context.DeploymentPath,
			Context.FirstPlayRequestPath,
		};
		Paths.Append(AdditionalPaths);
		TArray<FFileSnapshot> Snapshots;
		for (const FString& Path : Paths)
		{
			if (Snapshots.ContainsByPredicate(
				[&Path](const FFileSnapshot& Item)
				{
					return FPaths::IsSamePath(Item.Path, Path);
				}))
			{
				continue;
			}
			FFileSnapshot Snapshot;
			if (!CaptureFile(Path, Snapshot, OutError))
			{
				return false;
			}
			Snapshots.Add(MoveTemp(Snapshot));
		}
		OutSnapshots = MoveTemp(Snapshots);
		return true;
	}
	bool PublishExternalFiles(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TMap<FString, TArray<uint8>>& SourceOutputs,
		const TMap<FString, TArray<uint8>>& SidecarOutputs,
		const FString& Deployment,
		const FString& FirstPlayRequest,
		bool bRename,
		FString& OutError)
	{
		TArray<FString> SourcePaths;
		SourceOutputs.GetKeys(SourcePaths);
		SourcePaths.Sort();
		for (const FString& SourcePath : SourcePaths)
		{
			if (!WriteBytesAtomically(
				SourcePath,
				SourceOutputs.FindChecked(SourcePath),
				OutError))
			{
				return false;
			}
		}
		TArray<FString> SidecarPaths;
		SidecarOutputs.GetKeys(SidecarPaths);
		SidecarPaths.Sort();
		for (const FString& SidecarPath : SidecarPaths)
		{
			if (!WriteBytesAtomically(
				SidecarPath,
				SidecarOutputs.FindChecked(SidecarPath),
				OutError))
			{
				return false;
			}
		}
		if (!WriteTextAtomically(Context.DeploymentPath, Deployment, OutError) ||
			(!FirstPlayRequest.IsEmpty() && !WriteTextAtomically(
				Context.FirstPlayRequestPath,
				FirstPlayRequest,
				OutError)))
		{
			return false;
		}
		if (bRename && Context.SourcePath != Target.SourcePath &&
			!IFileManager::Get().Delete(*Context.SourcePath, false, true))
		{
			OutError = FString::Printf(
				TEXT("Cannot remove renamed source '%s'."),
				*Context.SourcePath);
			return false;
		}
		return true;
	}
	bool PublishManagedRenameExternalFiles(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TMap<FString, TArray<uint8>>& SourceOutputs,
		const TMap<FString, TArray<uint8>>& SidecarOutputs,
		const TArray<FString>& SidecarDeletes,
		const FString& Deployment,
		const FString& FirstPlayRequest,
		FString& OutError)
	{
		TArray<FString> OutputPaths;
		SourceOutputs.GetKeys(OutputPaths);
		OutputPaths.Sort();
		for (const FString& OutputPath : OutputPaths)
		{
			if (!WriteBytesAtomically(
				OutputPath,
				SourceOutputs.FindChecked(OutputPath),
				OutError))
			{
				return false;
			}
		}
		TArray<FString> SidecarOutputPaths;
		SidecarOutputs.GetKeys(SidecarOutputPaths);
		SidecarOutputPaths.Sort();
		for (const FString& OutputPath : SidecarOutputPaths)
		{
			if (!WriteBytesAtomically(
				OutputPath,
				SidecarOutputs.FindChecked(OutputPath),
				OutError))
			{
				return false;
			}
		}
		if (!WriteTextAtomically(Context.DeploymentPath, Deployment, OutError) ||
			(!FirstPlayRequest.IsEmpty() && !WriteTextAtomically(
				Context.FirstPlayRequestPath,
				FirstPlayRequest,
				OutError)))
		{
			return false;
		}
		for (const FString& SidecarPath : SidecarDeletes)
		{
			if (IFileManager::Get().FileExists(*SidecarPath) &&
				!IFileManager::Get().Delete(*SidecarPath, false, true))
			{
				OutError = FString::Printf(
					TEXT("Cannot remove renamed identity sidecar '%s'."),
					*SidecarPath);
				return false;
			}
		}
		if (Context.SourcePath != Target.SourcePath &&
			IFileManager::Get().FileExists(*Context.SourcePath) &&
			!IFileManager::Get().Delete(*Context.SourcePath, false, true))
		{
			OutError = FString::Printf(
				TEXT("Cannot remove renamed source '%s'."),
				*Context.SourcePath);
			return false;
		}
		return true;
	}
	bool PublishDeleteExternalFiles(
		const FClassOperationContext& Context,
		const FString& Deployment,
		bool bDeleteFirstPlayRequest,
		FString& OutError)
	{
		if (!WriteTextAtomically(Context.DeploymentPath, Deployment, OutError))
		{
			return false;
		}
		if (IFileManager::Get().FileExists(*Context.SourcePath) &&
			!IFileManager::Get().Delete(*Context.SourcePath, false, true))
		{
			OutError = FString::Printf(
				TEXT("Cannot remove deleted Script Class source '%s'."),
				*Context.SourcePath);
			return false;
		}
		const FString SidecarPath = Context.SourcePath + TEXT(".usids");
		if (IFileManager::Get().FileExists(*SidecarPath) &&
			!IFileManager::Get().Delete(*SidecarPath, false, true))
		{
			OutError = FString::Printf(
				TEXT("Cannot remove deleted Script Class identity sidecar '%s'."),
				*SidecarPath);
			return false;
		}
		if (bDeleteFirstPlayRequest &&
			IFileManager::Get().FileExists(*Context.FirstPlayRequestPath) &&
			!IFileManager::Get().Delete(*Context.FirstPlayRequestPath, false, true))
		{
			OutError = FString::Printf(
				TEXT("Cannot remove deleted Script Class first-Play request '%s'."),
				*Context.FirstPlayRequestPath);
			return false;
		}
		return true;
	}
	void ConfigureTargetScriptAsset(
		UFinareAsset& ScriptAsset,
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FGuid& ClassId)
	{
		ScriptAsset.Modify();
		ScriptAsset.ScriptClassId = ClassId;
		ScriptAsset.GeneratedClassPath = FSoftClassPath(Target.BlueprintClassPath);
		ScriptAsset.ScriptTypeName = Target.ManagedTypeName;
		ScriptAsset.SourcePath = Target.ConfiguredSourcePath;
		ScriptAsset.DeclarationAssetPath = Target.DeclarationAssetPath;
		ScriptAsset.MarkPackageDirty();
	}
	bool SaveClassPackages(
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		FString& OutError)
	{
		if (Blueprint == nullptr || ScriptAsset == nullptr)
		{
			OutError = TEXT("Cannot save the complete Script Class asset transaction.");
			return false;
		}
		FSavePackageArgs SaveArguments;
		SaveArguments.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArguments.SaveFlags = SAVE_None;
		const FString BlueprintFilename = FPackageName::LongPackageNameToFilename(
			Blueprint->GetOutermost()->GetName(),
			FPackageName::GetAssetPackageExtension());
		const FString ScriptAssetFilename = FPackageName::LongPackageNameToFilename(
			ScriptAsset->GetOutermost()->GetName(),
			FPackageName::GetAssetPackageExtension());
		if (!UPackage::SavePackage(
				Blueprint->GetOutermost(),
				Blueprint,
				*BlueprintFilename,
				SaveArguments) ||
			!UPackage::SavePackage(
				ScriptAsset->GetOutermost(),
				ScriptAsset,
				*ScriptAssetFilename,
				SaveArguments))
		{
			OutError = TEXT("Cannot save the complete Script Class asset transaction.");
			return false;
		}
		return true;
	}
	void FillResult(
		const TCHAR* Operation,
		const FString& TransactionId,
		const FTargetIdentity& Target,
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		FFinareClassAssetOperationResult& OutResult)
	{
		OutResult.Operation = Operation;
		OutResult.TransactionId = TransactionId;
		OutResult.BlueprintAssetPath = Target.BlueprintAssetPath;
		OutResult.ScriptAssetPath = Target.ScriptAssetObjectPath;
		OutResult.SourcePath = Target.SourcePath;
		OutResult.ManagedTypeName = Target.ManagedTypeName;
		OutResult.Blueprint = Blueprint;
		OutResult.ScriptAsset = ScriptAsset;
	}
	void FillDeleteResult(
		const FClassOperationContext& Context,
		const FString& TransactionId,
		FFinareClassAssetOperationResult& OutResult)
	{
		OutResult.Operation = TEXT("delete");
		OutResult.TransactionId = TransactionId;
		OutResult.BlueprintAssetPath = GetBlueprintAssetPath(Context);
		OutResult.ScriptAssetPath = GetScriptAssetObjectPath(Context);
		OutResult.SourcePath = Context.SourcePath;
		OutResult.ManagedTypeName = Context.ManagedTypeName;
		OutResult.Blueprint = Context.Blueprint;
		OutResult.ScriptAsset = Context.ScriptAsset;
	}
	bool ShouldFail(
		EFinareClassAssetOperationFailurePoint Actual,
		EFinareClassAssetOperationFailurePoint Requested,
		FString& OutError)
	{
		if (Actual != Requested)
		{
			return false;
		}
		OutError = FString::Printf(
			TEXT("Injected Script Class transaction failure at phase %d."),
			static_cast<int32>(Actual));
		return true;
	}
	void CloseReceiptAfterRollback(
		UE::Finare::ClassOperationJournal::FReceipt& Receipt,
		bool bRolledBack,
		FString& InOutRollbackError)
	{
		if (!bRolledBack)
		{
			return;
		}
		FString CloseError;
		if (!UE::Finare::ClassOperationJournal::Close(Receipt, CloseError))
		{
			if (!InOutRollbackError.IsEmpty())
			{
				InOutRollbackError += TEXT("; ");
			}
			InOutRollbackError += TEXT("cannot close recovery receipt: ") + CloseError;
		}
	}
	bool RollbackRename(
		FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TArray<FFileSnapshot>& FileSnapshots,
		const TArray<FName>& UEReferencerPackages,
		bool bRestoreExternalFiles,
		FString& OutError)
	{
		TArray<FString> Failures;
		Context.ScriptAsset->Modify();
		Context.ScriptAsset->GeneratedClassPath = FSoftClassPath(FString::Printf(
			TEXT("%s.%s_C"),
			*Context.BlueprintPackagePath,
			*Context.OldTypeName));
		Context.ScriptAsset->ScriptTypeName = Context.ManagedTypeName;
		Context.ScriptAsset->SourcePath = Context.ConfiguredSourcePath;
		Context.ScriptAsset->DeclarationAssetPath = Context.DeclarationAssetPath;

		const FString OldDirectory = FPackageName::GetLongPackagePath(
			Context.BlueprintPackagePath);
		const FString OldSidecarDirectory = FPackageName::GetLongPackagePath(
			Context.ScriptAssetPackagePath);
		const FString OldSidecarName = FPackageName::GetLongPackageAssetName(
			Context.ScriptAssetPackagePath);
		TArray<FAssetRenameData> ReverseRenames;
		ReverseRenames.Emplace(Context.Blueprint, OldDirectory, Context.OldTypeName);
		ReverseRenames.Emplace(Context.ScriptAsset, OldSidecarDirectory, OldSidecarName);
		{
			FScopedAssetToolsMutation Mutation;
			if (!FAssetToolsModule::GetModule().Get().RenameAssets(ReverseRenames))
			{
				Failures.Add(TEXT("cannot restore renamed UE assets"));
			}
		}
		const FString TargetObjectPaths[] = {
			Target.BlueprintAssetPath,
			Target.ScriptAssetObjectPath,
		};
		TArray<FString> RepairedPackages;
		FString ReferenceRepairError;
		if (!FixupRedirectorsAndVerify(
			TArray<FString>(TargetObjectPaths, UE_ARRAY_COUNT(TargetObjectPaths)),
			UEReferencerPackages,
			BuildRenameSoftPathRedirects(Context, Target, true),
			RepairedPackages,
			ReferenceRepairError))
		{
			Failures.Add(TEXT("cannot repair rollback redirectors: ") +
				ReferenceRepairError);
		}
		const FString TargetPackages[] = {
			Target.BlueprintPackagePath,
			Target.ScriptAssetPackagePath,
		};
		for (const FString& PackageName : TargetPackages)
		{
			const FString Filename = FPackageName::LongPackageNameToFilename(
				PackageName,
				FPackageName::GetAssetPackageExtension());
			if (IFileManager::Get().FileExists(*Filename) &&
				!IFileManager::Get().Delete(*Filename, false, true))
			{
				Failures.Add(FString::Printf(
					TEXT("cannot remove rollback package '%s'"),
					*Filename));
			}
		}
		FString RestoreError;
		if (bRestoreExternalFiles && !RestoreFiles(FileSnapshots, RestoreError))
		{
			Failures.Add(RestoreError);
		}
		FString SaveError;
		if (!SaveClassPackages(Context.Blueprint, Context.ScriptAsset, SaveError))
		{
			Failures.Add(SaveError);
		}
		OutError = FString::Join(Failures, TEXT("; "));
		return Failures.IsEmpty();
	}
	bool RollbackDuplicate(
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		const TArray<FFileSnapshot>& FileSnapshots,
		bool bRestoreExternalFiles,
		FString& OutError)
	{
		TArray<FString> Failures;
		if (Blueprint != nullptr || ScriptAsset != nullptr)
		{
			TArray<UObject*> Objects;
			if (Blueprint != nullptr)
			{
				Objects.Add(Blueprint);
			}
			if (ScriptAsset != nullptr)
			{
				Objects.Add(ScriptAsset);
			}
			FScopedAssetToolsMutation Mutation;
			if (ObjectTools::DeleteObjectsUnchecked(Objects) != Objects.Num())
			{
				Failures.Add(TEXT("cannot remove duplicated UE assets"));
			}
		}
		FString RestoreError;
		if (bRestoreExternalFiles && !RestoreFiles(FileSnapshots, RestoreError))
		{
			Failures.Add(RestoreError);
		}
		OutError = FString::Join(Failures, TEXT("; "));
		return Failures.IsEmpty();
	}
}
