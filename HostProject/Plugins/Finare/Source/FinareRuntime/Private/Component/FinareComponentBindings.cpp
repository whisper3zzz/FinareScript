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

bool UFinareComponent::SetNativeReceiver(UObject* Receiver, FString& OutError)
{
	check(IsInGameThread());
	OutError.Reset();
	if (Receiver != nullptr && !IsValid(Receiver))
	{
		OutError = TEXT("A Finare native receiver must be a valid UObject.");
		return false;
	}
	if (Receiver != nullptr && GetWorld() != nullptr &&
		UE::Finare::WorldContext::Resolve(Receiver) !=
			UE::Finare::WorldContext::Resolve(this))
	{
		OutError = TEXT("A Finare native receiver must belong to the component's World.");
		return false;
	}
	if (Receiver == this)
	{
		Receiver = nullptr;
	}

	UObject* PreviousReceiver = GetNativeReceiver();
	const bool bPreviousExplicit = bNativeReceiverExplicit;
	if ((Receiver == nullptr && !bPreviousExplicit) ||
		(Receiver != nullptr && bPreviousExplicit && PreviousReceiver == Receiver))
	{
		return true;
	}

	UFinareWorldSubsystem* Host = GetWorld() != nullptr
		                               ? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
		                               : nullptr;
	if (IsRegistered() && Host != nullptr && PreviousReceiver != nullptr)
	{
		Host->UnregisterManagedReceiver(PreviousReceiver, this);
	}

	NativeReceiver = Receiver;
	bNativeReceiverExplicit = Receiver != nullptr;
	if (IsRegistered() && Host != nullptr && Receiver != nullptr &&
		Host->IsNativeRuntimeReady())
	{
		if (!Host->RegisterManagedReceiver(Receiver, this, OutError))
		{
			NativeReceiver = PreviousReceiver == this ? nullptr : PreviousReceiver;
			bNativeReceiverExplicit = bPreviousExplicit;
			if (PreviousReceiver != nullptr && Host->IsNativeRuntimeReady())
			{
				FString RestoreError;
				Host->RegisterManagedReceiver(PreviousReceiver, this, RestoreError);
			}
			return false;
		}
	}
	return true;
}

