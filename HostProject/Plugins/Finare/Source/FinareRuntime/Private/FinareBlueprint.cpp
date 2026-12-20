#include "FinareBlueprint.h"
#include "Blueprint/FinareBlueprintInternal.h"
#include "Engine/Engine.h"
#include "GameFramework/Actor.h"
#include "FinareAsset.h"
#include "FinareComponent.h"
#include "FinareNativeTransport.h"
#include "FinarePropertyValueCodec.h"
#include "FinareWorldSubsystem.h"
#include "FinareWorldContext.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(FinareBlueprint)

namespace UE::Finare::Blueprint::Private
{
	const FName WorldContextObjectName(TEXT("WorldContextObject"));
	const FName KismetWorldContextName(TEXT("__WorldContext"));
	bool IsManagedLifecycleName(
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		const FString& ManagedName)
	{
		if (GeneratedClass == nullptr)
		{
			return false;
		}
		for (const TPair<EFinareManagedLifecycleHookKind, FFinareManagedLifecycleBinding>& Pair :
			 GeneratedClass->ManagedLifecycleBindings)
		{
			if (Pair.Value.ManagedName.ToString().Equals(
					ManagedName,
					ESearchCase::CaseSensitive))
			{
				return true;
			}
		}
		return false;
	}

	bool IsNativeLifecycleFunction(FName FunctionName)
	{
		return FunctionName == FName(TEXT("ReceiveBeginPlay")) ||
			FunctionName == FName(TEXT("ReceiveTick")) ||
			FunctionName == FName(TEXT("ReceiveEndPlay"));
	}

	bool IsOrdinaryActorComponentClass(
		const UFinareBlueprintGeneratedClass* GeneratedClass)
	{
		const UClass* ParentClass = GeneratedClass != nullptr
			                            ? GeneratedClass->GetSuperClass()
			                            : nullptr;
		return ParentClass != nullptr &&
			ParentClass->IsChildOf(UActorComponent::StaticClass()) &&
			!ParentClass->IsChildOf(UFinareComponent::StaticClass());
	}

	bool IsOrdinaryObjectClass(
		const UFinareBlueprintGeneratedClass* GeneratedClass)
	{
		const UClass* ParentClass = GeneratedClass != nullptr
			                            ? GeneratedClass->GetSuperClass()
			                            : nullptr;
		return ParentClass != nullptr &&
			ParentClass->IsChildOf(UObject::StaticClass()) &&
			!ParentClass->IsChildOf(AActor::StaticClass()) &&
			!ParentClass->IsChildOf(UActorComponent::StaticClass()) &&
			!ParentClass->IsChildOf(UBlueprintFunctionLibrary::StaticClass());
	}

	UFinareComponent* ResolveOrdinaryObject(
		UObject* Context,
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		FString& OutError)
	{
		if (!IsOrdinaryObjectClass(GeneratedClass) ||
			!IsValid(Context) || Context->IsTemplate() ||
			!Context->IsA(GeneratedClass))
		{
			return nullptr;
		}
		UFinareComponent* ExecutionHost = UFinareComponent::CreateExecutionHost(
			Context,
			GeneratedClass->ManagedScriptAsset,
			OutError);
		if (ExecutionHost == nullptr)
		{
			return nullptr;
		}
		if (ExecutionHost->StartScript())
		{
			return ExecutionHost;
		}
		if (OutError.IsEmpty())
		{
			OutError = ExecutionHost->LastScriptError;
		}
		// CreateExecutionHost retains ordinary-object sidecars in the World
		// subsystem before startup.  Failed lazy activation must retire that
		// sidecar so a retry cannot accumulate unreachable hosts.
		ExecutionHost->StopScript();
		return nullptr;
	}

	FName NativeLifecycleFunctionName(EFinareManagedLifecycleHookKind Kind)
	{
		switch (Kind)
		{
		case EFinareManagedLifecycleHookKind::BeginPlay:
			return FName(TEXT("ReceiveBeginPlay"));
		case EFinareManagedLifecycleHookKind::Tick:
			return FName(TEXT("ReceiveTick"));
		case EFinareManagedLifecycleHookKind::EndPlay:
			return FName(TEXT("ReceiveEndPlay"));
		default:
			return NAME_None;
		}
	}

