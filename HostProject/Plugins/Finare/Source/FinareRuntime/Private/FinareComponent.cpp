#include "FinareComponent.h"
#include "Component/FinareComponentInternal.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformProperties.h"
#include "HAL/PlatformTime.h"
#include "Dom/JsonObject.h"
#include "EnhancedInputComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "FinareAsset.h"
#include "FinareAuthoringActivationScope.h"
#include "FinareBlueprint.h"
#include "FinareCoreClrHost.h"
#include "FinareDeclarationMaterializer.h"
#include "FinareNativeTransport.h"
#include "FinareObjectRegistry.h"
#include "FinareRuntimeDiagnostic.h"
#include "FinareWorldSubsystem.h"
#include "FinareWorldContext.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"
#include "UObject/StructOnScope.h"

#include <atomic>

namespace UE::Finare::Component::Private
{
	bool ShouldPreferCompiledChunks()
	{
		return !FParse::Param(
			FCommandLine::Get(),
			TEXT("FinareDisableCompiledChunks"));
	}

	bool HasDirectActorComponentLifecycleOverride(
		const UFinareAsset* ScriptAsset,
		const UObject* Receiver,
		FName FunctionName)
	{
		if (ScriptAsset == nullptr || Receiver == nullptr ||
			ScriptAsset->ScriptClassKind != EFinareClassKind::ActorComponent ||
			!ScriptAsset->GeneratedClassPath.IsValid())
		{
			return false;
		}

		UClass* ExpectedClass =
			ScriptAsset->GeneratedClassPath.TryLoadClass<UObject>();
		if (ExpectedClass == nullptr ||
			!ExpectedClass->GetPathName().Equals(
				ScriptAsset->GeneratedClassPath.ToString(),
				ESearchCase::CaseSensitive))
		{
			return false;
		}
		const UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(ExpectedClass);
		if (GeneratedClass == nullptr ||
			GeneratedClass->ManagedScriptAsset == nullptr ||
			!ScriptAsset->ScriptClassId.IsValid() ||
			GeneratedClass->ManagedScriptAsset->ScriptClassId != ScriptAsset->ScriptClassId ||
			!Receiver->IsA(ExpectedClass))
		{
			return false;
		}

		const FFinareManagedFunctionBinding* Binding =
			GeneratedClass->ManagedFunctionBindings.Find(FunctionName);
		if (Binding == nullptr || Binding->AbiVersion != 3 ||
			!Binding->bBlueprintEvent || Binding->bStatic ||
			Binding->RpcTarget != EFinareRpcTarget::None ||
			Binding->bInterfaceFunction || !Binding->RepNotifyProperty.IsNone() ||
			Binding->BlueprintEventSuperMode !=
			EFinareBlueprintEventSuperMode::Explicit ||
			Binding->BlueprintOverrideDeclaringTypePath.IsEmpty() ||
			Binding->BlueprintOverrideFunctionName.IsEmpty() ||
			FName(*Binding->BlueprintOverrideFunctionName) != FunctionName)
		{
			return false;
		}

		UClass* DeclaringClass = FSoftClassPath(
			Binding->BlueprintOverrideDeclaringTypePath).TryLoadClass<UObject>();
		if (DeclaringClass != UActorComponent::StaticClass())
		{
			return false;
		}

		const UFunction* LocalFunction = GeneratedClass->FindFunctionByName(
			FunctionName,
			EIncludeSuperFlag::ExcludeSuper);
		return LocalFunction != nullptr &&
			LocalFunction->GetOuter() == GeneratedClass &&
			LocalFunction->HasAnyFunctionFlags(FUNC_BlueprintEvent) &&
			!LocalFunction->HasAnyFunctionFlags(FUNC_Static | FUNC_Net);
	}

	const UFinareBlueprintGeneratedClass* GetExactGeneratedClassForAsset(
		const UFinareAsset* ScriptAsset)
	{
		if (ScriptAsset == nullptr ||
			!ScriptAsset->ScriptClassId.IsValid() ||
			!ScriptAsset->GeneratedClassPath.IsValid())
		{
			return nullptr;
		}
		UClass* ExpectedClass = ScriptAsset->GeneratedClassPath.TryLoadClass<UObject>();
		if (ExpectedClass == nullptr ||
			!ExpectedClass->GetPathName().Equals(
				ScriptAsset->GeneratedClassPath.ToString(),
				ESearchCase::CaseSensitive))
		{
			return nullptr;
		}
		const UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(ExpectedClass);
		if (GeneratedClass == nullptr ||
			GeneratedClass->ManagedScriptAsset == nullptr ||
			GeneratedClass->ManagedScriptAsset->ScriptClassId != ScriptAsset->ScriptClassId)
		{
			return nullptr;
		}
		return GeneratedClass;
	}

	FString GetAbsoluteProjectDir()
	{
		FString ProjectDir = FPlatformProperties::RequiresCookedData()
			                     ? FPaths::Combine(FPlatformProcess::BaseDir(), TEXT("../.."))
			                     : FPaths::ProjectDir();
		ProjectDir = FPaths::ConvertRelativePathToFull(ProjectDir);
		FPaths::NormalizeDirectoryName(ProjectDir);
		return ProjectDir;
	}

