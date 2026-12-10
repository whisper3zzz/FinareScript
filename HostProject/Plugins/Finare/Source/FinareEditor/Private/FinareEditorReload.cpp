#include "FinareEditorReload.h"

#include "Dom/JsonObject.h"
#include "FinareAsset.h"
#include "FinareComponent.h"
#include "FinareEditorPaths.h"
#include "FinareWorldSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/UObjectIterator.h"

namespace
{
	struct FStaticLibraryReloadParticipant
	{
		TWeakObjectPtr<UFinareWorldSubsystem> World;
		uint64 WorldHostId = 0;
		int32 CandidateGeneration = 0;
		int32 ActiveGeneration = 0;
		bool bActiveGenerationKnown = false;
	};

	FString BuildStaticLibraryReloadTransaction(
		const FString& AssemblyPath,
		const FString& TypeName,
		const FString& IncomingTransactionJson,
		const FString& State,
		const TArray<TPair<FString, FString>>& Phases,
		const TArray<FStaticLibraryReloadParticipant>& Participants,
		const FString& Failure = FString())
	{
		TSharedPtr<FJsonObject> Root;
		if (!IncomingTransactionJson.IsEmpty())
		{
			const TSharedRef<TJsonReader<>> Reader =
				TJsonReaderFactory<>::Create(IncomingTransactionJson);
			FJsonSerializer::Deserialize(Reader, Root);
		}
		if (!Root.IsValid())
		{
			Root = MakeShared<FJsonObject>();
		}
		Root->SetStringField(
			TEXT("schemaVersion"),
			TEXT("unifiedscript.reload-transaction/v0.1"));
		FString TransactionId;
		if (!Root->TryGetStringField(TEXT("transactionId"), TransactionId) ||
			TransactionId.IsEmpty())
		{
			Root->SetStringField(
				TEXT("transactionId"),
				FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower));
		}
		FString Source;
		if (!Root->TryGetStringField(TEXT("source"), Source) || Source.IsEmpty())
		{
			Root->SetStringField(TEXT("source"), TEXT("staticFunctionLibrary"));
		}
		Root->SetStringField(TEXT("state"), State);
		Root->SetStringField(TEXT("scope"), TEXT("staticLibraryBatch"));
		Root->SetStringField(TEXT("generationScope"), TEXT("perParticipant"));
		Root->SetStringField(
			TEXT("target"),
			FString::Printf(TEXT("%s|%s"), *AssemblyPath, *TypeName));
		if (!Failure.IsEmpty())
		{
			Root->SetStringField(TEXT("failure"), Failure);
		}
		else
		{
			Root->RemoveField(TEXT("failure"));
		}

		const TArray<TSharedPtr<FJsonValue>>* ExistingPhases = nullptr;
		TArray<TSharedPtr<FJsonValue>> JsonPhases;
		if (Root->TryGetArrayField(TEXT("phases"), ExistingPhases) && ExistingPhases != nullptr)
		{
			JsonPhases = *ExistingPhases;
		}
		JsonPhases.Reserve(JsonPhases.Num() + Phases.Num());
		for (const TPair<FString, FString>& PhasePair : Phases)
		{
			const TSharedRef<FJsonObject> Phase = MakeShared<FJsonObject>();
			Phase->SetStringField(TEXT("name"), PhasePair.Key);
			Phase->SetStringField(TEXT("state"), PhasePair.Value);
			Phase->SetNumberField(TEXT("durationMicroseconds"), 0.0);
			Phase->SetStringField(
				TEXT("detail"),
				FString::Printf(TEXT("Static FunctionLibrary target %s."), *PhasePair.Value));
			JsonPhases.Add(MakeShared<FJsonValueObject>(Phase));
		}
		Root->SetArrayField(TEXT("phases"), MoveTemp(JsonPhases));