	UFunction* CreateLifecycleFunction(
		UFinareBlueprintGeneratedClass& GeneratedClass,
		FName FunctionName)
	{
		if (UFunction* Existing = GeneratedClass.FindFunctionByName(
				FunctionName,
				EIncludeSuperFlag::ExcludeSuper))
		{
			return Existing;
		}
		const UClass* ParentClass = GeneratedClass.GetSuperClass();
		const UFunction* Signature = ParentClass != nullptr
			                            ? ParentClass->FindFunctionByName(FunctionName)
			                            : nullptr;
		if (Signature == nullptr)
		{
			return nullptr;
		}

		UFunction* Function = NewObject<UFunction>(
			&GeneratedClass,
			FunctionName,
			RF_Public | RF_Transient);
		Function->FunctionFlags = Signature->FunctionFlags | FUNC_Native;
		FField::FLinkedListBuilder PropertyList(&Function->ChildProperties);
		for (TFieldIterator<FProperty> It(
				 Signature,
				 EFieldIteratorFlags::ExcludeSuper);
			 It;
			 ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_Parm))
			{
				continue;
			}
			FProperty* Clone = CastFieldChecked<FProperty>(
				FField::Duplicate(*It, Function, It->GetFName()));
			Clone->Next = nullptr;
			PropertyList.AppendNoTerminate(*Clone);
		}
		Function->StaticLink(true);
		Function->InitializeDerivedMembers();
		GeneratedClass.AddFunctionToFunctionMap(Function, FunctionName);
		return Function->IsSignatureCompatibleWith(Signature) ? Function : nullptr;
	}

	UFinareComponent* ResolveComponent(
		UObject* Context,
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		FString& OutError,
		EManagedComponentResolution& OutResolution)
	{
		OutResolution = EManagedComponentResolution::None;
		if (UFinareComponent* Component = Cast<UFinareComponent>(Context))
		{
			if (Component->OwnsActiveManagedOverride(GeneratedClass))
			{
				OutResolution = EManagedComponentResolution::Unique;
				return Component;
			}
			OutError = TEXT("The managed function context is not owned by its active Script Component.");
			return nullptr;
		}
		if (UFinareWorldSubsystem* Host = ResolveWorldHost(Context))
		{
			FString ReceiverError;
			if (UFinareComponent* Component = Host->ResolveManagedReceiver(
					Context, GeneratedClass, false, ReceiverError))
			{
				OutResolution = EManagedComponentResolution::Unique;
				return Component;
			}
			if (UFinareComponent* ObjectHost = ResolveOrdinaryObject(
					Context,
					GeneratedClass,
					OutError))
			{
				OutResolution = EManagedComponentResolution::Unique;
				return ObjectHost;
			}
			if (Cast<AActor>(Context) == nullptr)
			{
				if (OutError.IsEmpty()) OutError = MoveTemp(ReceiverError);
				return nullptr;
			}
		}
		AActor* Actor = Cast<AActor>(Context);
		if (Actor == nullptr)
		{
			OutError = TEXT("The managed function context is neither an Actor nor a Script Component.");
			return nullptr;
		}
		TArray<UFinareComponent*> Matches;
		Actor->GetComponents<UFinareComponent>(Matches);
		Matches.RemoveAll([&](UFinareComponent* Component)
		{
			return Component == nullptr || !Component->OwnsActiveManagedOverride(GeneratedClass);
		});
		if (Matches.Num() != 1)
		{
			OutResolution = Matches.Num() > 1
				                ? EManagedComponentResolution::Ambiguous
				                : EManagedComponentResolution::None;
			OutError = FString::Printf(
				TEXT(
					"The managed function context has %d active Script Components for its generated owner; exact ownership is required."),
				Matches.Num());
			return nullptr;
		}
		OutResolution = EManagedComponentResolution::Unique;
		return Matches[0];
	}

	UFinareComponent* ResolveConfiguredComponent(
		UObject* Context,
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		FString& OutError)
	{
		if (UFinareComponent* Component = Cast<UFinareComponent>(Context))
		{
			if (Component->OwnsConfiguredManagedOverride(GeneratedClass))
			{
				return Component;
			}
			OutError = TEXT("The pre-start managed function context is not owned by its configured Script Component.");
			return nullptr;
		}
		if (UFinareWorldSubsystem* Host = ResolveWorldHost(Context))
		{
			FString ReceiverError;
			if (UFinareComponent* Component = Host->ResolveManagedReceiver(
					Context, GeneratedClass, true, ReceiverError))
			{
				return Component;
			}
			if (IsOrdinaryActorComponentClass(GeneratedClass) &&
				IsValid(Context) && !Context->IsTemplate() && Context->IsA(GeneratedClass))
			{
				return UFinareComponent::CreateExecutionHost(
					Context, GeneratedClass->ManagedScriptAsset, OutError);
			}
			if (IsOrdinaryObjectClass(GeneratedClass))
			{
				return ResolveOrdinaryObject(Context, GeneratedClass, OutError);
			}
			if (Cast<AActor>(Context) == nullptr && !ReceiverError.IsEmpty())
			{
				OutError = MoveTemp(ReceiverError);
				return nullptr;
			}
		}
		AActor* Actor = Cast<AActor>(Context);
		if (Actor == nullptr)
		{
			OutError = TEXT("The pre-start managed function context is neither an Actor nor a Script Component.");
			return nullptr;
		}
		TArray<UFinareComponent*> Matches;
		Actor->GetComponents<UFinareComponent>(Matches);
		Matches.RemoveAll([&](UFinareComponent* Component)
		{
			return Component == nullptr || !Component->OwnsConfiguredManagedOverride(GeneratedClass);
		});
		if (Matches.Num() != 1)
		{
			OutError = FString::Printf(
				TEXT(
					"The pre-start managed function context has %d configured Script Components for its generated owner; exact ownership is required."),
				Matches.Num());
			return nullptr;
		}
		return Matches[0];
	}

	UFinareWorldSubsystem* ResolveWorldHost(UObject* WorldContextObject)
	{
		UWorld* World = UE::Finare::WorldContext::Resolve(WorldContextObject);
		return World != nullptr
			       ? World->GetSubsystem<UFinareWorldSubsystem>()
			       : nullptr;
	}

}