	uint64 AllocateScriptInstanceId()
	{
		static std::atomic<uint64> NextInstanceId{1};
		for (;;)
		{
			const uint64 Result = NextInstanceId.fetch_add(1, std::memory_order_relaxed);
			if (Result != 0)
			{
				return Result;
			}
		}
	}

	ETriggerEvent ToEnhancedInputTriggerEvent(
		EFinareManagedInputTriggerEvent TriggerEvent)
	{
		switch (TriggerEvent)
		{
		case EFinareManagedInputTriggerEvent::Started:
			return ETriggerEvent::Started;
		case EFinareManagedInputTriggerEvent::Ongoing:
			return ETriggerEvent::Ongoing;
		case EFinareManagedInputTriggerEvent::Triggered:
			return ETriggerEvent::Triggered;
		case EFinareManagedInputTriggerEvent::Completed:
			return ETriggerEvent::Completed;
		case EFinareManagedInputTriggerEvent::Canceled:
			return ETriggerEvent::Canceled;
		default:
			return ETriggerEvent::None;
		}
	}

	bool InputValueTypeMatches(
		EFinareManagedInputValueType Declared,
		EInputActionValueType Reflected)
	{
		switch (Declared)
		{
		case EFinareManagedInputValueType::Boolean:
			return Reflected == EInputActionValueType::Boolean;
		case EFinareManagedInputValueType::Axis1D:
			return Reflected == EInputActionValueType::Axis1D;
		case EFinareManagedInputValueType::Axis2D:
			return Reflected == EInputActionValueType::Axis2D;
		case EFinareManagedInputValueType::Axis3D:
			return Reflected == EInputActionValueType::Axis3D;
		default:
			return false;
		}
	}

	void StoreFloat32(float Value, uint64& OutPayload)
	{
		OutPayload = 0;
		FMemory::Memcpy(&OutPayload, &Value, sizeof(Value));
	}

	void StoreFloat64(double Value, uint64& OutPayload)
	{
		FMemory::Memcpy(&OutPayload, &Value, sizeof(Value));
	}

	const TCHAR* DescribeWorldType(EWorldType::Type WorldType)
	{
		switch (WorldType)
		{
		case EWorldType::None: return TEXT("None");
		case EWorldType::Game: return TEXT("Game");
		case EWorldType::Editor: return TEXT("Editor");
		case EWorldType::PIE: return TEXT("PIE");
		case EWorldType::EditorPreview: return TEXT("EditorPreview");
		case EWorldType::GamePreview: return TEXT("GamePreview");
		case EWorldType::GameRPC: return TEXT("GameRPC");
		case EWorldType::Inactive: return TEXT("Inactive");
		default: return TEXT("Unknown");
		}
	}

	struct FScriptComponentTemplateReferenceMap
	{
		TMap<const UObject*, UFinareComponent*> UniqueTemplates;
		TSet<const UObject*> AmbiguousTemplates;

		void Add(const UObject* Template, UFinareComponent* Instance)
		{
			if (Template == nullptr || Instance == nullptr ||
				AmbiguousTemplates.Contains(Template))
			{
				return;
			}

			UFinareComponent** Existing = UniqueTemplates.Find(Template);
			if (Existing == nullptr)
			{
				UniqueTemplates.Add(Template, Instance);
				return;
			}
			if (*Existing != Instance)
			{
				UniqueTemplates.Remove(Template);
				AmbiguousTemplates.Add(Template);
			}
		}
	};

	bool IsInActorClassHierarchy(
		const UClass* CandidateClass,
		const UClass* ActorClass)
	{
		if (CandidateClass == nullptr || ActorClass == nullptr)
		{
			return false;
		}
		for (const UClass* Current = ActorClass;
			 Current != nullptr;
			 Current = Current->GetSuperClass())
		{
			if (Current == CandidateClass)
			{
				return true;
			}
		}
		return false;
	}

	bool IsActorClassOwnedTemplate(
		const UObject* Template,
		const AActor* Owner)
	{
		if (Template == nullptr || Owner == nullptr ||
			Template->HasAnyFlags(RF_ClassDefaultObject))
		{
			return false;
		}

		const UClass* ActorClass = Owner->GetClass();
		for (const UObject* Outer = Template->GetOuter();
			 Outer != nullptr;
			 Outer = Outer->GetOuter())
		{
			if (const UClass* OuterClass = Cast<UClass>(Outer);
				OuterClass != nullptr &&
				IsInActorClassHierarchy(OuterClass, ActorClass))
			{
				return true;
			}
			if (Outer->HasAnyFlags(RF_ClassDefaultObject) &&
				IsInActorClassHierarchy(Outer->GetClass(), ActorClass))
			{
				return true;
			}
		}
		return false;
	}