UFinareComponent* UFinareComponent::CreateExecutionHost(
	UObject* Receiver,
	UFinareAsset* InScriptAsset,
	FString& OutError)
{
	check(IsInGameThread());
	OutError.Reset();
	if (!IsValid(Receiver) || Receiver->IsTemplate() || InScriptAsset == nullptr)
	{
		OutError = TEXT("A managed execution host requires a non-template receiver and Script Asset.");
		return nullptr;
	}

	UWorld* World = UE::Finare::WorldContext::Resolve(Receiver);
	if (World == nullptr || !World->IsGameWorld())
	{
		OutError = FString::Printf(
			TEXT("Native receiver '%s' has no runtime World for its managed execution host."),
			*GetPathNameSafe(Receiver));
		return nullptr;
	}

	const bool bObjectScript =
		InScriptAsset->ScriptClassKind == EFinareClassKind::Object;
	if (bObjectScript &&
		(Cast<AActor>(Receiver) != nullptr ||
		 Cast<UActorComponent>(Receiver) != nullptr ||
		 Cast<UBlueprintFunctionLibrary>(Receiver) != nullptr ||
		 Cast<UClass>(Receiver) != nullptr))
	{
		OutError = FString::Printf(
			TEXT("Object Script Asset '%s' cannot host Actor, ActorComponent, class, or FunctionLibrary receiver '%s'."),
			*GetPathNameSafe(InScriptAsset),
			*Receiver->GetPathName());
		return nullptr;
	}

	AActor* Owner = Cast<AActor>(Receiver);
	if (Owner == nullptr)
	{
		if (UActorComponent* ReceiverComponent = Cast<UActorComponent>(Receiver))
		{
			Owner = ReceiverComponent->GetOwner();
			if (Owner == nullptr)
			{
				// During component instancing UE may assign the Actor owner just
				// after PostInitInstance; the Actor remains the stable Outer.
				Owner = Cast<AActor>(ReceiverComponent->GetOuter());
			}
		}
	}
	if (!bObjectScript &&
		(Owner == nullptr || Owner->IsTemplate() || Owner->GetWorld() != World))
	{
		OutError = FString::Printf(
			TEXT("Native receiver '%s' has no runtime Actor owner for its managed execution host."),
			*GetPathNameSafe(Receiver));
		return nullptr;
	}

	UFinareWorldSubsystem* WorldHost = World->GetSubsystem<UFinareWorldSubsystem>();
	if (WorldHost == nullptr || !WorldHost->IsNativeRuntimeReady())
	{
		OutError = TEXT("The Finare managed World host is unavailable for an execution host.");
		return nullptr;
	}

	if (bObjectScript)
	{
		if (UFinareComponent* Existing = WorldHost->FindManagedObjectExecutionHost(
				Receiver,
				InScriptAsset))
		{
			return Existing;
		}
		if (UFinareComponent* Conflicting = WorldHost->FindManagedObjectExecutionHost(
				Receiver,
				nullptr))
		{
			OutError = FString::Printf(
				TEXT("Native receiver '%s' is already bound to Script Asset '%s'."),
				*Receiver->GetPathName(),
				*GetPathNameSafe(Conflicting->ScriptAsset.Get()));
			return nullptr;
		}
	}
	else
	{
		TArray<UFinareComponent*> ExistingHosts;
		Owner->GetComponents<UFinareComponent>(ExistingHosts);
		for (UFinareComponent* Existing : ExistingHosts)
		{
			if (Existing == nullptr || Existing->GetNativeReceiver() != Receiver)
			{
				continue;
			}
			if (Existing->ScriptAsset.Get() != InScriptAsset)
			{
				OutError = FString::Printf(
					TEXT("Native receiver '%s' is already bound to Script Asset '%s'."),
					*Receiver->GetPathName(),
					*GetPathNameSafe(Existing->ScriptAsset.Get()));
				return nullptr;
			}
			return Existing;
		}
	}

	const FName HostName = MakeUniqueObjectName(
		Owner != nullptr ? static_cast<UObject*>(Owner) : static_cast<UObject*>(World),
		UFinareComponent::StaticClass(),
		TEXT("FinareExecutionHost"));
	UFinareComponent* ExecutionHost = NewObject<UFinareComponent>(
		Owner != nullptr ? static_cast<UObject*>(Owner) : static_cast<UObject*>(World),
		HostName,
		RF_Transient);
	if (ExecutionHost == nullptr)
	{
		OutError = FString::Printf(
			TEXT("Could not create a managed execution host for native receiver '%s'."),
			*Receiver->GetPathName());
		return nullptr;
	}
	ExecutionHost->ScriptAsset = InScriptAsset;
	ExecutionHost->ScriptAssetPath = InScriptAsset->GetPathName();
	// The real native receiver owns the UE lifecycle.  This sidecar only owns
	// the managed generation and is driven by generated receiver thunks.
	ExecutionHost->bStartAutomatically = false;
	ExecutionHost->bTickAutomatically = false;
	ExecutionHost->bWorldOwnedObjectExecutionHost = bObjectScript;
	if (!ExecutionHost->SetNativeReceiver(Receiver, OutError))
	{
		ExecutionHost->MarkAsGarbage();
		return nullptr;
	}
	ExecutionHost->CreationMethod = EComponentCreationMethod::Instance;
	if (Owner != nullptr)
	{
		Owner->AddInstanceComponent(ExecutionHost);
	}
	ExecutionHost->RegisterComponentWithWorld(World);
	if (!ExecutionHost->IsRegistered())
	{
		OutError = FString::Printf(
			TEXT("Could not register the managed execution host for native receiver '%s'."),
			*Receiver->GetPathName());
		if (Owner != nullptr)
		{
			Owner->RemoveInstanceComponent(ExecutionHost);
		}
		ExecutionHost->MarkAsGarbage();
		return nullptr;
	}
	if (bObjectScript)
	{
		WorldHost->RetainManagedObjectExecutionHost(ExecutionHost);
	}
	return ExecutionHost;
}

UObject* UFinareComponent::GetScriptTarget()
{
	if (AActor* Owner = GetOwner())
	{
		return Owner;
	}
	if (bNativeReceiverExplicit && NativeReceiver.IsValid())
	{
		return NativeReceiver.Get();
	}
	return this;
}

const UFinareBlueprintGeneratedClass*
UFinareComponent::GetActiveManagedGeneratedClass() const
{
	if (!bScriptRunning)
	{
		return nullptr;
	}
	const UFinareBlueprintGeneratedClass* GeneratedClass =
		UE::Finare::Component::Private::GetExactGeneratedClassForAsset(
			ActiveScriptAsset);
	if (GeneratedClass == nullptr)
	{
		return nullptr;
	}
	UObject* Receiver = GetParentInvocationReceiver();
	return Receiver != nullptr && Receiver->IsA(GeneratedClass)
		       ? GeneratedClass
		       : nullptr;
}