#if WITH_EDITOR
UClass* UFinareBlueprint::GetBlueprintClass() const
{
	return UFinareBlueprintGeneratedClass::StaticClass();
}
#endif

void UFinareBlueprintGeneratedClass::Bind()
{
	// UClass::Bind binds every owned UFunction. Register first so Blueprint
	// compiler REINST classes and package-load relinks can resolve the dynamic
	// native functions without a handwritten UHT registration table.
	RegisterManagedNativeFunctions();
	Super::Bind();
	ClassConstructor = &UFinareBlueprintGeneratedClass::ConstructFinareObject;
	bManagedFunctionsBound = false;
	if (IsInGameThread())
	{
		BindManagedFunctions();
	}
}

void UFinareBlueprintGeneratedClass::PurgeClass(bool bRecompilingOnLoad)
{
	Super::PurgeClass(bRecompilingOnLoad);
	bManagedFunctionsBound = false;
	RegisteredManagedNativeFunctions.Reset();
}

void UFinareBlueprintGeneratedClass::PostLoad()
{
	bManagedFunctionsBound = false;
	RegisteredManagedNativeFunctions.Reset();
	Super::PostLoad();
	if (IsInGameThread())
	{
		BindManagedFunctions();
	}
}

void UFinareBlueprintGeneratedClass::PostLoadDefaultObject(UObject* Object)
{
	Super::PostLoadDefaultObject(Object);
	if (Object == GetDefaultObject(false) && IsInGameThread())
	{
		// UFunction::Bind may run after the generated class PostLoad and restore
		// Blueprint bytecode dispatch. The CDO is loaded only after every owned
		// function has linked, so this is the durable post-load rebind point.
		BindManagedFunctions();
	}
}

void UFinareBlueprintGeneratedClass::PostInitInstance(
	UObject* InObj,
	FObjectInstancingGraph* InstanceGraph)
{
	Super::PostInitInstance(InObj, InstanceGraph);
	// Construction only establishes the receiver's tick capability. The host
	// is created lazily at BeginPlay (or a pre-start RepNotify), after native
	// construction has completed and an actual runtime World is available.
	if (UE::Finare::Blueprint::Private::IsOrdinaryActorComponentClass(this))
	{
		if (UActorComponent* Receiver = Cast<UActorComponent>(InObj))
		{
			Receiver->PrimaryComponentTick.bCanEverTick = true;
		}
	}
	// CDO construction may happen on the async loading thread. The first
	// gameplay instance is constructed on the game thread; re-apply the table
	// there in case a cooked UFunction::Bind ran after the class/CDO hooks and
	// restored ProcessInternal.
	bool bNeedsManagedFunctionRebind = !bManagedFunctionsBound;
	if (IsInGameThread() && !bNeedsManagedFunctionRebind)
	{
		for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
		     ManagedFunctionBindings)
		{
			if (!IsManagedFunctionBound(Pair.Key))
			{
				bNeedsManagedFunctionRebind = true;
				break;
			}
		}
		for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
			 RuntimeLifecycleFunctionBindings)
		{
			if (!IsManagedFunctionBound(Pair.Key))
			{
				bNeedsManagedFunctionRebind = true;
				break;
			}
		}
	}
	if (IsInGameThread() && bNeedsManagedFunctionRebind)
	{
		BindManagedFunctions();
	}
}