		TArray<TSharedPtr<FJsonValue>> GenerationTargets;
		for (const FStaticLibraryReloadParticipant& Participant : Participants)
		{
			const TSharedRef<FJsonObject> Target = MakeShared<FJsonObject>();
			Target->SetNumberField(
				TEXT("worldHostId"),
				static_cast<double>(Participant.WorldHostId));
			Target->SetNumberField(
				TEXT("candidateGeneration"),
				static_cast<double>(FMath::Max(Participant.CandidateGeneration, 0)));
			Target->SetBoolField(TEXT("candidateGenerationKnown"), Participant.CandidateGeneration > 0);
			Target->SetNumberField(
				TEXT("activeGeneration"),
				static_cast<double>(FMath::Max(Participant.ActiveGeneration, 0)));
			Target->SetBoolField(TEXT("activeGenerationKnown"), Participant.bActiveGenerationKnown);
			GenerationTargets.Add(MakeShared<FJsonValueObject>(Target));
		}
		Root->SetArrayField(TEXT("participants"), MoveTemp(GenerationTargets));
		Root->SetNumberField(TEXT("fromGeneration"), 0.0);
		Root->SetNumberField(TEXT("candidateGeneration"), 0.0);
		Root->SetNumberField(TEXT("activeGeneration"), 0.0);
		Root->SetBoolField(TEXT("fromGenerationKnown"), false);
		Root->SetBoolField(TEXT("candidateGenerationKnown"), false);
		Root->SetBoolField(TEXT("activeGenerationKnown"), false);
		if (!Participants.IsEmpty())
		{
			Root->SetStringField(TEXT("generationDetail"), TEXT("See participants for per-World generations."));
		}

