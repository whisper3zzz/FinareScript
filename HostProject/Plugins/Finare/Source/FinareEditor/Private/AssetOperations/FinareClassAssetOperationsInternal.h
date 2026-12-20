#pragma once

#include "FinareClassAssetOperations.h"

#include "FinareClassOperationJournal.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Internationalization/Regex.h"
#include "Interfaces/IPluginManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ObjectTools.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "FinareActor.h"
#include "FinareAsset.h"
#include "FinareEditorPaths.h"
#include "FinareBlueprint.h"
#include "FinareComponent.h"
#include "FinareProjectSetup.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/SavePackage.h"

THIRD_PARTY_INCLUDES_START
#include <openssl/sha.h>
THIRD_PARTY_INCLUDES_END

namespace UE::Finare::ClassAssetOperations::Private
{
	using FFileSnapshot = UE::Finare::ClassOperationJournal::FSnapshot;
	extern bool GAssetToolsMutationActive;

	class FScopedAssetToolsMutation
	{
	public:
		FScopedAssetToolsMutation()
		{
			check(!GAssetToolsMutationActive);
			GAssetToolsMutationActive = true;
		}

		~FScopedAssetToolsMutation()
		{
			GAssetToolsMutationActive = false;
		}
	};
	struct FClassOperationContext
	{
		UFinareAsset* ScriptAsset = nullptr;
		UBlueprint* Blueprint = nullptr;
		FString ProjectRoot;
		FString DeploymentPath;
		FString FirstPlayRequestPath;
		FString ManagedProjectPath;
		FString CliExecutable;
		FString SourcePath;
		FString ConfiguredSourcePath;
		FString BlueprintPackagePath;
		FString ScriptAssetPackagePath;
		FString OldTypeName;
		FString ManagedNamespace;
		FString ManagedTypeName;
		FString DeclarationAssetPath;
		FString ClassId;
		FString Source;
		TSharedPtr<FJsonObject> DeploymentRoot;
		TArray<uint8> OriginalDeploymentBytes;
	};
	struct FTargetIdentity
	{
		FString TypeName;
		FString BlueprintPackagePath;
		FString BlueprintPackageDirectory;
		FString BlueprintAssetPath;
		FString BlueprintClassPath;
		FString ScriptAssetName;
		FString ScriptAssetPackagePath;
		FString ScriptAssetObjectPath;
		FString SourcePath;
		FString ConfiguredSourcePath;
		FString ManagedTypeName;
		FString DeclarationAssetPath;
		FString ClassId;
	};
	struct FManagedReferenceEdit
	{
		int32 Start = 0;
		int32 Length = 0;
		int32 Line = 0;
		int32 Column = 0;
		FString Kind;
		FString OriginalText;
		FString Replacement;
	};
	struct FManagedReferenceDocument
	{
		FString LogicalPath;
		FString Path;
		FString TargetPath;
		FString SourceDigest;
		TArray<FManagedReferenceEdit> Edits;
	};
	struct FManagedReferencePlan
	{
		FString ManagedTypeName;
		FString ReplacementTypeName;
		TArray<FManagedReferenceDocument> Documents;
	};
	struct FManagedIdentityDocument
	{
		FString SourcePath;
		FString TargetPath;
		FString SourceDigest;
		FString SourceSidecarDigest;
		bool bHasSourceSidecarDigest = false;
		bool bPreserveIdentity = false;
		FString TargetSidecarPath;
		FString IdentitySidecarJson;
		bool bHasIdentitySidecarJson = false;
	};
	struct FManagedIdentityPlan
	{
		FString ProjectPath;
		FString SemanticConfigurationId;
		TArray<FManagedIdentityDocument> Documents;
	};
	struct FManagedIdentityTransition
	{
		FString SourcePath;
		FString TargetPath;
		bool bPreserveIdentity = false;
	};