UObject* UFinareComponent::GetParentInvocationReceiver() const
{
	if (!bScriptRunning)
	{
		return nullptr;
	}
	if (ActiveScriptAsset != nullptr &&
		ActiveScriptAsset->ScriptClassKind == EFinareClassKind::ActorComponent)
	{
		return GetNativeReceiver();
	}
	return const_cast<UFinareComponent*>(this)->GetScriptTarget();
}

bool UFinareComponent::OwnsActiveManagedOverride(
	const UFinareBlueprintGeneratedClass* GeneratedClass) const
{
	return GeneratedClass != nullptr &&
		GetActiveManagedGeneratedClass() == GeneratedClass;
}

bool UFinareComponent::OwnsConfiguredManagedOverride(
	const UFinareBlueprintGeneratedClass* GeneratedClass) const
{
	if (bScriptRunning || GeneratedClass == nullptr)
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
	const UFinareBlueprintGeneratedClass* ConfiguredClass =
		UE::Finare::Component::Private::GetExactGeneratedClassForAsset(ConfiguredAsset);
	if (ConfiguredClass != GeneratedClass)
	{
		return false;
	}

	const UObject* Receiver =
		ConfiguredAsset->ScriptClassKind == EFinareClassKind::ActorComponent
			? GetNativeReceiver()
			: GetOwner() != nullptr
			? static_cast<const UObject*>(GetOwner())
			: static_cast<const UObject*>(this);
	return Receiver != nullptr && Receiver->IsA(GeneratedClass);
}

bool UFinareComponent::BindManagedInputActions(FString& OutError)
{
	check(IsInGameThread());
	OutError.Reset();
	if (!ManagedInputBindingHandles.IsEmpty() ||
		ManagedEnhancedInputComponent.IsValid())
	{
		OutError = TEXT("Managed Enhanced Input bindings are already active.");
		return false;
	}

	const UFinareBlueprintGeneratedClass* GeneratedClass =
		GetActiveManagedGeneratedClass();
	if (GeneratedClass == nullptr ||
		GeneratedClass->ManagedInputActionBindings.IsEmpty())
	{
		return true;
	}

	struct FResolvedInputBinding
	{
		const FFinareManagedInputActionBinding* Declaration = nullptr;
		UInputAction* Action = nullptr;
	};
	TArray<FResolvedInputBinding> ResolvedBindings;
	ResolvedBindings.Reserve(GeneratedClass->ManagedInputActionBindings.Num());
	for (const FFinareManagedInputActionBinding& Declaration :
	     GeneratedClass->ManagedInputActionBindings)
	{
		UInputAction* Action = LoadObject<UInputAction>(
			nullptr,
			*Declaration.ActionPath);
		if (Action == nullptr)
		{
			UClass* ActionClass = LoadObject<UClass>(
				nullptr,
				*Declaration.ActionPath);
			if (ActionClass != nullptr &&
				ActionClass->IsChildOf(UInputAction::StaticClass()))
			{
				Action = ActionClass->GetDefaultObject<UInputAction>();
			}
		}
		const ETriggerEvent TriggerEvent =
			UE::Finare::Component::Private::ToEnhancedInputTriggerEvent(
				Declaration.TriggerEvent);
		if (Action == nullptr || TriggerEvent == ETriggerEvent::None)
		{
			OutError = FString::Printf(
				TEXT("Managed input handler '%s' cannot resolve action '%s' or its trigger event."),
				*Declaration.ManagedName.ToString(),
				*Declaration.ActionPath);
			return false;
		}
		if (!UE::Finare::Component::Private::InputValueTypeMatches(
			Declaration.ValueType,
			Action->ValueType))
		{
			OutError = FString::Printf(
				TEXT("Managed input handler '%s' value contract does not match action '%s'."),
				*Declaration.ManagedName.ToString(),
				*Declaration.ActionPath);
			return false;
		}
		FResolvedInputBinding& Resolved =
			ResolvedBindings.AddDefaulted_GetRef();
		Resolved.Declaration = &Declaration;
		Resolved.Action = Action;
	}

	AActor* Owner = GetOwner();
	if (Owner == nullptr)
	{
		OutError = TEXT("Managed Enhanced Input bindings require an owning Actor.");
		return false;
	}
	bManagedCreatedInputComponent = Owner->InputComponent == nullptr;
	if (bManagedCreatedInputComponent)
	{
		Owner->CreateInputComponent(UEnhancedInputComponent::StaticClass());
	}
	UEnhancedInputComponent* EnhancedInput =
		Cast<UEnhancedInputComponent>(Owner->InputComponent);
	if (EnhancedInput == nullptr)
	{
		bManagedCreatedInputComponent = false;
		OutError = FString::Printf(
			TEXT("Actor '%s' uses input component '%s'; managed input bindings require UEnhancedInputComponent."),
			*Owner->GetPathName(),
			*GetPathNameSafe(Owner->InputComponent));
		return false;
	}

	ManagedEnhancedInputComponent = EnhancedInput;
	if (bManagedCreatedInputComponent)
	{
		if (UWorld* World = GetWorld())
		{
			if (APlayerController* PlayerController =
				World->GetFirstPlayerController())
			{
				Owner->EnableInput(PlayerController);
				ManagedInputPlayerController = PlayerController;
			}
		}
	}

	ManagedInputActions.Reserve(ResolvedBindings.Num());
	ManagedInputBindingHandles.Reserve(ResolvedBindings.Num());
	for (const FResolvedInputBinding& Resolved : ResolvedBindings)
	{
		const FFinareManagedInputActionBinding& Declaration =
			*Resolved.Declaration;
		FEnhancedInputActionEventBinding& RuntimeBinding =
			EnhancedInput->BindAction(
				Resolved.Action,
				UE::Finare::Component::Private::ToEnhancedInputTriggerEvent(
					Declaration.TriggerEvent),
				this,
				&UFinareComponent::HandleManagedInputAction,
				Declaration.ManagedName,
				Declaration.ValueType);
		RuntimeBinding.SetShouldConsume(Declaration.bConsumeInput);
		ManagedInputBindingHandles.Add(RuntimeBinding.GetHandle());
		ManagedInputActions.Add(Resolved.Action);
	}
	return true;
}