void UFinareBlueprintGeneratedClass::BindManagedFunctions()
{
	check(IsInGameThread());
	BuildRuntimeLifecycleFunctionBindings();
	RegisterManagedNativeFunctions();
	bool bAllFunctionsBound = true;
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     ManagedFunctionBindings)
	{
		BindManagedFunction(Pair.Key, Pair.Value, bAllFunctionsBound);
	}
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
		 RuntimeLifecycleFunctionBindings)
	{
		BindManagedFunction(Pair.Key, Pair.Value, bAllFunctionsBound);
	}
	bManagedFunctionsBound = bAllFunctionsBound;
}

bool UFinareBlueprintGeneratedClass::BuildBlueprintOverrideActivationContract(
	FString& OutJson,
	FString& OutError) const
{
	using namespace UE::Finare::Blueprint::Private;
	check(IsInGameThread());
	OutJson.Reset();
	OutError.Reset();

	TArray<FName> OverrideNames;
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     ManagedFunctionBindings)
	{
		const FFinareManagedFunctionBinding& Binding = Pair.Value;
		const bool bHasDeclaringPath =
			!Binding.BlueprintOverrideDeclaringTypePath.IsEmpty();
		const bool bHasFunctionName = !Binding.BlueprintOverrideFunctionName.IsEmpty();
		if (bHasDeclaringPath != bHasFunctionName)
		{
			OutError = FString::Printf(
				TEXT("Managed binding '%s' has an incomplete Blueprint override route."),
				*Pair.Key.ToString());
			return false;
		}
		if (bHasDeclaringPath)
		{
			OverrideNames.Add(Pair.Key);
		}
	}
	OverrideNames.Sort(
		[this](const FName& Left, const FName& Right)
		{
			const FFinareManagedFunctionBinding& A =
				ManagedFunctionBindings.FindChecked(Left);
			const FFinareManagedFunctionBinding& B =
				ManagedFunctionBindings.FindChecked(Right);
			const FString ARoute = A.BlueprintOverrideDeclaringTypePath +
				TEXT("\n") + A.BlueprintOverrideFunctionName;
			const FString BRoute = B.BlueprintOverrideDeclaringTypePath +
				TEXT("\n") + B.BlueprintOverrideFunctionName;
			if (ARoute != BRoute)
			{
				return ARoute < BRoute;
			}
			return A.ManagedName < B.ManagedName;
		});

	TArray<TSharedPtr<FJsonValue>> Routes;
	TArray<FString> SeenDeclaringPaths;
	TArray<FString> SeenFunctionNames;
	TArray<FString> SeenManagedNames;
	for (const FName& InternalName : OverrideNames)
	{
		const FFinareManagedFunctionBinding& Binding =
			ManagedFunctionBindings.FindChecked(InternalName);
		const FString& DeclaringTypePath =
			Binding.BlueprintOverrideDeclaringTypePath;
		const FString& OverrideFunctionName = Binding.BlueprintOverrideFunctionName;
		if (!Binding.bBlueprintEvent || Binding.bStatic ||
			Binding.RpcTarget != EFinareRpcTarget::None ||
			Binding.bInterfaceFunction || !Binding.RepNotifyProperty.IsNone() ||
			Binding.BlueprintEventSuperMode !=
			EFinareBlueprintEventSuperMode::Explicit)
		{
			OutError = FString::Printf(
				TEXT(
					"Blueprint override binding '%s' has conflicting flags; it must be an instance Explicit Blueprint event without interface, RPC, or RepNotify routes."),
				*Binding.ManagedName);
			return false;
		}
		if (Binding.AbiVersion != 3)
		{
			OutError = FString::Printf(
				TEXT("Blueprint override binding '%s' uses ABI version %d; activation requires persisted ABI v3."),
				*Binding.ManagedName,
				Binding.AbiVersion);
			return false;
		}
		if (Binding.ManagedName.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Blueprint override binding '%s' has no managed method name."),
				*InternalName.ToString());
			return false;
		}
		for (int32 Index = 0; Index < SeenDeclaringPaths.Num(); ++Index)
		{
			if (SeenDeclaringPaths[Index].Equals(DeclaringTypePath, ESearchCase::IgnoreCase) &&
				SeenFunctionNames[Index].Equals(OverrideFunctionName, ESearchCase::IgnoreCase))
			{
				OutError = FString::Printf(
					TEXT("Blueprint override route '%s:%s' is duplicated by managed method '%s'."),
					*DeclaringTypePath,
					*OverrideFunctionName,
					*Binding.ManagedName);
				return false;
			}
		}
		if (SeenManagedNames.ContainsByPredicate(
			[&Binding](const FString& Name)
			{
				return Name == Binding.ManagedName;
			}))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override managed method '%s' is duplicated."),
				*Binding.ManagedName);
			return false;
		}
		SeenDeclaringPaths.Add(DeclaringTypePath);
		SeenFunctionNames.Add(OverrideFunctionName);
		SeenManagedNames.Add(Binding.ManagedName);

		UFunction* LocalFunction = FindFunctionByName(
			InternalName,
			EIncludeSuperFlag::ExcludeSuper);
		if (LocalFunction == nullptr ||
			LocalFunction->GetOuterUClass() != this ||
			!LocalFunction->HasAnyFunctionFlags(FUNC_BlueprintEvent) ||
			LocalFunction->HasAnyFunctionFlags(FUNC_Static | FUNC_Net | FUNC_Final))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' has no valid local Blueprint event '%s' on generated class '%s'."),
				*Binding.ManagedName,
				*InternalName.ToString(),
				*GetPathName());
			return false;
		}

		UClass* DeclaringClass = FSoftClassPath(DeclaringTypePath).TryLoadClass<UObject>();
		if (DeclaringClass == nullptr ||
			this == DeclaringClass ||
			!IsChildOf(DeclaringClass))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' declaring class '%s' is not an exact ancestor of '%s'."),
				*Binding.ManagedName,
				*DeclaringTypePath,
				*GetPathName());
			return false;
		}
		if (InternalName != FName(*OverrideFunctionName))
		{
			OutError = FString::Printf(
				TEXT(
					"Blueprint override '%s' must use inherited event name '%s' as its local function name, but the binding key is '%s'."),
				*Binding.ManagedName,
				*OverrideFunctionName,
				*InternalName.ToString());
			return false;
		}
		UFunction* ParentFunction = DeclaringClass->FindFunctionByName(
			FName(*OverrideFunctionName),
			EIncludeSuperFlag::ExcludeSuper);
		if (ParentFunction == nullptr ||
			ParentFunction->GetOuterUClass() != DeclaringClass ||
			!ParentFunction->HasAnyFunctionFlags(FUNC_BlueprintEvent) ||
			ParentFunction->HasAnyFunctionFlags(FUNC_Final | FUNC_Static | FUNC_Net))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' target '%s:%s' is not a directly declared instance Blueprint event."),
				*Binding.ManagedName,
				*DeclaringTypePath,
				*OverrideFunctionName);
			return false;
		}

		if (Binding.ParameterTypes.Num() != Binding.ParameterNames.Num() ||
			Binding.ParameterTypes.Num() != Binding.ParameterDirections.Num() ||
			Binding.ParameterTypes.Num() > 4)
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' has inconsistent or unsupported persisted parameter metadata."),
				*Binding.ManagedName);
			return false;
		}

		TArray<const FProperty*> LocalParameters;
		for (TFieldIterator<FProperty> It(
			     LocalFunction,
			     EFieldIteratorFlags::ExcludeSuper);
		     It;
		     ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_Parm) &&
				!It->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				LocalParameters.Add(*It);
			}
		}
		TArray<const FProperty*> ParentParameters;
		for (TFieldIterator<FProperty> It(
			     ParentFunction,
			     EFieldIteratorFlags::ExcludeSuper);
		     It;
		     ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_Parm) &&
				!It->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				ParentParameters.Add(*It);
			}
		}
		if (LocalParameters.Num() != Binding.ParameterTypes.Num() ||
			ParentParameters.Num() != Binding.ParameterTypes.Num())
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' persisted %d parameters, local function has %d, parent has %d."),
				*Binding.ManagedName,
				Binding.ParameterTypes.Num(),
				LocalParameters.Num(),
				ParentParameters.Num());
			return false;
		}

		auto FindParameter = [](const TArray<const FProperty*>& Parameters, FName Name)
			-> const FProperty*
		{
			for (const FProperty* Parameter : Parameters)
			{
				if (Parameter != nullptr && Parameter->GetFName() == Name)
				{
					return Parameter;
				}
			}
			return nullptr;
		};
		TArray<TSharedPtr<FJsonValue>> Parameters;
		TSet<FName> SeenParameterNames;
		for (int32 Index = 0; Index < Binding.ParameterTypes.Num(); ++Index)
		{
			if (Binding.ParameterNames[Index].IsNone() ||
				SeenParameterNames.Contains(Binding.ParameterNames[Index]))
			{
				OutError = FString::Printf(
					TEXT(
						"Blueprint override '%s' contains a duplicate or empty persisted native parameter name at index %d."),
					*Binding.ManagedName,
					Index);
				return false;
			}
			SeenParameterNames.Add(Binding.ParameterNames[Index]);
			const FProperty* LocalParameter = FindParameter(
				LocalParameters,
				Binding.ParameterNames[Index]);
			const FProperty* ParentParameter = FindParameter(
				ParentParameters,
				Binding.ParameterNames[Index]);
			if (LocalParameter == nullptr || ParentParameter == nullptr)
			{
				OutError = FString::Printf(
					TEXT(
						"Blueprint override '%s' persisted parameter '%s' is missing from the local or inherited function."),
					*Binding.ManagedName,
					*Binding.ParameterNames[Index].ToString());
				return false;
			}
			EFinareManagedParameterDirection LocalDirection;
			EFinareManagedParameterDirection ParentDirection;
			if (!GetNativeParameterDirection(*LocalParameter, LocalDirection) ||
				!GetNativeParameterDirection(*ParentParameter, ParentDirection) ||
				LocalDirection != ParentDirection ||
				Binding.ParameterDirections[Index] != ParentDirection)
			{
				OutError = FString::Printf(
					TEXT(
						"Blueprint override '%s' parameter %d direction does not match its persisted native contract."),
					*Binding.ManagedName,
					Index);
				return false;
			}
			if (Binding.ParameterNames[Index].IsNone() ||
				Binding.ParameterNames[Index] != LocalParameter->GetFName() ||
				Binding.ParameterNames[Index] != ParentParameter->GetFName())
			{
				OutError = FString::Printf(
					TEXT("Blueprint override '%s' parameter %d native name does not match the persisted binding."),
					*Binding.ManagedName,
					Index);
				return false;
			}
			TSharedPtr<FJsonObject> LocalShape;
			if (!BuildValidatedActivationShape(
					*LocalParameter,
					Binding.ParameterTypes[Index],
					LocalShape,
					OutError) ||
				!LocalParameter->SameType(ParentParameter))
			{
				if (OutError.IsEmpty())
				{
					OutError = FString::Printf(
						TEXT("Blueprint override '%s' parameter '%s' local and inherited native properties differ."),
						*Binding.ManagedName,
						*Binding.ParameterNames[Index].ToString());
				}
				return false;
			}
			TSharedPtr<FJsonObject> Parameter = MakeShared<FJsonObject>();
			Parameter->SetStringField(
				TEXT("direction"),
				ParentDirection == EFinareManagedParameterDirection::Input
					? TEXT("in")
					: ParentDirection == EFinareManagedParameterDirection::InputOutput
					? TEXT("ref")
					: TEXT("out"));
			Parameter->SetObjectField(TEXT("type"), LocalShape);
			Parameters.Add(MakeShared<FJsonValueObject>(Parameter));
		}

		TSharedPtr<FJsonObject> LocalReturn;
		TSharedPtr<FJsonObject> ParentReturn;
		const FProperty* LocalReturnProperty = LocalFunction->GetReturnProperty();
		const FProperty* ParentReturnProperty = ParentFunction->GetReturnProperty();
		if ((LocalReturnProperty == nullptr) != (ParentReturnProperty == nullptr) ||
			(LocalReturnProperty == nullptr &&
				(!Binding.ReturnType.UnrealTypePath.IsEmpty() ||
					!Binding.ReturnType.StructFields.IsEmpty())))
		{
			OutError = FString::Printf(
				TEXT("Blueprint override '%s' local, inherited, and persisted return shapes differ."),
				*Binding.ManagedName);
			return false;
		}
		if (LocalReturnProperty != nullptr)
		{
			if (!BuildValidatedActivationShape(
					*LocalReturnProperty,
					Binding.ReturnType,
					LocalReturn,
					OutError) ||
				!LocalReturnProperty->SameType(ParentReturnProperty))
			{
				if (OutError.IsEmpty())
				{
					OutError = FString::Printf(
						TEXT("Blueprint override '%s' local and inherited native return properties differ."),
						*Binding.ManagedName);
				}
				return false;
			}
		}
		else
		{
			ParentReturn = MakeActivationShape(TEXT("void"), TEXT(""), TEXT(""));
		}

		TSharedPtr<FJsonObject> Route = MakeShared<FJsonObject>();
		Route->SetStringField(TEXT("managedName"), Binding.ManagedName);
		Route->SetStringField(TEXT("declaringClassPath"), DeclaringTypePath);
		Route->SetStringField(TEXT("functionName"), OverrideFunctionName);
		Route->SetStringField(TEXT("superMode"), TEXT("explicit"));
		Route->SetObjectField(TEXT("returnType"), LocalReturn != nullptr
			                                          ? LocalReturn
			                                          : ParentReturn);
		Route->SetArrayField(TEXT("parameters"), MoveTemp(Parameters));
		Routes.Add(MakeShared<FJsonValueObject>(Route));
	}
	return SerializeActivationContract(Routes, OutJson, OutError);
}