	void AddComponentArchetypeChain(
		FScriptComponentTemplateReferenceMap& OutMap,
		UFinareComponent* Instance,
		const AActor* Owner)
	{
		if (Instance == nullptr || Owner == nullptr || Instance->IsTemplate())
		{
			return;
		}

		TSet<const UObject*> Visited;
		for (UObject* Archetype = Instance->GetArchetype();
			 Archetype != nullptr && !Visited.Contains(Archetype);
			 Archetype = Archetype->GetArchetype())
		{
			Visited.Add(Archetype);
			if (Cast<UFinareComponent>(Archetype) != nullptr &&
				IsActorClassOwnedTemplate(Archetype, Owner))
			{
				OutMap.Add(Archetype, Instance);
			}
		}
	}

	void RemapScriptObjectProperties(
		UObject* Instance,
		const FScriptComponentTemplateReferenceMap& ReferenceMap)
	{
		if (Instance == nullptr || Instance->IsTemplate())
		{
			return;
		}

		// Ordinary Blueprint descendants also inherit Script Class properties.
		for (TFieldIterator<FProperty> It(Instance->GetClass()); It; ++It)
		{
			FProperty* Property = *It;
			if (Property == nullptr ||
				Property->ArrayDim != 1 ||
				!Property->HasAnyPropertyFlags(CPF_BlueprintVisible) ||
				Cast<UFinareBlueprintGeneratedClass>(Property->GetOwner<UClass>()) == nullptr)
			{
				continue;
			}

			FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property);
			if (ObjectProperty == nullptr)
			{
				continue;
			}

			UObject* CurrentValue =
				ObjectProperty->GetObjectPropertyValue_InContainer(Instance);
			if (CurrentValue == nullptr ||
				ReferenceMap.AmbiguousTemplates.Contains(CurrentValue))
			{
				continue;
			}

			UFinareComponent* const* Replacement =
				ReferenceMap.UniqueTemplates.Find(CurrentValue);
			if (Replacement != nullptr && *Replacement != nullptr &&
				*Replacement != CurrentValue)
			{
				ObjectProperty->SetObjectPropertyValue_InContainer(
					Instance,
					*Replacement);
			}
		}
	}

	void RemapScriptComponentTemplateReferences(UFinareComponent& RegisteredComponent)
	{
		if (RegisteredComponent.IsTemplate())
		{
			return;
		}

		AActor* Owner = RegisteredComponent.GetOwner();
		if (Owner == nullptr || Owner->IsTemplate())
		{
			return;
		}

		FScriptComponentTemplateReferenceMap ReferenceMap;
		TArray<UActorComponent*> Components;
		Owner->GetComponents(Components);
		for (UActorComponent* Component : Components)
		{
			AddComponentArchetypeChain(
				ReferenceMap,
				Cast<UFinareComponent>(Component),
				Owner);
		}

		for (UActorComponent* Component : Components)
		{
			RemapScriptObjectProperties(Component, ReferenceMap);
		}
		RemapScriptObjectProperties(Owner, ReferenceMap);
	}
}


UFinareComponent::UFinareComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

void UFinareComponent::OnRegister()
{
	Super::OnRegister();
	UE::Finare::Component::Private::RemapScriptComponentTemplateReferences(*this);
	if (UObject* Receiver = GetNativeReceiver())
	{
		if (UFinareWorldSubsystem* Host = GetWorld() != nullptr
				? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
				: nullptr;
			Host != nullptr && Host->IsNativeRuntimeReady())
		{
				FString Error;
				if (!Host->RegisterManagedReceiver(Receiver, this, Error))
				{
					UE_LOG(
						LogTemp,
						Error,
						TEXT("Finare could not register native receiver '%s': %s"),
						*Receiver->GetPathName(),
						*Error);
				}
			}
		}
}

void UFinareComponent::OnUnregister()
{
	if (UObject* Receiver = GetNativeReceiver())
	{
		if (UFinareWorldSubsystem* Host = GetWorld() != nullptr
				? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
				: nullptr)
		{
			Host->UnregisterManagedReceiver(Receiver, this);
		}
	}
	Super::OnUnregister();
}

void UFinareComponent::BeginPlay()
{
#if WITH_EDITOR
	const bool bAuthoringActivationSuppressed =
		FFinareAuthoringActivationScope::IsSuppressedForComponent(*this);
#else
	constexpr bool bAuthoringActivationSuppressed = false;
#endif
	const bool bStartManagedBeginPlayBeforeSuper =
		!bAuthoringActivationSuppressed &&
		bStartAutomatically &&
		HasConfiguredManagedLifecycleOverride(
			FName(TEXT("ReceiveBeginPlay")));
	if (bStartManagedBeginPlayBeforeSuper)
	{
		// The managed ReceiveBeginPlay body must be active before the native
		// ActorComponent lifecycle invokes its Blueprint event. StartScript
		// failure is intentionally ignored here so Super still completes the
		// native lifecycle and preserves the existing failure diagnostic.
		StartScript();
	}

	Super::BeginPlay();
	if (!bAuthoringActivationSuppressed &&
		bStartAutomatically &&
		!bStartManagedBeginPlayBeforeSuper)
	{
		StartScript();
	}
}

void UFinareComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	const bool bStopManagedEndPlayAfterSuper =
		bScriptRunning &&
		HasActiveManagedLifecycleOverride(FName(TEXT("ReceiveEndPlay")));
	if (bStopManagedEndPlayAfterSuper)
	{
		// Native ActorComponent::EndPlay invokes the Blueprint event from
		// Super, so retain the managed owner until that event has dispatched.
		Super::EndPlay(EndPlayReason);
		StopScript();
		return;
	}

	StopScript();
	Super::EndPlay(EndPlayReason);
}

void UFinareComponent::TickComponent(
	float DeltaTime,
	ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (bNativeReceiverExplicit)
	{
		if (UActorComponent* ReceiverComponent = Cast<UActorComponent>(NativeReceiver.Get());
			ReceiverComponent == nullptr ||
			!ReceiverComponent->IsRegistered() ||
			ReceiverComponent->GetOwner() != GetOwner())
		{
			StopScript();
			DestroyComponent();
			return;
		}
	}
	if (!bScriptRunning)
	{
		SetComponentTickEnabled(false);
		return;
	}
	if (bStopRequestedByInputFailure)
	{
		StopScript();
		return;
	}

	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (bSemanticDebugEnabled && Host != nullptr)
	{
		Host->PumpManagedBridgeCalls();
	}

	if (ConsumeReloadRequest() && !ReloadScript())
	{
		return;
	}

	bool bSemanticExecutionCompletedThisFrame = false;
	if (bSemanticDebugEnabled && bSemanticDebugTickActive)
	{
		FString DebugError;
		bool bFaulted = false;
		if (!RefreshSemanticDebugState(DebugError, bFaulted))
		{
			SetScriptFailure(MoveTemp(DebugError));
			StopScript();
			return;
		}
		bSemanticExecutionCompletedThisFrame = !bSemanticDebugTickActive;
		if (bFaulted)
		{
			StopScript();
			return;
		}
	}

	if (bDebugPausedAtFrameBoundary && !bDebugStepFrameRequested)
	{
		SetComponentTickEnabled(true);
		return;
	}
	const bool bStepManagedFrame = bDebugStepFrameRequested;
	bDebugStepFrameRequested = false;

	if (bTickAutomatically || bStepManagedFrame || bProcessingNativeReceiverTick)
	{
		FString Error;
		if (bSemanticDebugEnabled)
		{
			if (!bSemanticExecutionCompletedThisFrame && !bSemanticDebugTickActive)
			{
				if (Host == nullptr || !Host->BeginManagedScriptDebugTick(
					ManagedScriptInstanceId,
					DeltaTime,
					Error))
				{
					SetScriptFailure(
						Host == nullptr
							? TEXT("The Finare World host is unavailable during semantic Tick.")
							: MoveTemp(Error));
					StopScript();
					return;
				}
				bSemanticDebugTickActive = true;
				bSemanticDebugPaused = false;
				SemanticDebugStateJson.Reset();
			}
		}
		else if (Host == nullptr ||
			!Host->TickManagedScript(ManagedScriptInstanceId, DeltaTime, Error))
		{
			SetScriptFailure(
				Host == nullptr
					? TEXT("The Finare World host is unavailable during Tick.")
					: MoveTemp(Error));
			StopScript();
			return;
		}
	}

	SetComponentTickEnabled(
		bTickAutomatically || bReloadRequested || bDebugPausedAtFrameBoundary ||
		bSemanticDebugEnabled);
}

bool UFinareComponent::TickManagedScriptFromNativeReceiver(
	float DeltaSeconds,
	FString& OutError)
{
	check(IsInGameThread());
	OutError.Reset();
	if (!bScriptRunning || ManagedScriptInstanceId == 0)
	{
		OutError = TEXT("The managed execution host is not running for its native receiver.");
		return false;
	}
	if (!bNativeReceiverExplicit || bProcessingNativeReceiverTick)
	{
		OutError = TEXT("A receiver Tick requires a non-reentrant internal execution host.");
		return false;
	}
	TGuardValue<bool> ReceiverTickGuard(bProcessingNativeReceiverTick, true);
	// Use the same reload, debugger, async and failure path as existing hosts.
	TickComponent(DeltaSeconds, LEVELTICK_All, &PrimaryComponentTick);
	if (!bScriptRunning) OutError = LastScriptError;
	return bScriptRunning;
}

#if WITH_EDITOR
void UFinareComponent::PostEditChangeChainProperty(
	FPropertyChangedChainEvent& PropertyChangedEvent)
{
	Super::PostEditChangeChainProperty(PropertyChangedEvent);

	const FName ScriptStateName =
		GET_MEMBER_NAME_CHECKED(UFinareComponent, ScriptState);
	if (PropertyChangedEvent.GetMemberPropertyName() != ScriptStateName)
	{
		return;
	}

	const FName ChangedName = PropertyChangedEvent.GetPropertyName();
	if (ChangedName != ScriptStateName)
	{
		if (const FPropertyBagPropertyDesc* Desc =
			ScriptState.FindPropertyDescByName(ChangedName))
		{
			MarkScriptStateOverridden(Desc->ID);
			return;
		}
	}

	// A whole-bag event does not identify the nested field. FixedLayout prevents
	// structural edits, so conservatively retain all values as explicit overrides.
	if (const UPropertyBag* BagStruct = ScriptState.GetPropertyBagStruct())
	{
		for (const FPropertyBagPropertyDesc& Desc : BagStruct->GetPropertyDescs())
		{
			MarkScriptStateOverridden(Desc.ID);
		}
	}
}
#endif