		FString Json;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Json);
		return FJsonSerializer::Serialize(Root, Writer) ? Json : FString();
	}

	FFinareReloadBatchResult ReloadStaticLibraryForAsset(
		const UFinareAsset* Asset,
		const FString& ReloadTransactionJson)
	{
		FFinareReloadBatchResult Result;
		if (Asset == nullptr ||
			Asset->ScriptClassKind != EFinareClassKind::BlueprintFunctionLibrary)
		{
			return Result;
		}

		FString AssemblyPath;
		FString TypeName;
		FString ResolveError;
		if (!Asset->ResolveRuntimeConfiguration(true, AssemblyPath, TypeName, ResolveError))
		{
			Result.Matched = 1;
			Result.Failed = 1;
			Result.PrepareRejected = 1;
			Result.ObservedReloadTransactionJson = BuildStaticLibraryReloadTransaction(
				AssemblyPath,
				TypeName,
				ReloadTransactionJson,
				TEXT("failed"),
				{{TEXT("staticLibraryResolve"), TEXT("failed")}},
				{},
				ResolveError);
			return Result;
		}

		TArray<FStaticLibraryReloadParticipant> Participants;
		bool bPrepareFailed = false;
		bool bAbortFailed = false;
		FString Failure;
		auto AppendFailure = [&Failure](const FString& Error)
		{
			if (Error.IsEmpty())
			{
				return;
			}
			if (!Failure.IsEmpty())
			{
				Failure += TEXT("; ");
			}
			Failure += Error;
		};
		for (TObjectIterator<UFinareWorldSubsystem> It; It; ++It)
		{
			UFinareWorldSubsystem* WorldSubsystem = *It;
			if (!IsValid(WorldSubsystem) || !WorldSubsystem->IsManagedWorldReady())
			{
				continue;
			}

			int32 CandidateGeneration = 0;
			FString Error;
			if (!WorldSubsystem->PrepareManagedStaticLibraryReload(
				AssemblyPath,
				TypeName,
				CandidateGeneration,
				Error))
			{
				bPrepareFailed = true;
				++Result.Matched;
				++Result.PrepareRejected;
				AppendFailure(Error);
				continue;
			}
			if (CandidateGeneration == 0)
			{
				continue;
			}
			Participants.Add(FStaticLibraryReloadParticipant{
				WorldSubsystem,
				WorldSubsystem->GetWorldHostId(),
				CandidateGeneration,
				0,
				false
			});
			++Result.Matched;
			++Result.Prepared;
		}

		auto AbortParticipants = [
				&Participants,
				&Result,
				&AssemblyPath,
				&TypeName,
				&Failure,
				&AppendFailure,
				&bAbortFailed](
			const FString& Reason)
		{
			(void)Reason;
			for (FStaticLibraryReloadParticipant& Participant : Participants)
			{
				UFinareWorldSubsystem* WorldSubsystem = Participant.World.Get();
				if (WorldSubsystem == nullptr)
				{
					bAbortFailed = true;
					AppendFailure(TEXT("The static-library reload World was destroyed during rollback."));
					continue;
				}
				FString Error;
				if (WorldSubsystem->AbortManagedStaticLibraryReload(
					AssemblyPath,
					TypeName,
					Participant.CandidateGeneration,
					Error))
				{
					++Result.Aborted;
					Participant.ActiveGeneration = 0;
					Participant.bActiveGenerationKnown = false;
				}
				else
				{
					bAbortFailed = true;
					AppendFailure(Error);
				}
			}
		};

		if (bPrepareFailed)
		{
			AbortParticipants(TEXT("prepare"));
			Result.Failed = FMath::Max(Result.Matched, 1);
			Result.ObservedReloadTransactionJson = BuildStaticLibraryReloadTransaction(
				AssemblyPath,
				TypeName,
				ReloadTransactionJson,
				bAbortFailed ? TEXT("rollbackFailed") : TEXT("rolledBack"),
				{
					{TEXT("staticLibraryPrepare"), TEXT("failed")},
					{
						TEXT("staticLibraryAbort"),
						Participants.IsEmpty()
							? TEXT("notRequired")
							: (bAbortFailed ? TEXT("failed") : TEXT("succeeded"))
					}
				},
				Participants,
				Failure);
			return Result;
		}

		if (Participants.IsEmpty())
		{
			return Result;
		}

		for (FStaticLibraryReloadParticipant& Participant : Participants)
		{
			UFinareWorldSubsystem* WorldSubsystem = Participant.World.Get();
			FString Error;
			if (WorldSubsystem == nullptr ||
				!WorldSubsystem->CommitManagedStaticLibraryReload(
					AssemblyPath,
					TypeName,
					Participant.CandidateGeneration,
					Participant.ActiveGeneration,
					Error))
			{
				++Result.CommitRejected;
				AppendFailure(Error);
				AbortParticipants(TEXT("commit"));
				Result.Committed = 0;
				for (const FStaticLibraryReloadParticipant& Remaining : Participants)
				{
					Result.Committed += Remaining.ActiveGeneration > 0 ? 1 : 0;
				}
				Result.Failed = FMath::Max(Result.Matched, 1);
				Result.ObservedReloadTransactionJson = BuildStaticLibraryReloadTransaction(
					AssemblyPath,
					TypeName,
					ReloadTransactionJson,
					bAbortFailed ? TEXT("rollbackFailed") : TEXT("rolledBack"),
					{
						{TEXT("staticLibraryPrepare"), TEXT("succeeded")},
						{TEXT("staticLibraryCommit"), TEXT("failed")},
						{
							TEXT("staticLibraryAbort"),
							bAbortFailed ? TEXT("failed") : TEXT("succeeded")
						}
					},
					Participants,
					Failure);
				return Result;
			}
			Participant.bActiveGenerationKnown = true;
			++Result.Committed;
		}

		for (FStaticLibraryReloadParticipant& Participant : Participants)
		{
			UFinareWorldSubsystem* WorldSubsystem = Participant.World.Get();
			FString Error;
			if (WorldSubsystem == nullptr ||
				!WorldSubsystem->FinalizeManagedStaticLibraryReload(
					AssemblyPath,
					TypeName,
					Participant.CandidateGeneration,
					Error))
			{
				++Result.FinalizeFailed;
				++Result.Failed;
				AppendFailure(Error);
				continue;
			}
			++Result.Reloaded;
		}

		Result.ObservedReloadTransactionJson = BuildStaticLibraryReloadTransaction(
			AssemblyPath,
			TypeName,
			ReloadTransactionJson,
			Result.Failed == 0 ? TEXT("published") : TEXT("failed"),
			{
				{TEXT("staticLibraryPrepare"), TEXT("succeeded")},
				{TEXT("staticLibraryCommit"), TEXT("succeeded")},
				{
					TEXT("staticLibraryFinalize"),
					Result.Failed == 0 ? TEXT("succeeded") : TEXT("failed")
				}
			},
			Participants,
			Failure);
		return Result;
	}

	/**
	 * Runs the component reload barrier over one deterministic set of live
	 * components.  The same barrier is used by single-asset reloads and by
	 * the daily all-component reload so a failure in one Script Asset cannot
	 * publish a different asset from the same batch.
	 */
	FFinareReloadBatchResult ReloadComponentBatch(
		const TArray<TWeakObjectPtr<UFinareComponent>>& MatchingComponents,
		const FString& ReloadTransactionJson)
	{
		FFinareReloadBatchResult Result;
		Result.Matched = MatchingComponents.Num();

		TArray<FString> PreflightTransactions;
		PreflightTransactions.SetNum(MatchingComponents.Num());
		for (int32 Index = 0; Index < MatchingComponents.Num(); ++Index)
		{
			UFinareComponent* Component = MatchingComponents[Index].Get();
			if (Component == nullptr ||
				!Component->PreflightScriptReloadWithTransaction(
					ReloadTransactionJson,
					PreflightTransactions[Index]))
			{
				++Result.PreflightRejected;
				if (Result.ObservedReloadTransactionJson.IsEmpty() &&
					Component != nullptr)
				{
					Result.ObservedReloadTransactionJson =
						PreflightTransactions[Index];
				}
			}
		}
		if (Result.PreflightRejected > 0)
		{
			// The batch barrier deliberately counts every match as failed because
			// none was allowed to cross into runtime mutation.
			Result.Failed = Result.Matched;
			return Result;
		}

		auto AbortPreparedBatch = [&MatchingComponents, &Result](
			const FString& Reason)
		{
			for (const TWeakObjectPtr<UFinareComponent>& WeakComponent :
				 MatchingComponents)
			{
				UFinareComponent* Component = WeakComponent.Get();
				if (Component == nullptr || !Component->HasPreparedScriptReload())
				{
					continue;
				}
				Component->AbortPreparedScriptReload(Reason);
				++Result.Aborted;
				if (!Component->LastReloadTransaction.IsEmpty())
				{
					Result.ObservedReloadTransactionJson =
						Component->LastReloadTransaction;
				}
			}
		};

		for (int32 Index = 0; Index < MatchingComponents.Num(); ++Index)
		{
			UFinareComponent* Component = MatchingComponents[Index].Get();
			if (Component == nullptr ||
				!Component->PrepareScriptReloadWithTransaction(
					PreflightTransactions[Index]))
			{
				++Result.PrepareRejected;
				if (Component != nullptr && !Component->LastReloadTransaction.IsEmpty())
				{
					Result.ObservedReloadTransactionJson =
						Component->LastReloadTransaction;
				}
				AbortPreparedBatch(
					TEXT(
						"The all-instance reload batch aborted because another candidate failed during managed load, start, or event rebinding."));
				Result.Failed = Result.Matched;
				return Result;
			}
			++Result.Prepared;
		}

		for (const TWeakObjectPtr<UFinareComponent>& WeakComponent :
			 MatchingComponents)
		{
			UFinareComponent* Component = WeakComponent.Get();
			if (Component == nullptr || !Component->CommitPreparedScriptReload())
			{
				++Result.CommitRejected;
				if (Component != nullptr && !Component->LastReloadTransaction.IsEmpty())
				{
					Result.ObservedReloadTransactionJson =
						Component->LastReloadTransaction;
				}
				AbortPreparedBatch(
					TEXT(
						"The all-instance reload batch rolled back because a prepared candidate could not publish its generation pointer."));
				Result.Failed = Result.Matched;
				Result.Committed = 0;
				return Result;
			}
			++Result.Committed;
		}

		for (const TWeakObjectPtr<UFinareComponent>& WeakComponent :
			 MatchingComponents)
		{
			UFinareComponent* Component = WeakComponent.Get();
			if (Component == nullptr || !Component->FinalizePreparedScriptReload())
			{
				++Result.FinalizeFailed;
				++Result.Failed;
			}
			else
			{
				++Result.Reloaded;
			}
			if (Component != nullptr && !Component->LastReloadTransaction.IsEmpty())
			{
				Result.ObservedReloadTransactionJson =
					Component->LastReloadTransaction;
			}
		}
		return Result;
	}
}