void UFinareBlueprintGeneratedClass::PrepareManagedFunctionsForRecompile()
{
	check(IsInGameThread());
	// FBlueprintCompileReinstancer duplicates the old class before its native
	// lookup table is rebuilt. Keep the transition copy on ordinary Blueprint
	// bytecode until its generated-class Bind pass installs the dynamic table.
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     ManagedFunctionBindings)
	{
		if (UFunction* Function = FindFunctionByName(
			Pair.Key,
			EIncludeSuperFlag::ExcludeSuper))
		{
			Function->FunctionFlags &= ~FUNC_Native;
		}
	}
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     RuntimeLifecycleFunctionBindings)
	{
		if (UFunction* Function = FindFunctionByName(
				Pair.Key,
				EIncludeSuperFlag::ExcludeSuper))
		{
			Function->FunctionFlags &= ~FUNC_Native;
		}
	}
	RuntimeLifecycleFunctionBindings.Reset();
	bManagedFunctionsBound = false;
}

void UFinareBlueprintGeneratedClass::RegisterManagedNativeFunctions()
{
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     ManagedFunctionBindings)
	{
		if (RegisteredManagedNativeFunctions.Contains(Pair.Key))
		{
			continue;
		}
		AddNativeFunction(
			*Pair.Key.ToString(),
			&UFinareBlueprintGeneratedClass::execDispatchManagedFunction);
		RegisteredManagedNativeFunctions.Add(Pair.Key);
	}
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     RuntimeLifecycleFunctionBindings)
	{
		if (RegisteredManagedNativeFunctions.Contains(Pair.Key))
		{
			continue;
		}
		AddNativeFunction(
			*Pair.Key.ToString(),
			&UFinareBlueprintGeneratedClass::execDispatchManagedFunction);
		RegisteredManagedNativeFunctions.Add(Pair.Key);
	}
}

