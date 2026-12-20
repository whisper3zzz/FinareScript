#pragma once

#include "FinareComponent.h"
#include "FinareWorldSubsystem.h"
#include "InputActionValue.h"
#include "InputTriggers.h"
#include "Dom/JsonObject.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonWriter.h"
#include "UObject/GCObject.h"
#include "UObject/StructOnScope.h"

class UFinareBlueprintGeneratedClass;
enum class EFinareManagedInputTriggerEvent : uint8;
enum class EFinareManagedInputValueType : uint8;

// Own the parameter values, including string/object previous values, across
// initial replication and BeginPlay. Never retain a network stack address.
struct FFinareInitialRepNotify final : FGCObject
{
	TWeakObjectPtr<UObject> Target;
	TObjectPtr<UFunction> Function;
	FStructOnScope Parameters;

	FFinareInitialRepNotify(UObject* InTarget, UFunction* InFunction, const void* Source)
		: Target(InTarget), Function(InFunction), Parameters(InFunction)
	{
		for (TFieldIterator<FProperty> It(Function); It; ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_Parm))
			{
				It->CopyCompleteValue_InContainer(Parameters.GetStructMemory(), Source);
			}
		}
	}

	virtual void AddReferencedObjects(FReferenceCollector& Collector) override
	{
		Collector.AddReferencedObject(Function);
		// FStructOnScope::AddReferencedObjects assumes UScriptStruct, whereas
		// this storage belongs to a UFunction. Traverse its properties directly.
		Collector.AddPropertyReferences(Function, Parameters.GetStructMemory());
	}

	virtual FString GetReferencerName() const override { return TEXT("FinareInitialRepNotify"); }
};

namespace UE::Finare::Component::Private
{
	inline constexpr int32 ActorBeginOverlapEvent = 1;
	inline constexpr int32 ActorEndOverlapEvent = 2;

	bool ShouldPreferCompiledChunks();
	bool HasDirectActorComponentLifecycleOverride(
		const UFinareAsset* ScriptAsset,
		const UObject* Receiver,
		FName FunctionName);
	const UFinareBlueprintGeneratedClass* GetExactGeneratedClassForAsset(
		const UFinareAsset* ScriptAsset);
	FString GetAbsoluteProjectDir();
	uint64 AllocateScriptInstanceId();
	bool InputValueTypeMatches(
		EFinareManagedInputValueType Declared,
		EInputActionValueType Reflected);
	ETriggerEvent ToEnhancedInputTriggerEvent(
		EFinareManagedInputTriggerEvent TriggerEvent);
	void StoreFloat32(float Value, uint64& OutPayload);
	void StoreFloat64(double Value, uint64& OutPayload);
	const TCHAR* DescribeWorldType(EWorldType::Type WorldType);
	void RemapScriptComponentTemplateReferences(UFinareComponent& RegisteredComponent);

	class FReloadTransactionBuilder
	{
	public:
		bool Initialize(
			const FString& PublicationJson,
			int32 FromGeneration,
			FString& OutError)
		{
			Root = MakeShared<FJsonObject>();
			if (!PublicationJson.IsEmpty())
			{
				const TSharedRef<TJsonReader<>> Reader =
					TJsonReaderFactory<>::Create(PublicationJson);
				if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
				{
					OutError = TEXT("The reload publication transaction is invalid JSON.");
					return false;
				}
				FString Schema;
				if (!Root->TryGetStringField(TEXT("schemaVersion"), Schema) ||
					Schema != TEXT("unifiedscript.reload-transaction/v0.1"))
				{
					OutError = FString::Printf(
						TEXT("Unsupported reload transaction schema '%s'."),
						*Schema);
					return false;
				}
				const TArray<TSharedPtr<FJsonValue>>* ExistingPhases = nullptr;
				if (Root->TryGetArrayField(TEXT("phases"), ExistingPhases) &&
					ExistingPhases != nullptr)
				{
					Phases = *ExistingPhases;
				}
			}
			else
			{
				Root->SetStringField(
					TEXT("schemaVersion"),
					TEXT("unifiedscript.reload-transaction/v0.1"));
				Root->SetStringField(
					TEXT("transactionId"),
					FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower));
				Root->SetStringField(TEXT("source"), TEXT("runtime"));
				AddPhase(
					TEXT("compile"),
					TEXT("notApplicable"),
					0.0,
					TEXT("Direct runtime reload uses the currently published assembly."));
				AddPhase(
					TEXT("artifactPublication"),
					TEXT("notApplicable"),
					0.0,
					TEXT("Direct runtime reload performs no artifact write."));
			}
			if (!Root->HasField(TEXT("fromGeneration")))
			{
				Root->SetNumberField(TEXT("fromGeneration"), FromGeneration);
			}
			Root->SetNumberField(TEXT("worldFromGeneration"), FromGeneration);
			Root->SetStringField(TEXT("state"), TEXT("running"));
			OutError.Reset();
			return true;
		}