void UFinareComponent::UnbindManagedInputActions()
{
	check(IsInGameThread());
	UEnhancedInputComponent* EnhancedInput =
		ManagedEnhancedInputComponent.Get();
	if (EnhancedInput != nullptr)
	{
		for (const uint32 Handle : ManagedInputBindingHandles)
		{
			EnhancedInput->RemoveBindingByHandle(Handle);
		}
	}
	ManagedInputBindingHandles.Reset();
	ManagedInputActions.Reset();

	if (bManagedCreatedInputComponent && EnhancedInput != nullptr)
	{
		if (AActor* Owner = GetOwner())
		{
			if (Owner->InputComponent == EnhancedInput)
			{
				Owner->DisableInput(ManagedInputPlayerController.Get());
				Owner->InputComponent = nullptr;
			}
		}
		EnhancedInput->DestroyComponent();
	}
	bManagedCreatedInputComponent = false;
	ManagedEnhancedInputComponent.Reset();
	ManagedInputPlayerController.Reset();
}

void UFinareComponent::HandleManagedInputAction(
	const FInputActionInstance& ActionInstance,
	FName ManagedName,
	EFinareManagedInputValueType ValueType)
{
	if (!bScriptRunning || ManagedScriptInstanceId == 0 || ManagedName.IsNone())
	{
		return;
	}

	const FInputActionValue InputValue = ActionInstance.GetValue();
	FFinareNativeValueV3 Argument;
	switch (ValueType)
	{
	case EFinareManagedInputValueType::Boolean:
		Argument.Kind = EFinareNativeValueKindV3::Boolean;
		Argument.Payload0 = InputValue.Get<bool>() ? 1 : 0;
		break;
	case EFinareManagedInputValueType::Axis1D:
		Argument.Kind = EFinareNativeValueKindV3::Float32;
		UE::Finare::Component::Private::StoreFloat32(
			InputValue.Get<float>(),
			Argument.Payload0);
		break;
	case EFinareManagedInputValueType::Axis2D:
		{
			const FVector2D Axis = InputValue.Get<FVector2D>();
			Argument.Kind = EFinareNativeValueKindV3::Vector3;
			UE::Finare::Component::Private::StoreFloat64(
				Axis.X,
				Argument.Payload0);
			UE::Finare::Component::Private::StoreFloat64(
				Axis.Y,
				Argument.Payload1);
			UE::Finare::Component::Private::StoreFloat64(
				0.0,
				Argument.Payload2);
			break;
		}
	case EFinareManagedInputValueType::Axis3D:
		{
			const FVector Axis = InputValue.Get<FVector>();
			Argument.Kind = EFinareNativeValueKindV3::Vector3;
			UE::Finare::Component::Private::StoreFloat64(
				Axis.X,
				Argument.Payload0);
			UE::Finare::Component::Private::StoreFloat64(
				Axis.Y,
				Argument.Payload1);
			UE::Finare::Component::Private::StoreFloat64(
				Axis.Z,
				Argument.Payload2);
			break;
		}
	default:
		SetScriptFailure(FString::Printf(
			TEXT("Managed input handler '%s' has an unsupported value contract."),
			*ManagedName.ToString()));
		bStopRequestedByInputFailure = true;
		SetComponentTickEnabled(true);
		return;
	}

	uint8 Arena[512] = {};
	FFinareNativeCallFrameV3 Frame;
	Frame.Arguments = &Argument;
	Frame.ArgumentCount = 1;
	Frame.ByteBuffer = Arena;
	Frame.ByteCapacity = UE_ARRAY_COUNT(Arena);
	FString Error;
	if (!InvokeManagedScriptFunctionV2(ManagedName.ToString(), Frame, Error) ||
		Frame.Status != EFinareNativeCallStatusV3::Success ||
		Frame.ResultCount != 0)
	{
		if (Error.IsEmpty())
		{
			Error = FString::Printf(
				TEXT("Managed input handler '%s' failed ABI v2 dispatch (status=%u, results=%u)."),
				*ManagedName.ToString(),
				static_cast<uint32>(Frame.Status),
				Frame.ResultCount);
		}
		SetScriptFailure(MoveTemp(Error));
		bStopRequestedByInputFailure = true;
		SetComponentTickEnabled(true);
	}
}

