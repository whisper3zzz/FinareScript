#pragma once

#include "FinareHostApiV2.h"
#include "FinareNativeTransport.h"
#include "FinareNativeValueCodec.h"

namespace UE::Finare::NativeTransport::Private
{
	inline constexpr uint32 V3TransformByteSize = 10u * sizeof(double);
	inline constexpr uint32 V3MaxContainerDepth = 16;

	// FinareCallFrameCodec.cpp
	bool TryDecodeUtf8(const uint8* Data, int32 Length, FString& OutValue);
	bool MeasureValueV3(const FFinareValue& Value, uint32& ByteCursor, uint32 Depth = 0);
	uint64 HashRequestV3(
		const FFinareNativeCallFrameV3& Frame,
		uint32 EntryByteCount);
	void ResetV3Output(FFinareNativeCallFrameV3& Frame, uint32 EntryByteCount);
	void InvalidFrameV3(FFinareNativeCallFrameV3* Frame, uint32 EntryByteCount = 0);
	void InvocationFailureV3(
		FFinareNativeCallFrameV3& Frame,
		uint32 EntryByteCount,
		const FFinareInvocationResult& Result);
	void UnsupportedValueV3(FFinareNativeCallFrameV3& Frame, uint32 EntryByteCount);
	bool ValidateFrameV3(
		FFinareNativeCallFrameV3* Frame,
		uint32 ExpectedArgumentCount,
		uint32 ExpectedResultCount,
		uint32& OutEntryByteCount,
		EFinareNativeCallFrameFlagsV3 ExpectedFlags = EFinareNativeCallFrameFlagsV3::None);
	void NormalizeReflectedFrameValue(FFinareValue& Value);
	bool ToNativeKindV3(EFinareValueKind Kind, EFinareNativeValueKindV3& OutKind);
	bool ValidateResultDescriptorV3(
		const FFinareNativeValueV3& Descriptor,
		EFinareValueKind ExpectedKind,
		uint64 ExpectedTypeId);

	// FinareDispatchEndpoints.cpp
	void ReadPropertyByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame);
	void WritePropertyByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame);
	void InvokeByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame);
	void InvokeCorrelatedByIdV3(
		void* Context,
		uint64 CorrelationId,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame);
	void ReleaseCorrelatedResultV3(void* Context, uint64 CorrelationId);
	uint8 InvokeInt32x2ByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		int32 Argument0,
		int32 Argument1,
		int32* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError);
	uint8 InvokeFixedByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		const FFinareNativeValueV3* Arguments,
		uint32 ArgumentCount,
		FFinareNativeValueV3* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError);
	void ReadPropertyByPathV2(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareCallFrameV2* Frame);
	void WritePropertyByPathV2(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareCallFrameV2* Frame);
	void InvokeByPathV2(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareCallFrameV2* Frame);
	void ExecuteNativeData(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		uint8 Operation,
		FFinareNativeCallFrameV3* Frame);
	uint8 BorrowNativeData(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		uint8 Kind,
		uint32 Size,
		uint8 Write,
		FFinareMemoryCallback Callback,
		void* UserData,
		uint8* Error,
		int32 ErrorCapacity);

	// FinareServiceEndpoints.cpp
	uint8 RetainContext(void* Context);
	void ReleaseContext(void* Context);
	uint64 SubscribeEvent(
		void* Context,
		uint64 Source,
		uint64 EventId,
		const uint8* EventPathData,
		int32 EventPathLength,
		FFinareNativeEventCallbackV4 Callback,
		void* UserData);
	uint8 UnsubscribeEvent(void* Context, uint64 SubscriptionId);
}
