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

DEFINE_FUNCTION(UFinareBlueprintGeneratedClass::execDispatchManagedFunction)
{
	using namespace UE::Finare::Blueprint::Private;
	// Stack.Node is the frame that owns the currently executing bytecode. For
	// an explicit Blueprint Call Parent Function that is the child ubergraph,
	// not the managed parent UFunction selected by EX_FinalFunction.
	UFunction* Function = Stack.CurrentNativeFunction;
	const UFinareBlueprintGeneratedClass* GeneratedClass = Function != nullptr
		                                                       ? Cast<UFinareBlueprintGeneratedClass>(
			                                                       Function->GetOuter())
		                                                       : nullptr;
	const FFinareManagedFunctionBinding* Binding = GeneratedClass != nullptr
		                                               ? GeneratedClass->ManagedFunctionBindings.Find(
		                                               Function->GetFName())
		                                               : nullptr;
	const bool bRuntimeLifecycleBinding = GeneratedClass != nullptr &&
		GeneratedClass->RuntimeLifecycleFunctionBindings.Contains(
			Function != nullptr ? Function->GetFName() : NAME_None);
	if (Binding == nullptr && bRuntimeLifecycleBinding)
	{
		Binding = GeneratedClass->RuntimeLifecycleFunctionBindings.Find(
			Function->GetFName());
	}

	// ProcessEvent supplies an already materialized parameter frame, while a
	// call emitted by the Blueprint VM leaves its arguments in the caller's
	// bytecode stream. A generic dynamic thunk must consume that stream before
	// it can return, including on later dispatch errors, otherwise the caller
	// resumes in the middle of its argument list.
	TUniquePtr<FStructOnScope> DecodedParameters;
	void* ParameterContainer = Stack.Locals;
	TMap<FName, void*> DecodedOutputDestinations;
	if (Function != nullptr && Stack.Node != Function)
	{
		DecodedParameters = MakeUnique<FStructOnScope>(Function);
		ParameterContainer = DecodedParameters->GetStructMemory();
		int32 ManagedParameterIndex = 0;
		for (TFieldIterator<FProperty> It(
			     Function,
			     EFieldIteratorFlags::ExcludeSuper);
		     It;
		     ++It)
		{
			FProperty* Parameter = *It;
			if (!Parameter->HasAnyPropertyFlags(CPF_Parm) ||
				Parameter->HasAnyPropertyFlags(CPF_ReturnParm))
			{
				continue;
			}
			const bool bInjectedWorldContext = Binding != nullptr && Binding->bStatic &&
			(Parameter->GetFName() == WorldContextObjectName ||
				Parameter->GetFName() == KismetWorldContextName);
			Stack.Step(
				Stack.Object,
				Parameter->ContainerPtrToValuePtr<void>(ParameterContainer));
			if (!bInjectedWorldContext)
			{
				const int32 BindingParameterIndex = Binding != nullptr &&
				                                    Binding->ParameterNames.Num() == Binding->ParameterTypes.Num()
					                                    ? Binding->ParameterNames.IndexOfByKey(Parameter->GetFName())
					                                    : ManagedParameterIndex;
				const EFinareManagedParameterDirection Direction =
					Binding != nullptr &&
					Binding->ParameterDirections.IsValidIndex(BindingParameterIndex)
						? Binding->ParameterDirections[BindingParameterIndex]
						: Parameter->HasAnyPropertyFlags(CPF_OutParm)
						? EFinareManagedParameterDirection::Output
						: EFinareManagedParameterDirection::Input;
				if (Direction != EFinareManagedParameterDirection::Input &&
					Stack.MostRecentPropertyAddress != nullptr)
				{
					DecodedOutputDestinations.Add(
						Parameter->GetFName(),
						Stack.MostRecentPropertyAddress);
				}
				++ManagedParameterIndex;
			}
		}
		P_FINISH;
	}
	// ProcessEvent copies the caller's parameter block into Stack.Locals and
	// exposes the original out/ref destinations through Stack.OutParms. A
	// Blueprint VM call may also populate this chain with the enclosing
	// frame's destination, so preserve the decoded output net when it is
	// already present and use Stack.OutParms for direct ProcessEvent calls.
	for (FOutParmRec* OutParameter = Stack.OutParms;
	     OutParameter != nullptr;
	     OutParameter = OutParameter->NextOutParm)
	{
		if (OutParameter->Property != nullptr &&
			OutParameter->PropAddr != nullptr &&
			!OutParameter->Property->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			// During a nested Blueprint VM call, Stack.Step has already
			// captured the caller's temporary output net.  The OutParms chain
			// can point at the enclosing ProcessEvent frame instead; replacing
			// the temporary would make downstream Blueprint nodes observe the
			// pre-call default.  Direct ProcessEvent calls have no earlier net
			// and continue to use the OutParms destination.
			DecodedOutputDestinations.FindOrAdd(
				OutParameter->Property->GetFName(),
				OutParameter->PropAddr);
		}
	}
	const FProperty* ReturnProperty = Function != nullptr
		                                  ? Function->GetReturnProperty()
		                                  : nullptr;
	if (ReturnProperty != nullptr && RESULT_PARAM != nullptr)
	{
		ReturnProperty->ClearValue(RESULT_PARAM);
	}
	if (Function == nullptr || Binding == nullptr || Binding->ManagedName.IsEmpty())
	{
		UE_LOG(
			LogTemp,
			Error,
			TEXT(
				"Finare managed function binding is missing: function='%s', owner='%s', ownerType='%s', flags=0x%08x, super='%s'."
			),
			Function != nullptr ? *Function->GetPathName() : TEXT("<null>"),
			Function != nullptr && Function->GetOuter() != nullptr
			? *Function->GetOuter()->GetPathName()
			: TEXT("<null>"),
			Function != nullptr && Function->GetOuter() != nullptr
			? *Function->GetOuter()->GetClass()->GetName()
			: TEXT("<null>"),
			Function != nullptr ? static_cast<uint32>(Function->FunctionFlags) : 0u,
			Function != nullptr && Function->GetSuperFunction() != nullptr
			? *Function->GetSuperFunction()->GetPathName()
			: TEXT("<null>"));
		return;
	}
	if (Binding->AbiVersion >= ManagedFunctionAbiV2)
	{
		UFinareComponent* Component = nullptr;
		UFinareWorldSubsystem* Host = nullptr;
		bool bConfiguredPreStartOwner = false;
		if (Binding->bStatic)
		{
			const FObjectPropertyBase* WorldContextProperty =
				FindFProperty<FObjectPropertyBase>(Function, WorldContextObjectName);
			UObject* WorldContextObject = WorldContextProperty != nullptr
				                              ? WorldContextProperty->GetObjectPropertyValue_InContainer(
					                              ParameterContainer)
				                              : nullptr;
			Host = ResolveWorldHost(WorldContextObject);
		}
		else
		{
			FString OwnershipError;
			EManagedComponentResolution ActiveResolution =
				EManagedComponentResolution::None;
			Component = ResolveComponent(
				Context,
				GeneratedClass,
				OwnershipError,
				ActiveResolution);
			// RepNotify functions can be delivered before StartScript. That
			// one path is allowed to resolve the configured owner, while all
			// ordinary dispatch remains active-owner-only.
			if (Component == nullptr &&
				ActiveResolution == EManagedComponentResolution::None &&
				!Binding->RepNotifyProperty.IsNone())
			{
				Component = ResolveConfiguredComponent(
					Context,
					GeneratedClass,
					OwnershipError);
				bConfiguredPreStartOwner = Component != nullptr;
			}
			if (Component == nullptr &&
				ActiveResolution == EManagedComponentResolution::None &&
				Function->GetFName() == FName(TEXT("ReceiveBeginPlay")))
			{
				Component = ResolveConfiguredComponent(
					Context,
					GeneratedClass,
					OwnershipError);
				if (Component != nullptr)
				{
					bConfiguredPreStartOwner = !Component->bScriptRunning;
					if (bConfiguredPreStartOwner && !Component->StartScript())
					{
						Component = nullptr;
					}
				}
			}
			if (Component == nullptr)
			{
				// EndPlay must not resurrect a generation that never started,
				// or one already retired by receiver maintenance.
				if (Function->GetFName() == FName(TEXT("ReceiveEndPlay"))) return;
				UE_LOG(
					LogTemp,
					Error,
					TEXT("Finare function '%s' has no exact managed owner: %s"),
					*Function->GetPathName(),
					*OwnershipError);
				return;
			}
			Host = Component != nullptr
				       ? ResolveWorldHost(Component)
				       : nullptr;
		}
		if (Host == nullptr || (!Binding->bStatic && Component == nullptr))
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("Finare function '%s' has no managed World host."),
				*Function->GetPathName());
			return;
		}

		if (Component && !Binding->RepNotifyProperty.IsNone())
		{
			if (Component->QueueInitialRepNotify(
				Context,
				Function,
				ParameterContainer))
			{
				return;
			}
			// A configured owner is eligible only for the pre-start queue.
			// If the queue rejects this callback, do not invoke managed code
			// on a component that has not started its generation.
			if (bConfiguredPreStartOwner)
			{
				return;
			}
		}

		TArray<FFinareNativeValueV3, TInlineAllocator<4>> ArgumentsV2;
		TArray<const FProperty*, TInlineAllocator<4>> ManagedParameters;
		if (Binding->ParameterNames.Num() == Binding->ParameterTypes.Num())
		{
			for (const FName ParameterName : Binding->ParameterNames)
			{
				const FProperty* Parameter = FindFProperty<FProperty>(
					Function,
					ParameterName);
				if (Parameter == nullptr ||
					!Parameter->HasAnyPropertyFlags(CPF_Parm) ||
					Parameter->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					UE_LOG(
						LogTemp,
						Error,
						TEXT("Finare function '%s' cannot resolve managed parameter '%s'."),
						*Function->GetPathName(),
						*ParameterName.ToString());
					return;
				}
				ManagedParameters.Add(Parameter);
			}
		}
		else
		{
			for (TFieldIterator<FProperty> It(
				     Function,
				     EFieldIteratorFlags::ExcludeSuper);
			     It;
			     ++It)
			{
				const FProperty* Parameter = *It;
				if (!Parameter->HasAnyPropertyFlags(CPF_Parm) ||
					Parameter->HasAnyPropertyFlags(CPF_ReturnParm) ||
					(Binding->bStatic &&
						(Parameter->GetFName() == WorldContextObjectName ||
							Parameter->GetFName() == KismetWorldContextName)))
				{
					continue;
				}
				ManagedParameters.Add(Parameter);
			}
		}
		if (ManagedParameters.Num() != Binding->ParameterTypes.Num())
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("Finare function '%s' resolved %d managed parameters; expected %d."),
				*Function->GetPathName(),
				ManagedParameters.Num(),
				Binding->ParameterTypes.Num());
			return;
		}
		TArray<uint8, TInlineAllocator<512>> Arena;
		Arena.Reserve(MaximumManagedFunctionArenaBytes);
		FString MarshalError;
		for (int32 ManagedParameterIndex = 0;
		     ManagedParameterIndex < ManagedParameters.Num();
		     ++ManagedParameterIndex)
		{
			const FProperty* Parameter = ManagedParameters[ManagedParameterIndex];
			FFinareNativeValueV3& Value = ArgumentsV2.AddDefaulted_GetRef();
			const FFinareManagedValueTypeBinding* ParameterType =
				Binding->ParameterTypes.IsValidIndex(ManagedParameterIndex)
					? &Binding->ParameterTypes[ManagedParameterIndex]
					: nullptr;
			if (ArgumentsV2.Num() > 4 ||
				!PackValueV2(
					*Parameter,
					ParameterContainer,
					*Host,
					Arena,
					ParameterType,
					{},
					Value,
					MarshalError))
			{
				UE_LOG(
					LogTemp,
					Error,
					TEXT("Finare cannot marshal Blueprint parameter '%s' for '%s': %s"),
					*Parameter->GetName(),
					*Function->GetPathName(),
					MarshalError.IsEmpty() ? TEXT("unsupported call shape") : *MarshalError);
				return;
			}
		}
		const uint32 InputByteCount = static_cast<uint32>(Arena.Num());
		Arena.SetNumUninitialized(MaximumManagedFunctionArenaBytes, EAllowShrinking::No);
		uint32 ExpectedResultCount = ReturnProperty != nullptr ? 1u : 0u;
		for (EFinareManagedParameterDirection Direction :
		     Binding->ParameterDirections)
		{
			if (Direction != EFinareManagedParameterDirection::Input)
			{
				++ExpectedResultCount;
			}
		}
		TArray<FFinareNativeValueV3, TInlineAllocator<5>> ResultsV2;
		ResultsV2.SetNumZeroed(ExpectedResultCount);
		FFinareNativeCallFrameV3 Frame;
		Frame.Arguments = ArgumentsV2.GetData();
		Frame.ArgumentCount = ArgumentsV2.Num();
		Frame.Results = ResultsV2.GetData();
		Frame.ResultCapacity = ResultsV2.Num();
		Frame.ByteBuffer = Arena.GetData();
		Frame.ByteCapacity = Arena.Num();
		Frame.ByteCount = InputByteCount;

		FString Error;
		bool bInvoked = false;
		if (!bRuntimeLifecycleBinding &&
			Function->GetFName() == FName(TEXT("ReceiveTick")) &&
			Component != nullptr && Context != Component &&
			Cast<UActorComponent>(Context) != nullptr)
		{
			const FFloatProperty* DeltaProperty = CastField<FFloatProperty>(
				FindFProperty<FProperty>(Function, TEXT("DeltaSeconds")));
			if (DeltaProperty == nullptr ||
				!Component->TickManagedScriptFromNativeReceiver(
					DeltaProperty->GetPropertyValue_InContainer(ParameterContainer),
					Error))
			{
				if (Error.IsEmpty())
				{
					Error = TEXT("Automatic ActorComponent ReceiveTick has no float DeltaSeconds parameter.");
				}
				UE_LOG(
					LogTemp,
					Error,
					TEXT("Finare managed receiver Tick could not advance its execution host: %s"),
					*Error);
				return;
			}
		}
		if (bRuntimeLifecycleBinding &&
			Function->GetFName() == FName(TEXT("ReceiveTick")))
		{
			const FFloatProperty* DeltaProperty = CastField<FFloatProperty>(
				FindFProperty<FProperty>(Function, TEXT("DeltaSeconds")));
			if (DeltaProperty == nullptr)
			{
				Error = TEXT("Automatic ActorComponent ReceiveTick has no float DeltaSeconds parameter.");
			}
			else
			{
				const float DeltaSeconds = DeltaProperty->GetPropertyValue_InContainer(
					ParameterContainer);
				bInvoked = Component->TickManagedScriptFromNativeReceiver(
					DeltaSeconds,
					Error);
			}
		}
		else if (bRuntimeLifecycleBinding &&
			(Function->GetFName() == FName(TEXT("ReceiveBeginPlay")) ||
				Function->GetFName() == FName(TEXT("ReceiveEndPlay"))))
		{
			// Script activation/destruction invokes the managed ActorComponent
			// lifecycle through the normal managed object boundary.  The generated
			// receiver thunk only coordinates the native execution host.
			if (Function->GetFName() == FName(TEXT("ReceiveEndPlay")))
			{
				Component->StopScript();
			}
			bInvoked = true;
			Frame.Status = EFinareNativeCallStatusV3::Success;
			Frame.ResultCount = 0;
		}
		else if (Binding->bStatic)
		{
			UFinareAsset* ScriptAsset = GeneratedClass->ManagedScriptAsset;
			FString AssemblyPath;
			FString TypeName;
			if (ScriptAsset == nullptr ||
				!ScriptAsset->ResolveRuntimeConfiguration(
					true,
					AssemblyPath,
					TypeName,
					Error))
			{
				UE_LOG(
					LogTemp,
					Error,
					TEXT("Finare static function '%s' cannot resolve its Script Asset: %s"),
					*Function->GetPathName(),
					Error.IsEmpty() ? TEXT("missing generated-class sidecar") : *Error);
				return;
			}
			bInvoked = Host->InvokeManagedScriptFunctionV2(
				0,
				AssemblyPath,
				TypeName,
				Binding->ManagedName,
				Frame,
				Error);
		}
		else
		{
			bInvoked = Component->InvokeManagedScriptFunctionV2(
				Binding->ManagedName,
				Frame,
				Error);
		}
		if (bRuntimeLifecycleBinding && bInvoked)
		{
			Frame.Status = EFinareNativeCallStatusV3::Success;
			Frame.ResultCount = 0;
		}
		if (!bInvoked || Frame.Status != EFinareNativeCallStatusV3::Success)
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("Finare function '%s' ABI v%d dispatch failed (status=%u): %s"),
				*Function->GetPathName(),
				Binding->AbiVersion,
				static_cast<uint32>(Frame.Status),
				*Error);
			return;
		}
		if (Frame.ResultCount != ExpectedResultCount)
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("Finare function '%s' returned %u result cells; expected %u."),
				*Function->GetPathName(),
				Frame.ResultCount,
				ExpectedResultCount);
			return;
		}
		// Decode every output into owned storage before changing caller memory.
		// A malformed element or stale ObjectHandle must not partially overwrite
		// a ref container or publish a return value before later outputs fail.
		FStructOnScope DecodedResults(Function);
		void* ResultContainer = DecodedResults.GetStructMemory();
		int32 ResultIndex = 0;
		if (ReturnProperty != nullptr &&
			(RESULT_PARAM == nullptr ||
				!UnpackReturnValueV2(
					*ReturnProperty,
					ResultsV2[ResultIndex++],
					Arena,
					Frame.ByteCount,
					*Host,
					&Binding->ReturnType,
					{},
					ReturnProperty->ContainerPtrToValuePtr<void>(ResultContainer),
					Error)))
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("Finare cannot marshal ABI v%d return value for '%s': %s"),
				Binding->AbiVersion,
				*Function->GetPathName(),
				*Error);
			return;
		}
		for (int32 OutputParameterIndex = 0;
		     OutputParameterIndex < ManagedParameters.Num();
		     ++OutputParameterIndex)
		{
			const FProperty* Parameter = ManagedParameters[OutputParameterIndex];
			const EFinareManagedParameterDirection Direction =
				Binding->ParameterDirections.IsValidIndex(OutputParameterIndex)
					? Binding->ParameterDirections[OutputParameterIndex]
					: EFinareManagedParameterDirection::Input;
			if (Direction != EFinareManagedParameterDirection::Input)
			{
				void* ParameterValue =
					Parameter->ContainerPtrToValuePtr<void>(ResultContainer);
				const FFinareManagedValueTypeBinding* ParameterType =
					Binding->ParameterTypes.IsValidIndex(OutputParameterIndex)
						? &Binding->ParameterTypes[OutputParameterIndex]
						: nullptr;
				if (!ResultsV2.IsValidIndex(ResultIndex) ||
					!UnpackReturnValueV2(
						*Parameter,
						ResultsV2[ResultIndex++],
						Arena,
						Frame.ByteCount,
						*Host,
						ParameterType,
						{},
						ParameterValue,
						Error))
				{
					UE_LOG(
						LogTemp,
						Error,
						TEXT("Finare cannot marshal ABI v3 output '%s' for '%s': %s"),
						*Parameter->GetName(),
						*Function->GetPathName(),
						*Error);
					return;
				}
			}
		}
		if (ReturnProperty != nullptr)
		{
			ReturnProperty->CopyCompleteValue(RESULT_PARAM,
			                                  ReturnProperty->ContainerPtrToValuePtr<void>(ResultContainer));
		}
		for (int32 Index = 0; Index < ManagedParameters.Num(); ++Index)
		{
			const EFinareManagedParameterDirection Direction =
				Binding->ParameterDirections.IsValidIndex(Index)
					? Binding->ParameterDirections[Index]
					: EFinareManagedParameterDirection::Input;
			if (Direction != EFinareManagedParameterDirection::Input)
			{
				const FProperty* Parameter = ManagedParameters[Index];
				const void* ParameterValue = Parameter->ContainerPtrToValuePtr<void>(ResultContainer);
				if (void** Destination =
						DecodedOutputDestinations.Find(Parameter->GetFName());
					Destination != nullptr && *Destination != nullptr)
				{
					Parameter->CopyCompleteValue(*Destination, ParameterValue);
				}
				else
				{
					Parameter->CopyCompleteValue(
						Parameter->ContainerPtrToValuePtr<void>(ParameterContainer), ParameterValue);
				}
			}
		}
		if (Component != nullptr &&
			Component->GetNativeReceiver() == Context &&
			Function->GetFName() == FName(TEXT("ReceiveEndPlay")))
		{
			// The receiver owns the actual UE lifecycle.  A sidecar must not
			// outlive that lifecycle after the generated EndPlay event returns.
			Component->StopScript();
			if (Component->GetOwner() != nullptr)
			{
				Component->DestroyComponent();
			}
		}
		return;
	}

	UE_LOG(
		LogTemp,
		Error,
		TEXT("Finare Blueprint override '%s' uses unsupported legacy ABI version %d (ABI v%d+ required)."),
		*Function->GetPathName(),
		Binding->AbiVersion,
		ManagedFunctionAbiV2);
}