FFinareReloadBatchResult
FFinareEditorReload::ReloadAllScriptClassComponents(
	const FString& ReloadTransactionJson)
{
	TArray<TWeakObjectPtr<UFinareComponent>> MatchingComponents;
	for (TObjectIterator<UFinareComponent> It; It; ++It)
	{
		UFinareComponent* Component = *It;
		UFinareAsset* Asset = Component != nullptr ? Component->ScriptAsset.Get() : nullptr;
		if (!IsValid(Component) || Component->IsTemplate() ||
			Component->GetWorld() == nullptr ||
			(Asset == nullptr && Component->ActiveScriptAssetPath.IsEmpty()) ||
			(Asset != nullptr &&
				Asset->ScriptClassKind == EFinareClassKind::BlueprintFunctionLibrary))
		{
			continue;
		}
		MatchingComponents.AddUnique(Component);
	}
	MatchingComponents.Sort([](
		const TWeakObjectPtr<UFinareComponent>& Left,
		const TWeakObjectPtr<UFinareComponent>& Right)
		{
			const UFinareComponent* LeftComponent = Left.Get();
			const UFinareComponent* RightComponent = Right.Get();
			return LeftComponent != nullptr && RightComponent != nullptr
				       ? LeftComponent->GetPathName() < RightComponent->GetPathName()
				       : LeftComponent != nullptr;
		});

	FFinareReloadBatchResult Aggregate = ReloadComponentBatch(
		MatchingComponents,
		ReloadTransactionJson);
	auto MergeBatch = [&Aggregate](const FFinareReloadBatchResult& Batch)
	{
		Aggregate.Matched += Batch.Matched;
		Aggregate.Reloaded += Batch.Reloaded;
		Aggregate.Failed += Batch.Failed;
		Aggregate.PreflightRejected += Batch.PreflightRejected;
		Aggregate.Prepared += Batch.Prepared;
		Aggregate.PrepareRejected += Batch.PrepareRejected;
		Aggregate.Committed += Batch.Committed;
		Aggregate.CommitRejected += Batch.CommitRejected;
		Aggregate.Aborted += Batch.Aborted;
		Aggregate.FinalizeFailed += Batch.FinalizeFailed;
		if (!Batch.ObservedReloadTransactionJson.IsEmpty())
		{
			Aggregate.ObservedReloadTransactionJson =
				Batch.ObservedReloadTransactionJson;
		}
	};

	TArray<TWeakObjectPtr<UFinareAsset>> StaticAssets;
	for (TObjectIterator<UFinareAsset> It; It; ++It)
	{
		UFinareAsset* Asset = *It;
		if (IsValid(Asset) &&
			!Asset->IsTemplate() &&
			Asset->ScriptClassKind == EFinareClassKind::BlueprintFunctionLibrary)
		{
			StaticAssets.Add(Asset);
		}
	}
	StaticAssets.Sort([](
		const TWeakObjectPtr<UFinareAsset>& Left,
		const TWeakObjectPtr<UFinareAsset>& Right)
		{
			const UFinareAsset* LeftAsset = Left.Get();
			const UFinareAsset* RightAsset = Right.Get();
			return LeftAsset != nullptr && RightAsset != nullptr
				       ? LeftAsset->GetPathName() < RightAsset->GetPathName()
				       : LeftAsset != nullptr;
		});
	TArray<TPair<FString, FString>> StaticKeys;
	for (const TWeakObjectPtr<UFinareAsset>& WeakAsset : StaticAssets)
	{
		const UFinareAsset* Asset = WeakAsset.Get();
		if (Asset == nullptr)
		{
			continue;
		}
		FString AssemblyPath;
		FString TypeName;
		FString ResolveError;
		const bool bResolved = Asset->ResolveRuntimeConfiguration(
			true,
			AssemblyPath,
			TypeName,
			ResolveError);
		const FString ResolvedPath = bResolved ? AssemblyPath : Asset->GetPathName();
		const FString ResolvedType = bResolved ? TypeName : FString();
		const bool bDuplicate = StaticKeys.ContainsByPredicate(
			[&ResolvedPath, &ResolvedType](const TPair<FString, FString>& Existing)
			{
				return Existing.Key.Equals(ResolvedPath, ESearchCase::CaseSensitive) &&
					Existing.Value.Equals(ResolvedType, ESearchCase::CaseSensitive);
			});
		if (bDuplicate)
		{
			continue;
		}
		StaticKeys.Add({ResolvedPath, ResolvedType});
		if (Aggregate.Failed == 0)
		{
			MergeBatch(ReloadStaticLibraryForAsset(Asset, ReloadTransactionJson));
		}
	}
	return Aggregate;
}