void UFinareBlueprintGeneratedClass::BuildRuntimeLifecycleFunctionBindings()
{
	RuntimeLifecycleFunctionBindings.Reset();
	if (!UE::Finare::Blueprint::Private::IsOrdinaryActorComponentClass(this))
	{
		return;
	}

	// Ownership needs BeginPlay and EndPlay even when the user only overrides
	// one lifecycle method. Tick also advances generation-owned async work.
	for (const EFinareManagedLifecycleHookKind Kind : {
		EFinareManagedLifecycleHookKind::BeginPlay,
		EFinareManagedLifecycleHookKind::Tick,
		EFinareManagedLifecycleHookKind::EndPlay})
	{
		const FName NativeName =
			UE::Finare::Blueprint::Private::NativeLifecycleFunctionName(Kind);
		if (NativeName.IsNone() || ManagedFunctionBindings.Contains(NativeName))
		{
			continue;
		}
		UFunction* Function = FindFunctionByName(
			NativeName,
			EIncludeSuperFlag::ExcludeSuper);
		if (Function == nullptr)
		{
			Function = UE::Finare::Blueprint::Private::CreateLifecycleFunction(
				*this,
				NativeName);
		}
		if (Function == nullptr)
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("Finare ordinary ActorComponent class '%s' could not create lifecycle function '%s'."),
				*GetPathName(),
				*NativeName.ToString());
			continue;
		}

		FFinareManagedFunctionBinding SyntheticBinding;
		SyntheticBinding.ManagedName = NativeName.ToString();
		if (const FFinareManagedLifecycleBinding* Declared = ManagedLifecycleBindings.Find(Kind))
		{
			SyntheticBinding.FunctionId = Declared->HookId;
		}
		SyntheticBinding.AbiVersion = 3;
		SyntheticBinding.bBlueprintEvent = true;
		for (TFieldIterator<FProperty> It(
				 Function,
				 EFieldIteratorFlags::ExcludeSuper);
			 It;
			 ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_Parm) ||
				It->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				continue;
			}
			SyntheticBinding.ParameterNames.Add(It->GetFName());
			SyntheticBinding.ParameterTypes.AddDefaulted();
			SyntheticBinding.ParameterDirections.Add(
				EFinareManagedParameterDirection::Input);
		}
		RuntimeLifecycleFunctionBindings.Add(
			NativeName,
			MoveTemp(SyntheticBinding));
	}
}

