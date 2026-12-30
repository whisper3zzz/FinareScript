#pragma once

#include "FinareBlueprint.h"
#include "FinareBlueprintPrivate.h"
#include "Dom/JsonObject.h"

class UFinareComponent;
class UFinareWorldSubsystem;
struct FFinareManagedValueTypeBinding;
struct FFinareNativeValue;

namespace UE::Finare::Blueprint::Private
{
	inline constexpr int32 ManagedFunctionAbiVersion = 2;
	inline constexpr int32 MaximumManagedFunctionArenaBytes = 64 * 1024;
	extern const FName WorldContextObjectName;
	extern const FName KismetWorldContextName;

	enum class EManagedComponentResolution : uint8
	{
		None,
		Unique,
		Ambiguous,
	};

	// FinareBlueprint.cpp
	UFinareWorldSubsystem* ResolveWorldHost(UObject* WorldContextObject);
	bool IsManagedLifecycleName(
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		const FString& ManagedName);
	bool IsNativeLifecycleFunction(FName FunctionName);
	bool IsOrdinaryActorComponentClass(
		const UFinareBlueprintGeneratedClass* GeneratedClass);
	bool IsOrdinaryObjectClass(
		const UFinareBlueprintGeneratedClass* GeneratedClass);
	UFinareComponent* ResolveOrdinaryObject(
		UObject* Context,
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		FString& OutError);
	FName NativeLifecycleFunctionName(EFinareManagedLifecycleHookKind Kind);
	UFunction* CreateLifecycleFunction(
		UFinareBlueprintGeneratedClass& GeneratedClass,
		FName FunctionName);
	UFinareComponent* ResolveComponent(
		UObject* Context,
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		FString& OutError,
		EManagedComponentResolution& OutResolution);
	UFinareComponent* ResolveConfiguredComponent(
		UObject* Context,
		const UFinareBlueprintGeneratedClass* GeneratedClass,
		FString& OutError);

	// FinareBlueprintActivationContract.cpp
	uint64 DoubleBits(double Value);
	double BitsDouble(uint64 Bits);
	void CollectDirectStructFields(
		const FFinareManagedValueTypeBinding& Binding,
		TConstArrayView<FName> Prefix,
		TArray<FName, TInlineAllocator<32>>& OutNames);
	TSharedPtr<FJsonObject> MakeActivationShape(
		const TCHAR* Kind,
		const FString& NativeName,
		const FString& TypePath);
	bool GetNativeParameterDirection(
		const FProperty& Property,
		EFinareManagedParameterDirection& OutDirection);
	bool BuildValidatedActivationShape(
		const FProperty& Property,
		const FFinareManagedValueTypeBinding& Binding,
		TSharedPtr<FJsonObject>& OutShape,
		FString& OutError);
	bool SerializeActivationContract(
		const TArray<TSharedPtr<FJsonValue>>& Routes,
		FString& OutJson,
		FString& OutError);
}