		void AddPhase(
			const FString& Name,
			const FString& State,
			double StartedSeconds,
			const FString& Detail)
		{
			const double DurationMicroseconds = StartedSeconds > 0.0
				                                    ? FMath::Max(
					                                    0.0, (FPlatformTime::Seconds() - StartedSeconds) * 1000000.0)
				                                    : 0.0;
			const TSharedRef<FJsonObject> Phase = MakeShared<FJsonObject>();
			Phase->SetStringField(TEXT("name"), Name);
			Phase->SetStringField(TEXT("state"), State);
			Phase->SetNumberField(TEXT("durationMicroseconds"), DurationMicroseconds);
			Phase->SetStringField(TEXT("detail"), Detail.Left(2048));
			Phases.Add(MakeShared<FJsonValueObject>(Phase));
		}

		void AppendManagedPhases(const FString& ManagedJson)
		{
			TSharedPtr<FJsonObject> Managed;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(ManagedJson);
			FString Schema;
			const TArray<TSharedPtr<FJsonValue>>* ManagedPhases = nullptr;
			if (!FJsonSerializer::Deserialize(Reader, Managed) || !Managed.IsValid() ||
				!Managed->TryGetStringField(TEXT("schemaVersion"), Schema) ||
				Schema != TEXT("unifiedscript.managed-reload-transaction/v0.1") ||
				!Managed->TryGetArrayField(TEXT("phases"), ManagedPhases) ||
				ManagedPhases == nullptr)
			{
				AddPhase(
					TEXT("managedTransactionRead"),
					TEXT("failed"),
					0.0,
					TEXT("The managed reload phase report was missing or invalid."));
				return;
			}
			for (const TSharedPtr<FJsonValue>& ManagedPhaseValue : *ManagedPhases)
			{
				const TSharedPtr<FJsonObject>* ManagedPhase = nullptr;
				if (!ManagedPhaseValue.IsValid() ||
					!ManagedPhaseValue->TryGetObject(ManagedPhase) ||
					ManagedPhase == nullptr || !ManagedPhase->IsValid())
				{
					continue;
				}
				FString ManagedName;
				FString ManagedStateValue;
				FString ManagedDetail;
				(*ManagedPhase)->TryGetStringField(TEXT("name"), ManagedName);
				(*ManagedPhase)->TryGetStringField(TEXT("state"), ManagedStateValue);
				(*ManagedPhase)->TryGetStringField(TEXT("detail"), ManagedDetail);
				const bool bAlreadyPresent = Phases.ContainsByPredicate(
					[&ManagedName, &ManagedStateValue, &ManagedDetail](
					const TSharedPtr<FJsonValue>& ExistingValue)
					{
						const TSharedPtr<FJsonObject>* Existing = nullptr;
						if (!ExistingValue.IsValid() ||
							!ExistingValue->TryGetObject(Existing) ||
							Existing == nullptr || !Existing->IsValid())
						{
							return false;
						}
						FString ExistingName;
						FString ExistingState;
						FString ExistingDetail;
						(*Existing)->TryGetStringField(TEXT("name"), ExistingName);
						(*Existing)->TryGetStringField(TEXT("state"), ExistingState);
						(*Existing)->TryGetStringField(TEXT("detail"), ExistingDetail);
						return ExistingName == ManagedName &&
							ExistingState == ManagedStateValue &&
							ExistingDetail == ManagedDetail;
					});
				if (!bAlreadyPresent)
				{
					Phases.Add(ManagedPhaseValue);
				}
			}
			FString ManagedState;
			if (Managed->TryGetStringField(TEXT("state"), ManagedState))
			{
				Root->SetStringField(TEXT("managedState"), ManagedState);
			}
			const TSharedPtr<FJsonObject>* ProgramLoaderPrewarm = nullptr;
			if (Managed->TryGetObjectField(
					TEXT("programLoaderPrewarm"),
					ProgramLoaderPrewarm) &&
				ProgramLoaderPrewarm != nullptr && ProgramLoaderPrewarm->IsValid())
			{
				Root->SetObjectField(
					TEXT("programLoaderPrewarm"),
					*ProgramLoaderPrewarm);
			}
		}