	bool IsManagedIdentifier(const FString& Value);
	bool ReadJsonFile(const FString& Path, TSharedPtr<FJsonObject>& OutRoot, FString& OutError);
	FString ResolveRelativeTo(const FString& BaseDirectory, const FString& Value);
	bool WriteBytesAtomically(
		const FString& Path,
		const TArray<uint8>& Bytes,
		FString& OutError);
	bool WriteTextAtomically(const FString& Path, const FString& Text, FString& OutError);
	bool CaptureFile(const FString& Path, FFileSnapshot& OutSnapshot, FString& OutError);
	bool RestoreFiles(const TArray<FFileSnapshot>& Snapshots, FString& OutError);
	bool VerifyFilesUnchanged(
		const TArray<FFileSnapshot>& Snapshots,
		FString& OutError);
	bool SerializeJson(
		const TSharedRef<FJsonObject>& Root,
		FString& OutJson,
		FString& OutError);
	FString QuoteProcessArgument(const FString& Value);
	bool ComputeSourceDigest(const TArray<uint8>& Bytes, FString& OutDigest);
	bool ParseManagedReferencePlan(
		const FString& PlanPath,
		const FString& ExpectedManagedTypeName,
		const FString& ExpectedReplacementTypeName,
		FManagedReferencePlan& OutPlan,
		FString& OutError);
	bool RunManagedReferencePlanner(
		const FClassOperationContext& Context,
		const FString& ReplacementTypeName,
		const FString& TransactionId,
		FManagedReferencePlan& OutPlan,
		FString& OutError);
	bool ParseNullableStringField(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* FieldName,
		bool& bOutPresent,
		FString& OutValue,
		FString& OutError);
	bool ValidateManagedSidecarJson(
		const FString& SidecarJson,
		const FString& ExpectedSourcePath,
		const FString& TargetSource,
		FString& OutError);
	const TArray<uint8>* FindOutputBytes(
		const TMap<FString, TArray<uint8>>& Outputs,
		const FString& Path);
	const FFileSnapshot* FindSnapshot(
		const TArray<FFileSnapshot>& Snapshots,
		const FString& Path);
	FString GetManagedTransitionTargetPath(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FManagedReferenceDocument& Reference);
	bool ParseManagedIdentityPlan(
		const FString& PlanPath,
		const TArray<FManagedIdentityTransition>& Transitions,
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TMap<FString, TArray<uint8>>& SourceOutputs,
		const TArray<FFileSnapshot>& Snapshots,
		FManagedIdentityPlan& OutPlan,
		TMap<FString, TArray<uint8>>& OutSidecarOutputs,
		TArray<FString>& OutSidecarDeletes,
		FString& OutError);
	bool RunManagedIdentityPlanner(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FManagedReferencePlan& ReferencePlan,
		const TMap<FString, TArray<uint8>>& SourceOutputs,
		const TArray<FFileSnapshot>& Snapshots,
		const FString& TransactionId,
		const bool bPreserveIdentity,
		FManagedIdentityPlan& OutPlan,
		TMap<FString, TArray<uint8>>& OutSidecarOutputs,
		TArray<FString>& OutSidecarDeletes,
		FString& OutError);
	UFinareAsset* GetBlueprintScriptAsset(UBlueprint* Blueprint);
	bool SetBlueprintScriptAsset(
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		FString& OutError);
	bool BuildContext(
		UFinareAsset* ScriptAsset,
		FClassOperationContext& OutContext,
		FString& OutError);
	bool BuildTarget(
		const FClassOperationContext& Context,
		const FString& TargetBlueprintPackagePath,
		const FGuid& ClassId,
		FTargetIdentity& OutTarget,
		FString& OutError);
	bool ReplaceUniqueCapture(
		FString& Source,
		const FRegexPattern& Pattern,
		int32 CaptureIndex,
		const FString& Expected,
		const FString& Replacement,
		const TCHAR* Description,
		FString& OutError);
	bool ReplaceOptionalUniqueCapture(
		FString& Source,
		const FRegexPattern& Pattern,
		int32 CaptureIndex,
		const FString& Expected,
		const FString& Replacement,
		const TCHAR* Description,
		FString& OutError);
	bool TransformSourceText(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FString Source,
		bool bReplaceClassDeclaration,
		FString& OutSource,
		FString& OutError);
	bool TransformSource(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FString& OutSource,
		FString& OutError);
	TSharedPtr<FJsonObject> FindDeploymentEntry(
		const FClassOperationContext& Context,
		TArray<TSharedPtr<FJsonValue>>& OutScripts,
		FString& OutError);
	bool BuildDeployment(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		bool bDuplicate,
		FString& OutJson,
		FString& OutError);
	bool BuildDeleteDeployment(
		const FClassOperationContext& Context,
		FString& OutJson,
		FString& OutError);
	FString GetBlueprintAssetPath(const FClassOperationContext& Context);
	FString GetScriptAssetObjectPath(const FClassOperationContext& Context);
	bool ShouldDeleteFirstPlayRequest(
		const FClassOperationContext& Context,
		bool& bOutDelete,
		FString& OutError);
	bool ValidateNoExternalAssetReferencers(
		const FClassOperationContext& Context,
		FString& OutError);
	bool CollectExternalAssetReferencers(
		const FClassOperationContext& Context,
		TArray<FName>& OutReferencers,
		FString& OutError);
	bool BuildFirstPlayRequest(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FString& OutJson,
		FString& OutError);
	bool CaptureExternalSnapshots(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TArray<FString>& AdditionalPaths,
		TArray<FFileSnapshot>& OutSnapshots,
		FString& OutError);
	bool CaptureSnapshotIfMissing(
		const FString& Path,
		TArray<FFileSnapshot>& Snapshots,
		FString& OutError);
	void AddPackageFileCandidates(
		const FString& PackagePath,
		TArray<FString>& OutPaths);
	bool BuildRecoverySnapshots(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TArray<FFileSnapshot>& ExternalSnapshots,
		const TArray<FName>& AdditionalPackageNames,
		TArray<FFileSnapshot>& OutSnapshots,
		FString& OutError);
	bool FixupRedirectorsAndVerify(
		const TArray<FString>& RedirectorObjectPaths,
		const TArray<FName>& ExpectedReferencerPackages,
		const TMap<FSoftObjectPath, FSoftObjectPath>& SoftPathRedirects,
		TArray<FString>& OutRepairedPackages,
		FString& OutError);
	TMap<FSoftObjectPath, FSoftObjectPath> BuildRenameSoftPathRedirects(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		bool bReverse);
	const FFileSnapshot* FindSnapshot(
		const TArray<FFileSnapshot>& Snapshots,
		const FString& Path);
	bool EncodeTextLikeSnapshot(
		const FString& Text,
		const FFileSnapshot& Snapshot,
		TArray<uint8>& OutBytes,
		FString& OutError);
	bool ValidateManagedReferencePlanSnapshots(
		const FManagedReferencePlan& Plan,
		const TArray<FFileSnapshot>& Snapshots,
		FString& OutError);
	bool BuildManagedRenameOutputs(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FManagedReferencePlan& Plan,
		const TArray<FFileSnapshot>& Snapshots,
		TMap<FString, TArray<uint8>>& OutOutputs,
		FString& OutError);
	bool BuildManagedDuplicateOutputs(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FManagedReferencePlan& InOutPlan,
		const TArray<FFileSnapshot>& Snapshots,
		TMap<FString, TArray<uint8>>& OutOutputs,
		FString& OutError);
	bool ValidateDeleteManagedReferencePlan(
		const FClassOperationContext& Context,
		const FManagedReferencePlan& Plan,
		FString& OutError);
	bool CaptureDeleteExternalSnapshots(
		const FClassOperationContext& Context,
		const TArray<FString>& AdditionalPaths,
		TArray<FFileSnapshot>& OutSnapshots,
		FString& OutError);
	bool PublishExternalFiles(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TMap<FString, TArray<uint8>>& SourceOutputs,
		const TMap<FString, TArray<uint8>>& SidecarOutputs,
		const FString& Deployment,
		const FString& FirstPlayRequest,
		bool bRename,
		FString& OutError);
	bool PublishManagedRenameExternalFiles(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TMap<FString, TArray<uint8>>& SourceOutputs,
		const TMap<FString, TArray<uint8>>& SidecarOutputs,
		const TArray<FString>& SidecarDeletes,
		const FString& Deployment,
		const FString& FirstPlayRequest,
		FString& OutError);
	bool PublishDeleteExternalFiles(
		const FClassOperationContext& Context,
		const FString& Deployment,
		bool bDeleteFirstPlayRequest,
		FString& OutError);
	void ConfigureTargetScriptAsset(
		UFinareAsset& ScriptAsset,
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FGuid& ClassId);
	bool SaveClassPackages(
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		FString& OutError);
	void FillResult(
		const TCHAR* Operation,
		const FString& TransactionId,
		const FTargetIdentity& Target,
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		FFinareClassAssetOperationResult& OutResult);
	void FillDeleteResult(
		const FClassOperationContext& Context,
		const FString& TransactionId,
		FFinareClassAssetOperationResult& OutResult);
	bool ShouldFail(
		EFinareClassAssetOperationFailurePoint Actual,
		EFinareClassAssetOperationFailurePoint Requested,
		FString& OutError);
	void CloseReceiptAfterRollback(
		UE::Finare::ClassOperationJournal::FReceipt& Receipt,
		bool bRolledBack,
		FString& InOutRollbackError);
	bool RollbackRename(
		FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TArray<FFileSnapshot>& FileSnapshots,
		const TArray<FName>& UEReferencerPackages,
		bool bRestoreExternalFiles,
		FString& OutError);
	bool RollbackDuplicate(
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		const TArray<FFileSnapshot>& FileSnapshots,
		bool bRestoreExternalFiles,
		FString& OutError);
}