bool UFinareComponent::StartScript()
{
	check(IsInGameThread());
#if WITH_EDITOR
	// Reinstancing can dispatch BeginPlay more than once for an already
	// initialized actor.  Authoring owns the old generation until its whole
	// transaction exits, so reject every forwarded/explicit start before any
	// attempt state, host claim, or managed handle is created.
	if (FFinareAuthoringActivationScope::IsSuppressedForComponent(*this))
	{
		return false;
	}
#endif
	if (bScriptRunning)
	{
		return true;
	}
	UE::Finare::Component::Private::RemapScriptComponentTemplateReferences(*this);
	bManagedStartAttempted = true;
	ON_SCOPE_EXIT
	{
		if (!bScriptRunning)
		{
			InitialRepNotifies.Reset();
		}
	};
	const double StartSeconds = FPlatformTime::Seconds();
	LastStartMilliseconds = 0.0;

	UWorld* World = GetWorld();
	UFinareWorldSubsystem* Host =
		World != nullptr
			? World->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr || !Host->IsManagedWorldReady())
	{
		SetScriptFailure(TEXT("The Finare managed World host is unavailable."));
		return false;
	}
	const double HostValidationMilliseconds =
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0;

	double PhaseStartSeconds = FPlatformTime::Seconds();
	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	FString ResolutionError;
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		ResolutionError))
	{
		SetScriptFailure(MoveTemp(ResolutionError));
		return false;
	}
	if (!IFileManager::Get().FileExists(*ResolvedAssemblyPath))
	{
		SetScriptFailure(FString::Printf(
			TEXT("The managed script assembly does not exist: '%s'."),
			*ResolvedAssemblyPath));
		return false;
	}
	const double ConfigurationMilliseconds =
		(FPlatformTime::Seconds() - PhaseStartSeconds) * 1000.0;

	PhaseStartSeconds = FPlatformTime::Seconds();
	FInstancedPropertyBag CandidateScriptState;
	TArray<FGuid> CandidateOverrideIds;
	FFinareStateMigrationReport CandidateMigration;
	FString CandidateDeclarationAssetPath;
	if (!BuildScriptState(
		ResolvedAsset,
		ScriptState,
		GetEffectiveScriptStateOverrideIds(),
		CandidateScriptState,
		CandidateOverrideIds,
		CandidateMigration,
		CandidateDeclarationAssetPath,
		ResolutionError))
	{
		SetScriptFailure(MoveTemp(ResolutionError));
		return false;
	}
	const double StateMaterializationMilliseconds =
		(FPlatformTime::Seconds() - PhaseStartSeconds) * 1000.0;

	PhaseStartSeconds = FPlatformTime::Seconds();
	UObject* ReceiverObject = GetNativeReceiver();
	if (ReceiverObject == nullptr)
	{
		SetScriptFailure(TEXT("The managed Script Component has no valid native receiver."));
		return false;
	}
	UObject* ScriptTarget = GetScriptTarget();
	FString Error;
	if (ResolvedAsset != nullptr &&
		!ResolvedAsset->ValidateGeneratedClassIdentity(ReceiverObject, ScriptTarget, Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	FString BlueprintOverrideActivationContract =
		TEXT("{\"schema\":\"unifiedscript.blueprint-override-contract/v0.1\",\"overrides\":[]}");
	if (ResolvedAsset != nullptr &&
		ResolvedAsset->ScriptClassKind != EFinareClassKind::None)
	{
		UClass* ResolvedGeneratedClass =
			ResolvedAsset->GeneratedClassPath.TryLoadClass<UObject>();
		UFinareBlueprintGeneratedClass* GeneratedClass =
			Cast<UFinareBlueprintGeneratedClass>(ResolvedGeneratedClass);
		if (GeneratedClass == nullptr ||
			!GeneratedClass->BuildBlueprintOverrideActivationContract(
				BlueprintOverrideActivationContract,
				Error))
		{
			if (Error.IsEmpty())
			{
				Error = FString::Printf(
					TEXT(
						"Finare Class '%s' has no exact generated class carrier at '%s' for activation contract construction."),
					*ResolvedAsset->GetPathName(),
					*ResolvedAsset->GeneratedClassPath.ToString());
			}
			SetScriptFailure(MoveTemp(Error));
			return false;
		}
	}
	const FName ResolvedOwnershipKey = LifecycleOwnershipKey.IsNone()
		                                   ? FName(*ResolvedTypeName)
		                                   : LifecycleOwnershipKey;
	if (!Host->ClaimGameplayLifecycle(
		this,
		ReceiverObject,
		ResolvedOwnershipKey,
		EFinareRuntimeOwner::Finare,
		Error))
	{
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	auto ReleaseCandidateOwnership = [&]()
	{
		FString ReleaseError;
		if (!Host->ReleaseGameplayLifecycle(
			this,
			ReceiverObject,
			ResolvedOwnershipKey,
			EFinareRuntimeOwner::Finare,
			ReleaseError))
		{
			Error = Error.IsEmpty()
				        ? MoveTemp(ReleaseError)
				        : Error + TEXT(" Ownership rollback also failed: ") + ReleaseError;
		}
	};
	const double OwnershipMilliseconds =
		(FPlatformTime::Seconds() - PhaseStartSeconds) * 1000.0;

	PhaseStartSeconds = FPlatformTime::Seconds();
	FFinareObjectHandleResult HandleResult;
	if (!Host->RegisterManagedReceiver(ReceiverObject, this, Error))
	{
		ReleaseCandidateOwnership();
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	const FFinareObjectHandle HostHandle = Host->RegisterObject(ReceiverObject, HandleResult);
	if (!HandleResult.IsSuccess())
	{
		Error = HandleResult.Message;
		Host->UnregisterManagedReceiver(ReceiverObject, this);
		ReleaseCandidateOwnership();
		SetScriptFailure(MoveTemp(Error));
		return false;
	}

	FFinareObjectHandle TargetHandle = HostHandle;
	if (ScriptTarget != ReceiverObject)
	{
		TargetHandle = Host->RegisterObject(ScriptTarget, HandleResult);
		if (!HandleResult.IsSuccess())
		{
			FFinareObjectHandleResult ReleaseResult;
			Host->ReleaseObject(HostHandle, ReleaseResult);
			Host->UnregisterManagedReceiver(ReceiverObject, this);
			Error = HandleResult.Message;
			ReleaseCandidateOwnership();
			SetScriptFailure(MoveTemp(Error));
			return false;
		}
	}
	const double HandleRegistrationMilliseconds =
		(FPlatformTime::Seconds() - PhaseStartSeconds) * 1000.0;

	const uint64 InstanceId =
		UE::Finare::Component::Private::AllocateScriptInstanceId();
	FInstancedPropertyBag PreviousScriptState = ScriptState;
	TArray<FGuid> PreviousOverrideIds = ScriptStateOverrideIds;
	const bool bPreviousOverrideBaselineInitialized =
		bScriptStateOverrideBaselineInitialized;
	const int32 PreviousOverrideCount = MaterializedStateOverrideCount;
	ScriptState = MoveTemp(CandidateScriptState);
	ScriptStateOverrideIds = MoveTemp(CandidateOverrideIds);
	bScriptStateOverrideBaselineInitialized = true;
	PhaseStartSeconds = FPlatformTime::Seconds();
	if (!Host->CreateManagedScriptWithBlueprintContract(
		InstanceId,
		HostHandle,
		TargetHandle,
		ResolvedAssemblyPath,
		ResolvedTypeName,
		BlueprintOverrideActivationContract,
		Error))
	{
		ScriptState = MoveTemp(PreviousScriptState);
		ScriptStateOverrideIds = MoveTemp(PreviousOverrideIds);
		bScriptStateOverrideBaselineInitialized =
			bPreviousOverrideBaselineInitialized;
		MaterializedStateOverrideCount = PreviousOverrideCount;
		FFinareObjectHandleResult ReleaseResult;
		if (TargetHandle != HostHandle)
		{
			Host->ReleaseObject(TargetHandle, ReleaseResult);
		}
		Host->ReleaseObject(HostHandle, ReleaseResult);
		Host->UnregisterManagedReceiver(ReceiverObject, this);
		ReleaseCandidateOwnership();
		SetScriptFailure(MoveTemp(Error));
		return false;
	}
	const double ManagedActivationMilliseconds =
		(FPlatformTime::Seconds() - PhaseStartSeconds) * 1000.0;

	PhaseStartSeconds = FPlatformTime::Seconds();
	ManagedScriptInstanceId = InstanceId;
	ManagedHostHandle = HostHandle.Value;
	ManagedTargetHandle = TargetHandle.Value;
	ActiveLifecycleOwnershipKey = ResolvedOwnershipKey;
	ActiveLifecycleHostObject = ReceiverObject;
	bScriptRunning = true;
	ActiveGeneration = TEXT("1");
	ActiveScriptAsset = ResolvedAsset;
	ActiveScriptAssetPath = ResolvedAsset != nullptr
		                        ? ResolvedAsset->GetPathName()
		                        : FString();
	ActiveDeclarationAssetPath = MoveTemp(CandidateDeclarationAssetPath);
	ApplyStateMigrationDiagnostics(CandidateMigration);
	ActiveResolvedAssemblyPath = ResolvedAssemblyPath;
	ActiveResolvedTypeName = ResolvedTypeName;
	LastScriptError.Reset();
	LastRuntimeDiagnostic = {};
	bDebugPausedAtFrameBoundary = false;
	bDebugStepFrameRequested = false;
	bSemanticDebugEnabled = false;
	bSemanticDebugTickActive = false;
	bSemanticDebugPaused = false;
	SemanticDebugStateJson.Reset();
	bGameplayProfilerEnabled = false;
	LastGameplayProfileTrace.Reset();
	bStopRequestedByInputFailure = false;
	BindManagedActorEvents();
	FString InputBindingError;
	if (!BindManagedInputActions(InputBindingError))
	{
		SetScriptFailure(MoveTemp(InputBindingError));
		StopScript();
		return false;
	}
	SetComponentTickEnabled(bTickAutomatically || bReloadRequested);
	const double FinalizationMilliseconds =
		(FPlatformTime::Seconds() - PhaseStartSeconds) * 1000.0;
	LastStartMilliseconds = FMath::Max(
		0.001,
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0);
	UE_LOG(
		LogTemp,
		Display,
		TEXT("Finare started '%s' from '%s' (asset='%s', startupMs=%.6f)."),
		*ResolvedTypeName,
		*ResolvedAssemblyPath,
		ActiveScriptAssetPath.IsEmpty() ? TEXT("legacy-direct") : *ActiveScriptAssetPath,
		LastStartMilliseconds);
	UE_LOG(
		LogTemp,
		Display,
		TEXT(
			"Finare startup phases: Type=%s, Mode=%s, HostMs=%.6f, ConfigurationMs=%.6f, StateMs=%.6f, OwnershipMs=%.6f, HandlesMs=%.6f, ManagedMs=%.6f, FinalizationMs=%.6f"
		),
		*ResolvedTypeName,
		ResolvedAssemblyPath.EndsWith(TEXT(".uschunk"), ESearchCase::IgnoreCase)
		? TEXT("chunk")
		: TEXT("loose"),
		HostValidationMilliseconds,
		ConfigurationMilliseconds,
		StateMaterializationMilliseconds,
		OwnershipMilliseconds,
		HandleRegistrationMilliseconds,
		ManagedActivationMilliseconds,
		FinalizationMilliseconds);
	auto Pending = MoveTemp(InitialRepNotifies);
	InitialRepNotifies.Reset();
	for (const auto& Notify : Pending)
	{
		if (bScriptRunning && Notify->Target.IsValid() &&
			Notify->Target->FindFunction(Notify->Function->GetFName()) == Notify->Function.Get())
		{
			Notify->Target->ProcessEvent(Notify->Function, Notify->Parameters.GetStructMemory());
		}
	}
	return true;
}

bool UFinareComponent::QueueInitialRepNotify(UObject* Target, UFunction* Function, const void* Parameters)
{
	check(IsInGameThread());
	if (bScriptRunning || bManagedStartAttempted || !bStartAutomatically || HasBegunPlay() || !Target || !Function ||
		Function->NumParms > 1 || Function->GetReturnProperty() != nullptr ||
		(Function->NumParms != 0 && Parameters == nullptr))
	{
		return false;
	}
	const auto* Class = Cast<UFinareBlueprintGeneratedClass>(Function->GetOuter());
	const auto* Binding = Class ? Class->ManagedFunctionBindings.Find(Function->GetFName()) : nullptr;
	if (!Binding || Binding->RepNotifyProperty.IsNone())
	{
		return false;
	}
	if (!OwnsConfiguredManagedOverride(Class))
	{
		return false;
	}
	const UFinareAsset* ConfiguredAsset = ScriptAsset.Get();
	if (ConfiguredAsset == nullptr && !ScriptAssetPath.IsEmpty())
	{
		const FSoftObjectPath AssetReference(ScriptAssetPath);
		ConfiguredAsset = Cast<UFinareAsset>(
			AssetReference.IsValid() ? AssetReference.TryLoad() : nullptr);
	}
	const UObject* ExpectedTarget =
		ConfiguredAsset != nullptr &&
		ConfiguredAsset->ScriptClassKind == EFinareClassKind::ActorComponent
			? static_cast<const UObject*>(GetNativeReceiver())
			: GetOwner() != nullptr
			? static_cast<const UObject*>(GetOwner())
			: static_cast<const UObject*>(this);
	if (Target != ExpectedTarget)
	{
		return false;
	}
	// Multiple pre-start updates retain the first old value; hydration will
	// expose the newest replicated state, matching UE's coalesced notification.
	if (InitialRepNotifies.ContainsByPredicate([&](const auto& N) { return N->Function == Function; }))
	{
		return true;
	}
	if (InitialRepNotifies.Num() >= 256)
	{
		return false;
	}
	InitialRepNotifies.Add(MakeShared<FFinareInitialRepNotify>(Target, Function, Parameters));
	return true;
}

void UFinareComponent::StopScript()
{
	check(IsInGameThread());
	if (bStopInProgress)
	{
		return;
	}
	TGuardValue<bool> StopGuard(bStopInProgress, true);
	// UObject deletion retires its registry slot before the World prunes the
	// weak receiver route. Releasing that already-retired lease is normal cleanup.
	const bool bCollectedObjectReceiver = bWorldOwnedObjectExecutionHost && !NativeReceiver.IsValid();
	InitialRepNotifies.Reset();
	UnbindManagedInputActions();
	bStopRequestedByInputFailure = false;
	if (!bScriptRunning && ManagedScriptInstanceId == 0 &&
		ManagedHostHandle == 0 && ManagedTargetHandle == 0 &&
		ActiveLifecycleOwnershipKey.IsNone() &&
		!bWorldOwnedObjectExecutionHost)
	{
		SetComponentTickEnabled(false);
		return;
	}

	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	UnbindManagedActorEvents();
	FString StopError;
	if (Host != nullptr && Host->IsManagedWorldReady() && ManagedScriptInstanceId != 0)
	{
		FString DebugStopError;
		if (!DisableSemanticDebugAndDrain(DebugStopError))
		{
			StopError = MoveTemp(DebugStopError);
		}
		if (bGameplayProfilerEnabled)
		{
			FString ProfileError;
			if (!Host->GetManagedScriptProfilerTrace(
					ManagedScriptInstanceId,
					LastGameplayProfileTrace,
					ProfileError) &&
				StopError.IsEmpty())
			{
				StopError = MoveTemp(ProfileError);
			}
		}
		FString DestroyError;
		if (!Host->DestroyManagedScript(ManagedScriptInstanceId, DestroyError) &&
			StopError.IsEmpty())
		{
			StopError = MoveTemp(DestroyError);
		}
	}

	if (Host != nullptr && Host->IsNativeRuntimeReady())
	{
		if (!ActiveLifecycleOwnershipKey.IsNone() &&
			ActiveLifecycleHostObject.IsValid())
		{
			FString OwnershipError;
			if (!Host->ReleaseGameplayLifecycle(
					this,
					ActiveLifecycleHostObject.Get(),
					ActiveLifecycleOwnershipKey,
					EFinareRuntimeOwner::Finare,
					OwnershipError) &&
				StopError.IsEmpty())
			{
				StopError = MoveTemp(OwnershipError);
			}
		}
		FFinareObjectHandleResult ReleaseResult;
		if (ManagedTargetHandle != 0 && ManagedTargetHandle != ManagedHostHandle)
		{
			Host->ReleaseObject({ManagedTargetHandle}, ReleaseResult);
			if (!ReleaseResult.IsSuccess() && StopError.IsEmpty())
			{
				StopError = ReleaseResult.Message;
			}
		}
		if (ManagedHostHandle != 0)
		{
			Host->ReleaseObject({ManagedHostHandle}, ReleaseResult);
			if (!ReleaseResult.IsSuccess() && StopError.IsEmpty() &&
				!(bCollectedObjectReceiver && ReleaseResult.Error == EFinareObjectHandleError::StaleHandle))
			{
				StopError = ReleaseResult.Message;
			}
		}
	}
	PreparedScriptReload.Reset();
	ManagedScriptInstanceId = 0;
	ManagedHostHandle = 0;
	ManagedTargetHandle = 0;
	ActiveLifecycleOwnershipKey = NAME_None;
	ActiveLifecycleHostObject.Reset();
	bScriptRunning = false;
	bReloadRequested = false;
	bDebugPausedAtFrameBoundary = false;
	bDebugStepFrameRequested = false;
	bSemanticDebugEnabled = false;
	bSemanticDebugTickActive = false;
	bSemanticDebugPaused = false;
	bGameplayProfilerEnabled = false;
	SemanticDebugStateJson.Reset();
	ActiveScriptAsset = nullptr;
	ActiveScriptAssetPath.Reset();
	ActiveDeclarationAssetPath.Reset();
	ActiveResolvedAssemblyPath.Reset();
	ActiveResolvedTypeName.Reset();
	const bool bDestroyWorldOwnedObjectExecutionHost =
		bWorldOwnedObjectExecutionHost;
	bWorldOwnedObjectExecutionHost = false;
	SetComponentTickEnabled(false);
	if (bDestroyWorldOwnedObjectExecutionHost)
	{
		if (Host != nullptr)
		{
			Host->ReleaseManagedObjectExecutionHost(this);
		}
		if (IsRegistered())
		{
			DestroyComponent();
		}
	}
	if (!StopError.IsEmpty())
	{
		SetScriptFailure(MoveTemp(StopError));
	}
}

bool UFinareComponent::ReloadScript()
{
	return ReloadScriptWithTransaction(FString());
}

bool UFinareComponent::InvokeManagedScriptFunctionV2(
	const FString& FunctionName,
	FFinareNativeCallFrameV3& Frame,
	FString& OutError)
{
	check(IsInGameThread());
	if (!bScriptRunning || ManagedScriptInstanceId == 0)
	{
		OutError = TEXT("The Finare component has no running managed Script Class instance.");
		return false;
	}
	UWorld* World = GetWorld();
	UFinareWorldSubsystem* Host = World != nullptr
		                              ? World->GetSubsystem<UFinareWorldSubsystem>()
		                              : nullptr;
	if (Host == nullptr)
	{
		OutError = TEXT("The Finare managed World host is unavailable.");
		return false;
	}
	return Host->InvokeManagedScriptFunctionV2(
		ManagedScriptInstanceId,
		FString(),
		FString(),
		FunctionName,
		Frame,
		OutError);
}