void UFinareBlueprintGeneratedClass::BindManagedFunction(
	FName FunctionName,
	const FFinareManagedFunctionBinding& Binding,
	bool& bOutAllFunctionsBound)
{
	UFunction* Function = FindFunctionByName(
		FunctionName,
		EIncludeSuperFlag::ExcludeSuper);
	if (Function == nullptr)
	{
		bOutAllFunctionsBound = false;
		return;
	}
	// Blueprint VM calls, including an explicit Call Parent Function from a
	// child override, only invoke the installed dispatcher for a native
	// UFunction. Register the generic thunk on this generated class before any
	// later UFunction::Bind pass tries to resolve it.
	Function->FunctionFlags |= FUNC_Native;
	Function->FunctionFlags |= FUNC_Public | FUNC_BlueprintCallable;
	Function->FunctionFlags &= ~(FUNC_Net | FUNC_NetServer | FUNC_NetClient | FUNC_NetMulticast | FUNC_NetReliable);
	const bool bManagedEventEntry = Binding.bBlueprintEvent ||
		Binding.bInterfaceFunction;
	if (bManagedEventEntry)
	{
		Function->FunctionFlags |= FUNC_Event | FUNC_BlueprintEvent;
	}
	else
	{
		Function->FunctionFlags &= ~(FUNC_Event | FUNC_BlueprintEvent);
	}
	Function->SetNativeFunc(
		&UFinareBlueprintGeneratedClass::execDispatchManagedFunction);
	Function->FunctionFlags |= FinareRpcFlags(Binding.RpcTarget, Binding.bReliable);
	if (!Binding.RepNotifyProperty.IsNone())
	{
		FProperty* Property = FindFProperty<FProperty>(this, Binding.RepNotifyProperty);
		if (Property && Property->HasAllPropertyFlags(CPF_Net | CPF_RepNotify))
		{
			Property->RepNotifyFunc = FunctionName;
		}
		else
		{
			bOutAllFunctionsBound = false;
		}
	}
#if UE_BLUEPRINT_EVENTGRAPH_FASTCALLS
	if (bManagedEventEntry)
	{
		Function->EventGraphFunction = nullptr;
		Function->EventGraphCallOffset = INDEX_NONE;
	}
#endif
}