void UFinareComponent::BindManagedActorEvents()
{
	AActor* Owner = GetOwner();
	if (bActorEventsBound || Owner == nullptr)
	{
		return;
	}
	Owner->OnActorBeginOverlap.AddUniqueDynamic(
		this,
		&UFinareComponent::HandleActorBeginOverlap);
	Owner->OnActorEndOverlap.AddUniqueDynamic(
		this,
		&UFinareComponent::HandleActorEndOverlap);
	bActorEventsBound = true;
}

void UFinareComponent::UnbindManagedActorEvents()
{
	AActor* Owner = GetOwner();
	if (!bActorEventsBound)
	{
		return;
	}
	if (Owner != nullptr)
	{
		Owner->OnActorBeginOverlap.RemoveDynamic(
			this,
			&UFinareComponent::HandleActorBeginOverlap);
		Owner->OnActorEndOverlap.RemoveDynamic(
			this,
			&UFinareComponent::HandleActorEndOverlap);
	}
	bActorEventsBound = false;
}

void UFinareComponent::HandleActorBeginOverlap(
	AActor* OverlappedActor,
	AActor* OtherActor)
{
	if (OverlappedActor == GetOwner())
	{
		DispatchManagedActorEvent(
			UE::Finare::Component::Private::ActorBeginOverlapEvent,
			OtherActor);
	}
}

void UFinareComponent::HandleActorEndOverlap(
	AActor* OverlappedActor,
	AActor* OtherActor)
{
	if (OverlappedActor == GetOwner())
	{
		DispatchManagedActorEvent(
			UE::Finare::Component::Private::ActorEndOverlapEvent,
			OtherActor);
	}
}

void UFinareComponent::DispatchManagedActorEvent(
	int32 EventKind,
	AActor* OtherActor)
{
	if (!bScriptRunning || ManagedScriptInstanceId == 0 ||
		ManagedTargetHandle == 0 || OtherActor == nullptr)
	{
		return;
	}
	UFinareWorldSubsystem* Host =
		GetWorld() != nullptr
			? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
			: nullptr;
	if (Host == nullptr || !Host->IsManagedWorldReady())
	{
		SetScriptFailure(TEXT("The Finare World host is unavailable during event dispatch."));
		return;
	}

	FFinareObjectHandleResult HandleResult;
	const FFinareObjectHandle Argument =
		Host->RegisterObject(OtherActor, HandleResult);
	if (!HandleResult.IsSuccess())
	{
		SetScriptFailure(HandleResult.Message);
		return;
	}

	FString Error;
	Host->DispatchManagedEvent(
		ManagedScriptInstanceId,
		EventKind,
		{ManagedTargetHandle},
		Argument,
		Error);
	FFinareObjectHandleResult ReleaseResult;
	Host->ReleaseObject(Argument, ReleaseResult);
	if (!Error.IsEmpty())
	{
		SetScriptFailure(MoveTemp(Error));
	}
	else if (!ReleaseResult.IsSuccess())
	{
		SetScriptFailure(MoveTemp(ReleaseResult.Message));
	}
}