		bool IsAuthoringPublication() const
		{
			FString Source;
			return Root.IsValid() &&
				Root->TryGetStringField(TEXT("source"), Source) &&
				Source == TEXT("authoring");
		}

		FString Finish(
			const FString& State,
			int32 CandidateGeneration,
			int32 ActiveGeneration,
			const UFinareWorldSubsystem* Host,
			bool bSemanticDebugActive,
			const FString& Failure = FString(),
			int32 RetiredLoadContextsAlive = INDEX_NONE)
		{
			Root->SetStringField(TEXT("state"), State);
			if (!Root->HasField(TEXT("candidateGeneration")))
			{
				Root->SetNumberField(TEXT("candidateGeneration"), CandidateGeneration);
			}
			if (!Root->HasField(TEXT("activeGeneration")))
			{
				Root->SetNumberField(TEXT("activeGeneration"), ActiveGeneration);
			}
			Root->SetNumberField(TEXT("worldCandidateGeneration"), CandidateGeneration);
			Root->SetNumberField(TEXT("worldActiveGeneration"), ActiveGeneration);
			Root->SetArrayField(TEXT("phases"), Phases);
			if (State == TEXT("restartRequired"))
			{
				Root->SetBoolField(TEXT("restartRequired"), true);
				Root->SetStringField(TEXT("requiredAction"), TEXT("restartEditor"));
			}
			if (!Failure.IsEmpty())
			{
				Root->SetStringField(TEXT("failure"), Failure.Left(4096));
			}
			const TSharedRef<FJsonObject> Resources = MakeShared<FJsonObject>();
			Resources->SetNumberField(
				TEXT("registeredObjects"),
				Host != nullptr ? Host->NumRegisteredObjects() : 0);
			Resources->SetNumberField(
				TEXT("eventSubscriptions"),
				Host != nullptr ? Host->GetEventSubscriptionCount() : 0);
			Resources->SetNumberField(
				TEXT("pendingAsyncRequests"),
				Host != nullptr ? Host->GetPendingAsyncRequestCount() : 0);
			Resources->SetNumberField(
				TEXT("queuedAsyncCompletions"),
				Host != nullptr ? Host->GetQueuedAsyncCompletionCount() : 0);
			Resources->SetNumberField(
				TEXT("ownedAsyncResources"),
				Host != nullptr ? Host->GetOwnedAsyncResourceCount() : 0);
			Resources->SetBoolField(TEXT("semanticDebugActive"), bSemanticDebugActive);
			if (RetiredLoadContextsAlive != INDEX_NONE)
			{
				Resources->SetNumberField(
					TEXT("retiredLoadContextsAlive"),
					RetiredLoadContextsAlive);
			}
			Root->SetObjectField(TEXT("resources"), Resources);

			FString Json;
			const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
				TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json);
			return FJsonSerializer::Serialize(Root.ToSharedRef(), Writer) ? Json : FString();
		}

	private:
		TSharedPtr<FJsonObject> Root;
		TArray<TSharedPtr<FJsonValue>> Phases;
	};
}
