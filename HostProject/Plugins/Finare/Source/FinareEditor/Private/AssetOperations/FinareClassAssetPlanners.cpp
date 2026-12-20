#include "AssetOperations/FinareClassAssetOperationsInternal.h"

namespace UE::Finare::ClassAssetOperations::Private
{
	bool IsManagedIdentifier(const FString& Value)
	{
		FRegexMatcher Matcher(
			FRegexPattern(TEXT("^[A-Za-z_][A-Za-z0-9_]*$")),
			Value);
		return Matcher.FindNext();
	}
	bool ReadJsonFile(const FString& Path, TSharedPtr<FJsonObject>& OutRoot, FString& OutError)
	{
		FString Json;
		if (!FFileHelper::LoadFileToString(Json, *Path))
		{
			OutError = FString::Printf(TEXT("Cannot read '%s'."), *Path);
			return false;
		}
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (!FJsonSerializer::Deserialize(Reader, OutRoot) || !OutRoot.IsValid())
		{
			OutError = FString::Printf(
				TEXT("Invalid JSON in '%s': %s"),
				*Path,
				*Reader->GetErrorMessage());
			return false;
		}
		return true;
	}
	FString ResolveRelativeTo(const FString& BaseDirectory, const FString& Value)
	{
		FString Result = Value;
		if (FPaths::IsRelative(Result))
		{
			Result = FPaths::Combine(BaseDirectory, Result);
		}
		Result = FPaths::ConvertRelativePathToFull(Result);
		FPaths::NormalizeFilename(Result);
		return Result;
	}
	bool WriteBytesAtomically(
		const FString& Path,
		const TArray<uint8>& Bytes,
		FString& OutError)
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		const FString Temporary = Path + TEXT(".finare-class-op.tmp");
		if (!FFileHelper::SaveArrayToFile(Bytes, *Temporary))
		{
			IFileManager::Get().Delete(*Temporary, false, true);
			OutError = FString::Printf(TEXT("Cannot write '%s'."), *Temporary);
			return false;
		}
		if (!IFileManager::Get().Move(*Path, *Temporary, true, true, false, true))
		{
			IFileManager::Get().Delete(*Temporary, false, true);
			OutError = FString::Printf(TEXT("Cannot publish '%s'."), *Path);
			return false;
		}
		return true;
	}
	bool WriteTextAtomically(const FString& Path, const FString& Text, FString& OutError)
	{
		FTCHARToUTF8 Utf8(*Text);
		TArray<uint8> Bytes;
		Bytes.Append(
			reinterpret_cast<const uint8*>(Utf8.Get()),
			Utf8.Length());
		return WriteBytesAtomically(Path, Bytes, OutError);
	}
	bool CaptureFile(const FString& Path, FFileSnapshot& OutSnapshot, FString& OutError)
	{
		return UE::Finare::ClassOperationJournal::CaptureSnapshot(
			Path,
			OutSnapshot,
			OutError);
	}
	bool RestoreFiles(const TArray<FFileSnapshot>& Snapshots, FString& OutError)
	{
		TArray<FString> Failures;
		for (const FFileSnapshot& Snapshot : Snapshots)
		{
			FString RestoreError;
			if (Snapshot.bExisted)
			{
				if (!WriteBytesAtomically(Snapshot.Path, Snapshot.Bytes, RestoreError))
				{
					Failures.Add(RestoreError);
				}
			}
			else if (IFileManager::Get().FileExists(*Snapshot.Path) &&
				!IFileManager::Get().Delete(*Snapshot.Path, false, true))
			{
				Failures.Add(FString::Printf(
					TEXT("Cannot remove newly published file '%s'."),
					*Snapshot.Path));
			}
		}
		OutError = FString::Join(Failures, TEXT("; "));
		return Failures.IsEmpty();
	}
	bool VerifyFilesUnchanged(
		const TArray<FFileSnapshot>& Snapshots,
		FString& OutError)
	{
		for (const FFileSnapshot& Snapshot : Snapshots)
		{
			const bool bExists = IFileManager::Get().FileExists(*Snapshot.Path);
			if (bExists != Snapshot.bExisted)
			{
				OutError = FString::Printf(
					TEXT("Script Class transaction conflict: '%s' changed after preflight."),
					*Snapshot.Path);
				return false;
			}
			if (!bExists)
			{
				continue;
			}
			TArray<uint8> CurrentBytes;
			if (!FFileHelper::LoadFileToArray(CurrentBytes, *Snapshot.Path) ||
				CurrentBytes != Snapshot.Bytes)
			{
				OutError = FString::Printf(
					TEXT("Script Class transaction conflict: '%s' changed after preflight."),
					*Snapshot.Path);
				return false;
			}
		}
		return true;
	}
	bool SerializeJson(
		const TSharedRef<FJsonObject>& Root,
		FString& OutJson,
		FString& OutError)
	{
		OutJson.Reset();
		const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&OutJson);
		if (!FJsonSerializer::Serialize(Root, Writer))
		{
			OutError = TEXT("Cannot serialize the Script Class transaction JSON.");
			return false;
		}
		OutJson.AppendChar(TEXT('\n'));
		return true;
	}
	FString QuoteProcessArgument(const FString& Value)
	{
		FString Escaped = Value;
		Escaped.ReplaceInline(TEXT("\""), TEXT("\\\""));
		return FString::Printf(TEXT("\"%s\""), *Escaped);
	}
	bool ComputeSourceDigest(const TArray<uint8>& Bytes, FString& OutDigest)
	{
		uint8 Digest[SHA256_DIGEST_LENGTH]{};
		if (SHA256(
			Bytes.GetData(),
			static_cast<size_t>(Bytes.Num()),
			Digest) == nullptr)
		{
			return false;
		}
		OutDigest = TEXT("sha256:") +
			BytesToHex(Digest, SHA256_DIGEST_LENGTH).ToLower();
		return true;
	}
	bool ParseManagedReferencePlan(
		const FString& PlanPath,
		const FString& ExpectedManagedTypeName,
		const FString& ExpectedReplacementTypeName,
		FManagedReferencePlan& OutPlan,
		FString& OutError)
	{
		TSharedPtr<FJsonObject> Root;
		if (!ReadJsonFile(PlanPath, Root, OutError))
		{
			return false;
		}
		FString SchemaVersion;
		FString ManagedTypeName;
		FString ReplacementTypeName;
		if (!Root->TryGetStringField(TEXT("schemaVersion"), SchemaVersion) ||
			SchemaVersion != TEXT("unifiedscript.csharp-type-reference-plan/v0.1") ||
			!Root->TryGetStringField(TEXT("managedTypeName"), ManagedTypeName) ||
			ManagedTypeName != ExpectedManagedTypeName)
		{
			OutError = TEXT("Managed reference plan identity does not match the Script Class transaction.");
			return false;
		}
		Root->TryGetStringField(TEXT("replacementTypeName"), ReplacementTypeName);
		if (ReplacementTypeName != ExpectedReplacementTypeName)
		{
			OutError = TEXT("Managed reference plan replacement does not match the Script Class transaction.");
			return false;
		}

		const TArray<TSharedPtr<FJsonValue>>* DocumentValues = nullptr;
		if (!Root->TryGetArrayField(TEXT("documents"), DocumentValues) ||
			DocumentValues == nullptr)
		{
			OutError = TEXT("Managed reference plan documents are unavailable.");
			return false;
		}
		FManagedReferencePlan Plan;
		Plan.ManagedTypeName = ManagedTypeName;
		Plan.ReplacementTypeName = ReplacementTypeName;
		for (const TSharedPtr<FJsonValue>& DocumentValue : *DocumentValues)
		{
			const TSharedPtr<FJsonObject> DocumentObject =
				DocumentValue.IsValid() ? DocumentValue->AsObject() : nullptr;
			FManagedReferenceDocument Document;
			if (!DocumentObject.IsValid() ||
				!DocumentObject->TryGetStringField(TEXT("logicalPath"), Document.LogicalPath) ||
				!DocumentObject->TryGetStringField(TEXT("path"), Document.Path) ||
				!DocumentObject->TryGetStringField(TEXT("sourceDigest"), Document.SourceDigest))
			{
				OutError = TEXT("Managed reference plan contains an invalid document.");
				return false;
			}
			Document.Path = FPaths::ConvertRelativePathToFull(Document.Path);
			FPaths::NormalizeFilename(Document.Path);
			const TArray<TSharedPtr<FJsonValue>>* EditValues = nullptr;
			if (!DocumentObject->TryGetArrayField(TEXT("edits"), EditValues) ||
				EditValues == nullptr || EditValues->IsEmpty())
			{
				OutError = TEXT("Managed reference plan contains an empty document edit set.");
				return false;
			}
			for (const TSharedPtr<FJsonValue>& EditValue : *EditValues)
			{
				const TSharedPtr<FJsonObject> EditObject =
					EditValue.IsValid() ? EditValue->AsObject() : nullptr;
				double Start = 0.0;
				double Length = 0.0;
				double Line = 0.0;
				double Column = 0.0;
				FManagedReferenceEdit Edit;
				if (!EditObject.IsValid() ||
					!EditObject->TryGetNumberField(TEXT("start"), Start) ||
					!EditObject->TryGetNumberField(TEXT("length"), Length) ||
					!EditObject->TryGetNumberField(TEXT("line"), Line) ||
					!EditObject->TryGetNumberField(TEXT("column"), Column) ||
					!EditObject->TryGetStringField(TEXT("kind"), Edit.Kind) ||
					!EditObject->TryGetStringField(TEXT("originalText"), Edit.OriginalText))
				{
					OutError = TEXT("Managed reference plan contains an invalid edit.");
					return false;
				}
				EditObject->TryGetStringField(TEXT("replacement"), Edit.Replacement);
				Edit.Start = static_cast<int32>(Start);
				Edit.Length = static_cast<int32>(Length);
				Edit.Line = static_cast<int32>(Line);
				Edit.Column = static_cast<int32>(Column);
				if (Edit.Start < 0 || Edit.Length <= 0 || Edit.Line <= 0 ||
					Edit.Column <= 0 ||
					(!ExpectedReplacementTypeName.IsEmpty() &&
						Edit.Replacement != ExpectedReplacementTypeName))
				{
					OutError = TEXT("Managed reference plan edit is outside the supported transaction contract.");
					return false;
				}
				Document.Edits.Add(MoveTemp(Edit));
			}
			Document.Edits.Sort(
				[](const FManagedReferenceEdit& Left, const FManagedReferenceEdit& Right)
				{
					return Left.Start < Right.Start;
				});
			Plan.Documents.Add(MoveTemp(Document));
		}
		OutPlan = MoveTemp(Plan);
		return true;
	}
	bool RunManagedReferencePlanner(
		const FClassOperationContext& Context,
		const FString& ReplacementTypeName,
		const FString& TransactionId,
		FManagedReferencePlan& OutPlan,
		FString& OutError)
	{
		const FString PlanDirectory = FPaths::Combine(
			Context.ProjectRoot,
			TEXT("Saved/Finare/ClassOperations"));
		IFileManager::Get().MakeDirectory(*PlanDirectory, true);
		const FString PlanPath = FPaths::Combine(
			PlanDirectory,
			TransactionId + TEXT(".references.json"));
		FString Arguments = FString::Printf(
			TEXT("script-class-reference-plan %s --type %s --out %s --configuration Debug"),
			*QuoteProcessArgument(Context.ManagedProjectPath),
			*QuoteProcessArgument(Context.ManagedTypeName),
			*QuoteProcessArgument(PlanPath));
		FString DotNetExecutable = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::EngineDir(),
			TEXT("Binaries/ThirdParty/DotNet/10.0/win-x64/dotnet.exe")));
		FPaths::NormalizeFilename(DotNetExecutable);
		if (IFileManager::Get().FileExists(*DotNetExecutable))
		{
			Arguments += TEXT(" --dotnet ") + QuoteProcessArgument(DotNetExecutable);
		}
		if (!ReplacementTypeName.IsEmpty())
		{
			Arguments += TEXT(" --new-name ") + QuoteProcessArgument(ReplacementTypeName);
		}

		int32 ReturnCode = INDEX_NONE;
		FString StandardOutput;
		FString StandardError;
		if (!FPlatformProcess::ExecProcess(
				*Context.CliExecutable,
				*Arguments,
				&ReturnCode,
				&StandardOutput,
				&StandardError) ||
			ReturnCode != 0)
		{
			StandardError.TrimStartAndEndInline();
			StandardOutput.TrimStartAndEndInline();
			OutError = FString::Printf(
				TEXT("Managed reference planning failed with exit code %d: %s"),
				ReturnCode,
				*(StandardError.IsEmpty() ? StandardOutput : StandardError));
			return false;
		}
		if (!ParseManagedReferencePlan(
			PlanPath,
			Context.ManagedTypeName,
			ReplacementTypeName,
			OutPlan,
			OutError))
		{
			return false;
		}
		IFileManager::Get().Delete(*PlanPath, false, true);
		return true;
	}
	bool ParseNullableStringField(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* FieldName,
		bool& bOutPresent,
		FString& OutValue,
		FString& OutError)
	{
		bOutPresent = false;
		OutValue.Reset();
		const TSharedPtr<FJsonValue>* Value = Object->Values.Find(FieldName);
		if (Value == nullptr || !Value->IsValid())
		{
			OutError = FString::Printf(TEXT("Identity plan is missing '%s'."), FieldName);
			return false;
		}
		if ((*Value)->IsNull())
		{
			return true;
		}
		bOutPresent = true;
		if (!(*Value)->TryGetString(OutValue))
		{
			OutError = FString::Printf(TEXT("Identity plan field '%s' must be a string or null."), FieldName);
			return false;
		}
		return true;
	}
	bool ValidateManagedSidecarJson(
		const FString& SidecarJson,
		const FString& ExpectedSourcePath,
		const FString& TargetSource,
		FString& OutError)
	{
		TSharedPtr<FJsonObject> Sidecar;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(SidecarJson);
		if (!FJsonSerializer::Deserialize(Reader, Sidecar) || !Sidecar.IsValid())
		{
			OutError = TEXT("Identity plan returned malformed identitySidecarJson.");
			return false;
		}
		FString SchemaVersion;
		FString SourcePath;
		FString SourceDigest;
		if (!Sidecar->TryGetStringField(TEXT("schemaVersion"), SchemaVersion) ||
			SchemaVersion != TEXT("unifiedscript.identity/v0.1") ||
			!Sidecar->TryGetStringField(TEXT("sourcePath"), SourcePath) ||
			!FPaths::IsSamePath(SourcePath, ExpectedSourcePath) ||
			!Sidecar->TryGetStringField(TEXT("sourceDigest"), SourceDigest))
		{
			OutError = TEXT("Identity plan returned an invalid identity sidecar identity.");
			return false;
		}
		FTCHARToUTF8 Utf8(*TargetSource);
		TArray<uint8> TextBytes;
		TextBytes.Append(
			reinterpret_cast<const uint8*>(Utf8.Get()),
			Utf8.Length());
		FString ExpectedDigest;
		if (!ComputeSourceDigest(TextBytes, ExpectedDigest) || SourceDigest != ExpectedDigest)
		{
			OutError = TEXT("Identity plan sidecar sourceDigest does not match the final source text.");
			return false;
		}
		return true;
	}
	const TArray<uint8>* FindOutputBytes(
		const TMap<FString, TArray<uint8>>& Outputs,
		const FString& Path)
	{
		for (const TPair<FString, TArray<uint8>>& Pair : Outputs)
		{
			if (FPaths::IsSamePath(Pair.Key, Path))
			{
				return &Pair.Value;
			}
		}
		return nullptr;
	}
	const FFileSnapshot* FindSnapshot(
		const TArray<FFileSnapshot>& Snapshots,
		const FString& Path);
	FString GetManagedTransitionTargetPath(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const FManagedReferenceDocument& Reference)
	{
		if (!Reference.TargetPath.IsEmpty())
		{
			return Reference.TargetPath;
		}
		return FPaths::IsSamePath(Reference.Path, Context.SourcePath)
			       ? Target.SourcePath
			       : Reference.Path;
	}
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
		FString& OutError)
	{
		TSharedPtr<FJsonObject> Root;
		if (!ReadJsonFile(PlanPath, Root, OutError))
		{
			return false;
		}
		FString SchemaVersion;
		FString ProjectPath;
		FString SemanticConfigurationId;
		if (!Root->TryGetStringField(TEXT("schemaVersion"), SchemaVersion) ||
			SchemaVersion != TEXT("unifiedscript.csharp-source-identity-plan/v0.1") ||
			!Root->TryGetStringField(TEXT("projectPath"), ProjectPath) ||
			!FPaths::IsSamePath(ProjectPath, Context.ManagedProjectPath) ||
			!Root->TryGetStringField(TEXT("semanticConfigurationId"), SemanticConfigurationId) ||
			SemanticConfigurationId.IsEmpty())
		{
			OutError = TEXT("Managed identity plan identity does not match the Script Class transaction.");
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* DocumentValues = nullptr;
		if (!Root->TryGetArrayField(TEXT("documents"), DocumentValues) ||
			DocumentValues == nullptr || DocumentValues->Num() != Transitions.Num())
		{
			OutError = TEXT("Managed identity plan document set does not match the reference plan.");
			return false;
		}

		TArray<bool> SeenTransitions;
		SeenTransitions.Init(false, Transitions.Num());
		FManagedIdentityPlan Parsed;
		Parsed.ProjectPath = ProjectPath;
		Parsed.SemanticConfigurationId = SemanticConfigurationId;
		for (const TSharedPtr<FJsonValue>& Value : *DocumentValues)
		{
			const TSharedPtr<FJsonObject> Object = Value.IsValid() ? Value->AsObject() : nullptr;
			FManagedIdentityDocument Document;
			FString SourcePath;
			FString TargetPath;
			FString SourceDigest;
			bool bPreserveIdentity = false;
			if (!Object.IsValid() ||
				!Object->TryGetStringField(TEXT("sourcePath"), SourcePath) ||
				!Object->TryGetStringField(TEXT("targetPath"), TargetPath) ||
				!Object->TryGetStringField(TEXT("sourceDigest"), SourceDigest) ||
				!Object->TryGetBoolField(TEXT("preserveIdentity"), bPreserveIdentity))
			{
				OutError = TEXT("Managed identity plan contains an invalid document.");
				return false;
			}
			FString NormalizedSourcePath = FPaths::ConvertRelativePathToFull(SourcePath);
			FString NormalizedTargetPath = FPaths::ConvertRelativePathToFull(TargetPath);
			FPaths::NormalizeFilename(NormalizedSourcePath);
			FPaths::NormalizeFilename(NormalizedTargetPath);
			int32 TransitionIndex = INDEX_NONE;
			for (int32 Index = 0; Index < Transitions.Num(); ++Index)
			{
				if (!SeenTransitions[Index] &&
					FPaths::IsSamePath(Transitions[Index].SourcePath, NormalizedSourcePath) &&
					FPaths::IsSamePath(Transitions[Index].TargetPath, NormalizedTargetPath) &&
					Transitions[Index].bPreserveIdentity == bPreserveIdentity)
				{
					TransitionIndex = Index;
					break;
				}
			}
			if (TransitionIndex == INDEX_NONE)
			{
				OutError = TEXT("Managed identity plan contains an unexpected, duplicate, or mismatched transition.");
				return false;
			}
			SeenTransitions[TransitionIndex] = true;
			Document.SourcePath = MoveTemp(NormalizedSourcePath);
			Document.TargetPath = MoveTemp(NormalizedTargetPath);
			Document.SourceDigest = SourceDigest;
			Document.bPreserveIdentity = bPreserveIdentity;
			if (!ParseNullableStringField(
				Object,
				TEXT("sourceSidecarDigest"),
				Document.bHasSourceSidecarDigest,
				Document.SourceSidecarDigest,
				OutError))
			{
				return false;
			}
			if (!Object->TryGetStringField(TEXT("targetSidecarPath"), Document.TargetSidecarPath) ||
				!FPaths::IsSamePath(
					Document.TargetSidecarPath,
					Document.TargetPath + TEXT(".usids")))
			{
				OutError = TEXT("Managed identity plan target sidecar path is invalid.");
				return false;
			}
			Document.TargetSidecarPath = FPaths::ConvertRelativePathToFull(Document.TargetSidecarPath);
			FString TargetSource;
			const TArray<uint8>* SourceBytes = FindOutputBytes(SourceOutputs, Document.TargetPath);
			if (SourceBytes == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Managed identity plan source output is missing '%s'."), *Document.TargetPath);
				return false;
			}
			FFileHelper::BufferToString(
				TargetSource,
				SourceBytes->GetData(),
				SourceBytes->Num());
			if (!ParseNullableStringField(
				Object,
				TEXT("identitySidecarJson"),
				Document.bHasIdentitySidecarJson,
				Document.IdentitySidecarJson,
				OutError))
			{
				return false;
			}
			const FFileSnapshot* SourceSnapshot = FindSnapshot(Snapshots, Document.SourcePath);
			FString ExpectedSourceDigest;
			if (SourceSnapshot == nullptr || !ComputeSourceDigest(SourceSnapshot->Bytes, ExpectedSourceDigest) ||
				Document.SourceDigest != ExpectedSourceDigest)
			{
				OutError = FString::Printf(
					TEXT("Managed identity plan source digest is stale for '%s'."), *Document.SourcePath);
				return false;
			}
			const FString SourceSidecarPath = Document.SourcePath + TEXT(".usids");
			const FFileSnapshot* SourceSidecarSnapshot = FindSnapshot(Snapshots, SourceSidecarPath);
			const bool bSourceSidecarExisted = SourceSidecarSnapshot != nullptr && SourceSidecarSnapshot->bExisted;
			if (bSourceSidecarExisted != Document.bHasSourceSidecarDigest ||
				(bSourceSidecarExisted &&
					(!ComputeSourceDigest(SourceSidecarSnapshot->Bytes, ExpectedSourceDigest) ||
						Document.SourceSidecarDigest != ExpectedSourceDigest)))
			{
				OutError = FString::Printf(
					TEXT("Managed identity plan sidecar digest is stale for '%s'."), *SourceSidecarPath);
				return false;
			}
			if (bSourceSidecarExisted != Document.bHasIdentitySidecarJson)
			{
				OutError = TEXT("Managed identity plan did not preserve the source sidecar presence contract.");
				return false;
			}
			if (Document.bHasIdentitySidecarJson &&
				!ValidateManagedSidecarJson(
					Document.IdentitySidecarJson,
					Document.TargetPath,
					TargetSource,
					OutError))
			{
				return false;
			}
			if (Document.bHasIdentitySidecarJson)
			{
				FTCHARToUTF8 Utf8(*Document.IdentitySidecarJson);
				TArray<uint8> SidecarBytes;
				SidecarBytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
				OutSidecarOutputs.Add(Document.TargetSidecarPath, MoveTemp(SidecarBytes));
			}
			if (Document.bPreserveIdentity &&
				!FPaths::IsSamePath(Document.SourcePath, Document.TargetPath) &&
				bSourceSidecarExisted)
			{
				OutSidecarDeletes.AddUnique(SourceSidecarPath);
			}
			Parsed.Documents.Add(MoveTemp(Document));
		}
		for (const bool bSeen : SeenTransitions)
		{
			if (!bSeen)
			{
				OutError = TEXT("Managed identity plan is missing one or more expected transitions.");
				return false;
			}
		}
		OutPlan = MoveTemp(Parsed);
		return true;
	}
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
		FString& OutError)
	{
		TArray<FManagedIdentityTransition> Transitions;
		for (const FManagedReferenceDocument& Reference : ReferencePlan.Documents)
		{
			FManagedIdentityTransition Transition;
			Transition.SourcePath = Reference.Path;
			Transition.TargetPath = GetManagedTransitionTargetPath(Context, Target, Reference);
			Transition.bPreserveIdentity = bPreserveIdentity;
			Transitions.Add(MoveTemp(Transition));
		}
		OutSidecarOutputs.Reset();
		OutSidecarDeletes.Reset();
		const FString PlanDirectory = FPaths::Combine(
			Context.ProjectRoot,
			TEXT("Saved/Finare/ClassOperations"));
		IFileManager::Get().MakeDirectory(*PlanDirectory, true);
		const FString RequestPath = FPaths::Combine(PlanDirectory, TransactionId + TEXT(".identity-request.json"));
		const FString PlanPath = FPaths::Combine(PlanDirectory, TransactionId + TEXT(".identity-plan.json"));
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("schemaVersion"), TEXT("unifiedscript.csharp-source-identity-request/v0.1"));
		TArray<TSharedPtr<FJsonValue>> Documents;
		for (const FManagedReferenceDocument& Reference : ReferencePlan.Documents)
		{
			const FString TargetPath = GetManagedTransitionTargetPath(Context, Target, Reference);
			const TArray<uint8>* SourceBytes = FindOutputBytes(SourceOutputs, TargetPath);
			const FFileSnapshot* SourceSnapshot = FindSnapshot(Snapshots, Reference.Path);
			if (SourceBytes == nullptr || SourceSnapshot == nullptr || !SourceSnapshot->bExisted)
			{
				OutError = FString::Printf(TEXT("Cannot build identity request for '%s'."), *Reference.Path);
				IFileManager::Get().Delete(*RequestPath, false, true);
				return false;
			}
			FString TargetSource;
			FFileHelper::BufferToString(TargetSource, SourceBytes->GetData(), SourceBytes->Num());
			FString SourceDigest;
			if (!ComputeSourceDigest(SourceSnapshot->Bytes, SourceDigest))
			{
				OutError = TEXT("Cannot hash managed identity request source.");
				IFileManager::Get().Delete(*RequestPath, false, true);
				return false;
			}
			const FString SourceSidecarPath = Reference.Path + TEXT(".usids");
			const FFileSnapshot* SidecarSnapshot = FindSnapshot(Snapshots, SourceSidecarPath);
			TSharedRef<FJsonObject> Document = MakeShared<FJsonObject>();
			Document->SetStringField(TEXT("sourcePath"), Reference.Path);
			Document->SetStringField(TEXT("targetPath"), TargetPath);
			Document->SetStringField(TEXT("sourceDigest"), SourceDigest);
			if (SidecarSnapshot != nullptr && SidecarSnapshot->bExisted)
			{
				FString SidecarDigest;
				if (!ComputeSourceDigest(SidecarSnapshot->Bytes, SidecarDigest))
				{
					OutError = TEXT("Cannot hash managed source sidecar.");
					IFileManager::Get().Delete(*RequestPath, false, true);
					return false;
				}
				Document->SetStringField(TEXT("sourceSidecarDigest"), SidecarDigest);
			}
			else
			{
				Document->SetField(TEXT("sourceSidecarDigest"), MakeShared<FJsonValueNull>());
			}
			Document->SetStringField(TEXT("targetSource"), TargetSource);
			Document->SetBoolField(TEXT("preserveIdentity"), bPreserveIdentity);
			Documents.Add(MakeShared<FJsonValueObject>(Document));
		}
		Root->SetArrayField(TEXT("documents"), Documents);
		FString RequestJson;
		if (!SerializeJson(Root, RequestJson, OutError) ||
			!WriteTextAtomically(RequestPath, RequestJson, OutError))
		{
			IFileManager::Get().Delete(*RequestPath, false, true);
			return false;
		}
		FString Arguments = FString::Printf(
			TEXT("script-class-identity-plan %s --request %s --out %s --configuration Debug"),
			*QuoteProcessArgument(Context.ManagedProjectPath),
			*QuoteProcessArgument(RequestPath),
			*QuoteProcessArgument(PlanPath));
		FString DotNetExecutable = FPaths::ConvertRelativePathToFull(FPaths::Combine(
			FPaths::EngineDir(), TEXT("Binaries/ThirdParty/DotNet/10.0/win-x64/dotnet.exe")));
		FPaths::NormalizeFilename(DotNetExecutable);
		if (IFileManager::Get().FileExists(*DotNetExecutable))
		{
			Arguments += TEXT(" --dotnet ") + QuoteProcessArgument(DotNetExecutable);
		}
		int32 ReturnCode = INDEX_NONE;
		FString StandardOutput;
		FString StandardError;
		const bool bExecuted = FPlatformProcess::ExecProcess(
			*Context.CliExecutable,
			*Arguments,
			&ReturnCode,
			&StandardOutput,
			&StandardError);
		IFileManager::Get().Delete(*RequestPath, false, true);
		if (!bExecuted || ReturnCode != 0)
		{
			StandardError.TrimStartAndEndInline();
			StandardOutput.TrimStartAndEndInline();
			IFileManager::Get().Delete(*PlanPath, false, true);
			OutError = FString::Printf(
				TEXT("Managed identity planning failed with exit code %d: %s"),
				ReturnCode,
				*(StandardError.IsEmpty() ? StandardOutput : StandardError));
			return false;
		}
		const bool bParsed = ParseManagedIdentityPlan(
			PlanPath,
			Transitions,
			Context,
			Target,
			SourceOutputs,
			Snapshots,
			OutPlan,
			OutSidecarOutputs,
			OutSidecarDeletes,
			OutError);
		IFileManager::Get().Delete(*PlanPath, false, true);
		return bParsed;
	}
}