int32 UFinareComponent::Add(int32 Left, int32 Right) const
{
	return Left + Right;
}

FVector UFinareComponent::AddBenchmarkVector(
	FVector Left,
	FVector Right) const
{
	return Left + Right;
}

TArray<int32> UFinareComponent::EchoBenchmarkArray(
	const TArray<int32>& Values) const
{
	return Values;
}

TMap<int32, int32> UFinareComponent::EchoBenchmarkMap(
	const TMap<int32, int32>& Values) const
{
	return Values;
}

void UFinareComponent::ResetBenchmarkActorState()
{
	BenchmarkActorLocation = FVector::ZeroVector;
	BenchmarkActorRotation = FRotator::ZeroRotator;
	if (AActor* Owner = GetOwner())
	{
		Owner->SetActorLocationAndRotation(
			BenchmarkActorLocation,
			BenchmarkActorRotation,
			false,
			nullptr,
			ETeleportType::TeleportPhysics);
	}
}

FVector UFinareComponent::ApplyBenchmarkActorInput(
	float MoveForward,
	float MoveRight,
	float LookHorizontal,
	float LookVertical)
{
	BenchmarkActorLocation.X += static_cast<double>(MoveForward);
	BenchmarkActorLocation.Y += static_cast<double>(MoveRight);
	BenchmarkActorRotation.Yaw += static_cast<double>(LookHorizontal);
	BenchmarkActorRotation.Pitch += static_cast<double>(LookVertical);
	if (AActor* Owner = GetOwner())
	{
		Owner->SetActorLocationAndRotation(
			BenchmarkActorLocation,
			BenchmarkActorRotation,
			false,
			nullptr,
			ETeleportType::TeleportPhysics);
	}
	return FVector(
		BenchmarkActorLocation.X,
		BenchmarkActorLocation.Y,
		BenchmarkActorRotation.Yaw);
}

void UFinareComponent::BroadcastManagedSignal(int32 Value, UObject* Context)
{
	OnManagedSignal.Broadcast(Value, Context);
}

void UFinareComponent::BroadcastBenchmarkSignal(
	int32 Value,
	float Weight,
	bool bEnabled,
	UObject* Context)
{
	OnBenchmarkSignal.Broadcast(Value, Weight, bEnabled, Context);
}

bool UFinareComponent::ConsumeReloadRequest()
{
	const bool bWasRequested = bReloadRequested;
	bReloadRequested = false;
	return bWasRequested;
}

bool UFinareComponent::ResolveScriptConfiguration(
	FString& OutAssemblyPath,
	FString& OutTypeName,
	UFinareAsset*& OutAsset,
	FString& OutError,
	bool bValidateTarget) const
{
	OutAsset = ScriptAsset.Get();
	if (OutAsset == nullptr && !ScriptAssetPath.IsEmpty())
	{
		const FSoftObjectPath AssetReference(ScriptAssetPath);
		if (!AssetReference.IsValid())
		{
			OutError = FString::Printf(
				TEXT("ScriptAssetPath '%s' is not a valid Unreal asset path."),
				*ScriptAssetPath);
			return false;
		}

		UObject* LoadedObject = AssetReference.ResolveObject();
		if (LoadedObject == nullptr)
		{
			LoadedObject = AssetReference.TryLoad();
		}
		OutAsset = Cast<UFinareAsset>(LoadedObject);
		if (OutAsset == nullptr)
		{
			OutError = FString::Printf(
				TEXT("ScriptAssetPath '%s' did not resolve to a Finare Asset."),
				*ScriptAssetPath);
			return false;
		}
	}

	FString ConfiguredAssemblyPath;
	if (OutAsset != nullptr)
	{
		if (!OutAsset->ResolveConfiguration(
			UE::Finare::Component::Private::ShouldPreferCompiledChunks(),
			ConfiguredAssemblyPath,
			OutTypeName,
			OutError))
		{
			return false;
		}
		if (bValidateTarget)
		{
			const UObject* Target = GetOwner() != nullptr
					                        ? static_cast<const UObject*>(GetOwner())
					                        : bNativeReceiverExplicit && NativeReceiver.IsValid()
					                        ? static_cast<const UObject*>(NativeReceiver.Get())
					                        : static_cast<const UObject*>(this);
			if (!OutAsset->ValidateTarget(Target, OutError))
			{
				return false;
			}
		}
	}
	else
	{
		ConfiguredAssemblyPath = ScriptAssemblyPath;
		OutTypeName = ScriptTypeName;
		ConfiguredAssemblyPath.TrimStartAndEndInline();
		OutTypeName.TrimStartAndEndInline();
		if (ConfiguredAssemblyPath.IsEmpty() || OutTypeName.IsEmpty())
		{
			OutError = TEXT(
				"Assign ScriptAsset, set ScriptAssetPath, or configure both legacy "
				"ScriptAssemblyPath and ScriptTypeName.");
			return false;
		}
	}

	OutAssemblyPath = ResolveConfiguredPath(ConfiguredAssemblyPath);
	if (const UObject* Receiver = GetNativeReceiver())
	{
		for (const UClass* Class = Receiver->GetClass(); Class; Class = Class->GetSuperClass())
		{
			const auto* Managed = Cast<UFinareBlueprintGeneratedClass>(Class);
			if (Managed && Managed->bHasManagedConstruction)
			{
				if (!Managed->ValidateManagedConstruction(OutAssemblyPath, OutError)) return false;
				break;
			}
		}
	}
	OutError.Reset();
	return true;
}

