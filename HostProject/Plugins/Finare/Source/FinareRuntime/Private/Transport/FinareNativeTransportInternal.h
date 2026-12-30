#pragma once

#include "FinareHostApi.h"
#include "FinareNativeTransport.h"
#include "FinareNativeValueCodec.h"

namespace UE::Finare::NativeTransport::Private
{
	inline constexpr uint32 NativeTransformByteSize = 10u * sizeof(double);
	inline constexpr uint32 NativeMaxContainerDepth = 16;

	// FinareCallFrameCodec.cpp
	bool TryDecodeUtf8(const uint8* Data, int32 Length, FString& OutValue);
	bool MeasureNativeValue(const FFinareValue& Value, uint32& ByteCursor, uint32 Depth = 0);
	uint64 HashCallFrameRequest(
		const FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount);
	void ResetCallFrameOutput(FFinareNativeCallFrame& Frame, uint32 EntryByteCount);
	void FailInvalidCallFrame(FFinareNativeCallFrame* Frame, uint32 EntryByteCount = 0);
	void FailCallFrameInvocation(
		FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount,
		const FFinareInvocationResult& Result);
	void FailCallFrameUnsupportedValue(FFinareNativeCallFrame& Frame, uint32 EntryByteCount);
	bool ValidateCallFrame(
		FFinareNativeCallFrame* Frame,
		uint32 ExpectedArgumentCount,
		uint32 ExpectedResultCount,
		uint32& OutEntryByteCount,
		EFinareNativeCallFrameFlags ExpectedFlags = EFinareNativeCallFrameFlags::None);
	void NormalizeReflectedFrameValue(FFinareValue& Value);
	bool ToNativeValueKind(EFinareValueKind Kind, EFinareNativeValueKind& OutKind);
	bool ValidateCallFrameResultDescriptor(
		const FFinareNativeValue& Descriptor,
		EFinareValueKind ExpectedKind,
		uint64 ExpectedTypeId);

	// FinareDispatchEndpoints.cpp
	void DispatchReadPropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame);
	void DispatchWritePropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame);
	void DispatchInvokeById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame);
	void DispatchInvokeCorrelatedById(
		void* Context,
		uint64 CorrelationId,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame);
	void DispatchReleaseCorrelatedResult(void* Context, uint64 CorrelationId);
	uint8 DispatchTryReadScalarPropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeValue* OutValue);
	uint8 DispatchTryWriteScalarPropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		const FFinareNativeValue* Value);
	uint8 DispatchInvokeInt32x2ById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		int32 Argument0,
		int32 Argument1,
		int32* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError);
	uint8 DispatchInvokeFixedById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		const FFinareNativeValue* Arguments,
		uint32 ArgumentCount,
		FFinareNativeValue* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError);
	void DispatchReadPropertyByPath(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareNativeCallFrame* Frame);
	void DispatchWritePropertyByPath(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareNativeCallFrame* Frame);
	void DispatchInvokeByPath(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareNativeCallFrame* Frame);
	void ExecuteNativeData(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		uint8 Operation,
		FFinareNativeCallFrame* Frame);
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
		FFinareNativeEventCallback Callback,
		void* UserData);
	uint8 UnsubscribeEvent(void* Context, uint64 SubscriptionId);
}