bool UFinareBlueprintGeneratedClass::IsManagedFunctionBound(
	FName FunctionName) const
{
	const FFinareManagedFunctionBinding* Binding =
		ManagedFunctionBindings.Find(FunctionName);
	if (Binding == nullptr)
	{
		Binding = RuntimeLifecycleFunctionBindings.Find(FunctionName);
	}
	const UFunction* Function = FindFunctionByName(
		FunctionName,
		EIncludeSuperFlag::ExcludeSuper);
	if (Binding == nullptr || Function == nullptr ||
		!Function->HasAnyFunctionFlags(FUNC_Native) ||
		Function->GetNativeFunc() !=
		&UFinareBlueprintGeneratedClass::execDispatchManagedFunction)
	{
		return false;
	}
	if (Binding->RpcTarget != EFinareRpcTarget::None &&
		!Function->HasAllFunctionFlags(FinareRpcFlags(Binding->RpcTarget, Binding->bReliable)))
	{
		return false;
	}
	if (!Binding->RepNotifyProperty.IsNone())
	{
		const FProperty* Property = FindFProperty<FProperty>(this, Binding->RepNotifyProperty);
		if (!Property || Property->RepNotifyFunc != FunctionName || !Property->HasAllPropertyFlags(
			CPF_Net | CPF_RepNotify))
		{
			return false;
		}
	}
#if UE_BLUEPRINT_EVENTGRAPH_FASTCALLS
	if ((Binding->bBlueprintEvent || Binding->bInterfaceFunction) &&
		Function->EventGraphFunction != nullptr)
	{
		return false;
	}
#endif
	return true;
}

const FFinareManagedFunctionBinding*
UFinareBlueprintGeneratedClass::FindManagedOverrideBinding(uint64 MemberId) const
{
	for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
	     ManagedFunctionBindings)
	{
		const FFinareManagedFunctionBinding& Binding = Pair.Value;
		if (Binding.BlueprintOverrideDeclaringTypePath.IsEmpty() ||
			Binding.BlueprintOverrideFunctionName.IsEmpty())
		{
			continue;
		}
		const FString MemberPath = Binding.BlueprintOverrideDeclaringTypePath +
			TEXT(":") + Binding.BlueprintOverrideFunctionName;
		const FTCHARToUTF8 Utf8(*MemberPath);
		if (FinareMemberId(Utf8.Get()) == MemberId)
		{
			return &Binding;
		}
	}
	return nullptr;
}