bool UFinareComponent::HasConfiguredManagedLifecycleOverride(
	FName FunctionName) const
{
	FString ResolvedAssemblyPath;
	FString ResolvedTypeName;
	UFinareAsset* ResolvedAsset = nullptr;
	FString Error;
	if (!ResolveScriptConfiguration(
		ResolvedAssemblyPath,
		ResolvedTypeName,
		ResolvedAsset,
		Error))
	{
		return false;
	}
	return UE::Finare::Component::Private::HasDirectActorComponentLifecycleOverride(
		ResolvedAsset,
		GetNativeReceiver(),
		FunctionName);
}

bool UFinareComponent::HasActiveManagedLifecycleOverride(
	FName FunctionName) const
{
	return UE::Finare::Component::Private::HasDirectActorComponentLifecycleOverride(
		ActiveScriptAsset,
		GetNativeReceiver(),
		FunctionName);
}

bool UFinareComponent::BuildScriptState(
	const UFinareAsset* ResolvedAsset,
	const FInstancedPropertyBag& ExistingState,
	TConstArrayView<FGuid> ExistingOverrideIds,
	FInstancedPropertyBag& OutState,
	TArray<FGuid>& OutOverrideIds,
	FFinareStateMigrationReport& OutMigration,
	FString& OutDeclarationAssetPath,
	FString& OutError) const
{
	OutDeclarationAssetPath.Reset();
	OutOverrideIds.Reset();
	OutMigration = {};
	if (ResolvedAsset == nullptr)
	{
		OutState.Reset();
		OutMigration.DroppedOverrideCount = ExistingOverrideIds.Num();
		OutError.Reset();
		return true;
	}

	FString DeclarationPath;
	FString RequestedAssetPath;
	ResolvedAsset->ResolveDeclarationConfiguration(
		DeclarationPath,
		RequestedAssetPath);
	const FString CompiledChunkPath = ResolvedAsset->ResolveCompiledChunkPath();
	if (UE::Finare::Component::Private::ShouldPreferCompiledChunks() &&
		!CompiledChunkPath.IsEmpty())
	{
		const bool bMaterialized = FFinareDeclarationMaterializer::MaterializeChunkFileWithOverrides(
			ResolveConfiguredPath(CompiledChunkPath),
			RequestedAssetPath,
			ExistingState,
			ExistingOverrideIds,
			OutState,
			OutOverrideIds,
			OutMigration,
			OutDeclarationAssetPath,
			OutError);
		if (!bMaterialized || !ResolvedAsset->ValidateDeclarationIdentity(
			OutMigration.AssetId,
			OutMigration.AssetQualifiedName,
			OutError))
		{
			return false;
		}
		return ResolvedAsset->ValidateDeclarationClassBinding(
			OutMigration.ClassBinding,
			OutError);
	}
	if (DeclarationPath.IsEmpty())
	{
		if (ResolvedAsset->ScriptClassId.IsValid())
		{
			OutError = TEXT("A persistent Finare Class requires declaration identity data.");
			return false;
		}
		OutState.Reset();
		OutMigration.DroppedOverrideCount = ExistingOverrideIds.Num();
		OutError.Reset();
		return true;
	}

	const bool bMaterialized = FFinareDeclarationMaterializer::MaterializeFileWithOverrides(
		ResolveConfiguredPath(DeclarationPath),
		RequestedAssetPath,
		ExistingState,
		ExistingOverrideIds,
		OutState,
		OutOverrideIds,
		OutMigration,
		OutDeclarationAssetPath,
		OutError);
	if (!bMaterialized || !ResolvedAsset->ValidateDeclarationIdentity(
		OutMigration.AssetId,
		OutMigration.AssetQualifiedName,
		OutError))
	{
		return false;
	}
	return ResolvedAsset->ValidateDeclarationClassBinding(
		OutMigration.ClassBinding,
		OutError);
}

