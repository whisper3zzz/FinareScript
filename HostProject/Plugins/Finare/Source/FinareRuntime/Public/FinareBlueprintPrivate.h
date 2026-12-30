#pragma once

#include "FinareBlueprint.h"
#include "FinareNativeTransport.h"

class UFinareWorldSubsystem;

namespace UE::Finare::Blueprint::Private
{
	FINARERUNTIME_API bool PackValue(
		const FProperty& Property,
		const void* Container,
		UFinareWorldSubsystem& Host,
		TArray<uint8, TInlineAllocator<512>>& Arena,
		const FFinareManagedValueTypeBinding* TypeBinding,
		TConstArrayView<FName> StructPrefix,
		FFinareNativeValue& OutValue,
		FString& OutError,
		bool bDirectValue = false);

	FINARERUNTIME_API bool UnpackReturnValue(
		const FProperty& Property,
		const FFinareNativeValue& Value,
		TConstArrayView<uint8> Arena,
		uint32 ByteCount,
		UFinareWorldSubsystem& Host,
		const FFinareManagedValueTypeBinding* TypeBinding,
		TConstArrayView<FName> StructPrefix,
		void* Result,
		FString& OutError);

	/** Builds the activation shape with the same reflected codec used by the class producer. */
	FINARERUNTIME_API bool BuildActivationShapeJson(
		const FProperty& Property,
		const FFinareManagedValueTypeBinding& Binding,
		FString& OutJson,
		FString& OutError);
}