FFinareReloadBatchResult
FFinareEditorReload::ReloadMatchingComponentsForAsset(
	const UFinareAsset* PreferredAsset,
	const FString& LoadedSurfacePath,
	const FString& ReloadTransactionJson)
{
	TArray<TWeakObjectPtr<UFinareComponent>> MatchingComponents;
	for (TObjectIterator<UFinareComponent> It; It; ++It)
	{
		UFinareComponent* Component = *It;
		if (!IsValid(Component) || Component->IsTemplate() || Component->GetWorld() == nullptr)
		{
			continue;
		}

		const UFinareAsset* ComponentAsset = Component->ScriptAsset;
		const bool bMatchesSelectedAsset = PreferredAsset != nullptr &&
		(ComponentAsset == PreferredAsset ||
			Component->ActiveScriptAssetPath == PreferredAsset->GetPathName());
		bool bMatchesSurfacePath = false;
		if (PreferredAsset == nullptr && ComponentAsset != nullptr && !LoadedSurfacePath.IsEmpty())
		{
			bMatchesSurfacePath =
				FFinareEditorPaths::ResolveConfiguredPath(
					ComponentAsset->ResolveAuthoringSurfacePath()) == LoadedSurfacePath;
		}
		if (!bMatchesSelectedAsset && !bMatchesSurfacePath)
		{
			continue;
		}

		MatchingComponents.Add(Component);
	}

	MatchingComponents.Sort([](
		const TWeakObjectPtr<UFinareComponent>& Left,
		const TWeakObjectPtr<UFinareComponent>& Right)
		{
			const UFinareComponent* LeftComponent = Left.Get();
			const UFinareComponent* RightComponent = Right.Get();
			return LeftComponent != nullptr && RightComponent != nullptr
				       ? LeftComponent->GetPathName() < RightComponent->GetPathName()
				       : LeftComponent != nullptr;
		});
	FFinareReloadBatchResult Result = ReloadComponentBatch(
		MatchingComponents,
		ReloadTransactionJson);

	if (PreferredAsset != nullptr &&
		PreferredAsset->ScriptClassKind == EFinareClassKind::BlueprintFunctionLibrary)
	{
		const FFinareReloadBatchResult StaticResult =
			ReloadStaticLibraryForAsset(PreferredAsset, ReloadTransactionJson);
		Result.Matched += StaticResult.Matched;
		Result.Reloaded += StaticResult.Reloaded;
		Result.Failed += StaticResult.Failed;
		Result.PreflightRejected += StaticResult.PreflightRejected;
		Result.Prepared += StaticResult.Prepared;
		Result.PrepareRejected += StaticResult.PrepareRejected;
		Result.Committed += StaticResult.Committed;
		Result.CommitRejected += StaticResult.CommitRejected;
		Result.Aborted += StaticResult.Aborted;
		Result.FinalizeFailed += StaticResult.FinalizeFailed;
		if (!StaticResult.ObservedReloadTransactionJson.IsEmpty())
		{
			Result.ObservedReloadTransactionJson =
				StaticResult.ObservedReloadTransactionJson;
		}
	}
	return Result;
}