TArray<FGuid> UFinareComponent::GetEffectiveScriptStateOverrideIds() const
{
	if (bScriptStateOverrideBaselineInitialized)
	{
		return ScriptStateOverrideIds;
	}

	// Components saved before explicit override tracking contained only one bag.
	// Preserve every compatible legacy value once, then establish the new baseline.
	TArray<FGuid> LegacyOverrideIds;
	if (const UPropertyBag* BagStruct = ScriptState.GetPropertyBagStruct())
	{
		LegacyOverrideIds.Reserve(BagStruct->GetPropertyDescs().Num());
		for (const FPropertyBagPropertyDesc& Desc : BagStruct->GetPropertyDescs())
		{
			LegacyOverrideIds.Add(Desc.ID);
		}
	}
	return LegacyOverrideIds;
}

void UFinareComponent::MarkScriptStateOverridden(const FGuid& PropertyId)
{
	if (!PropertyId.IsValid())
	{
		return;
	}

	if (!bScriptStateOverrideBaselineInitialized)
	{
		ScriptStateOverrideIds = GetEffectiveScriptStateOverrideIds();
		bScriptStateOverrideBaselineInitialized = true;
	}
	ScriptStateOverrideIds.AddUnique(PropertyId);
	MaterializedStateOverrideCount = ScriptStateOverrideIds.Num();
}

void UFinareComponent::ApplyStateMigrationDiagnostics(
	const FFinareStateMigrationReport& Migration)
{
	MaterializedStateCount = ScriptState.GetNumPropertiesInBag();
	MaterializedStateOverrideCount = ScriptStateOverrideIds.Num();
	LastStateMigration = FString::Printf(
		TEXT("Declared=%d PreservedOverrides=%d Defaults=%d DroppedOverrides=%d"),
		Migration.DeclaredStateCount,
		Migration.PreservedOverrideCount,
		Migration.DefaultedStateCount,
		Migration.DroppedOverrideCount);
}

FString UFinareComponent::ResolveConfiguredPath(
	const FString& ConfiguredPath) const
{
	FString Result = ConfiguredPath;
	const FString ProjectDir =
		UE::Finare::Component::Private::GetAbsoluteProjectDir();
	const TSharedPtr<IPlugin> Plugin =
		IPluginManager::Get().FindPlugin(TEXT("Finare"));
	if (Plugin.IsValid())
	{
		const FString PluginBaseDir =
			FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir());
		Result.ReplaceInline(
			TEXT("{PluginDir}"),
			*PluginBaseDir,
			ESearchCase::IgnoreCase);
	}
	Result.ReplaceInline(
		TEXT("{ProjectDir}"),
		*ProjectDir,
		ESearchCase::IgnoreCase);
	if (FPaths::IsRelative(Result))
	{
		Result = FPaths::Combine(ProjectDir, Result);
	}
	Result = FPaths::ConvertRelativePathToFull(Result);
	FPaths::NormalizeFilename(Result);
	return Result;
}

void UFinareComponent::SetScriptFailure(FString Error)
{
	FFinareRuntimeDiagnostic Diagnostic;
	FString ParseError;
	if (FFinareRuntimeDiagnostic::TryParseBoundaryError(
		Error,
		Diagnostic,
		ParseError))
	{
		LastRuntimeDiagnostic = MoveTemp(Diagnostic);
		LastScriptError = LastRuntimeDiagnostic.ToDisplayString();
		FFinareRuntimeBreadcrumbs::RecordDiagnostic(LastRuntimeDiagnostic);
	}
	else
	{
		LastScriptError = MoveTemp(Error);
		UFinareWorldSubsystem* Host =
			GetWorld() != nullptr
				? GetWorld()->GetSubsystem<UFinareWorldSubsystem>()
				: nullptr;
		FFinareRuntimeBreadcrumbs::RecordFailure(
			TEXT("ComponentBoundary"),
			LastScriptError,
			Host != nullptr ? Host->GetWorldHostId() : 0,
			ManagedScriptInstanceId,
			FCString::Atoi(*ActiveGeneration));
	}
	UE_LOG(LogTemp, Error, TEXT("Finare component: %s"), *LastScriptError);
}
