#include "FinareNativeTransport.h"
#include "Transport/FinareNativeTransportInternal.h"

extern "C" const FFinareHostApi*
Finare_GetHostApi()
{
	using namespace UE::Finare::NativeTransport::Private;
	using namespace UE::Finare::HostAbi::Internal;

	constexpr uint64 DispatchCapabilities =
		static_cast<uint64>(EFinareNativeCapabilities::FixedScalars) |
		static_cast<uint64>(EFinareNativeCapabilities::Enums) |
		static_cast<uint64>(EFinareNativeCapabilities::ObjectHandles) |
		static_cast<uint64>(EFinareNativeCapabilities::VectorAndRotator) |
		static_cast<uint64>(EFinareNativeCapabilities::Transform) |
		static_cast<uint64>(EFinareNativeCapabilities::Utf8Text) |
		static_cast<uint64>(EFinareNativeCapabilities::Containers) |
		static_cast<uint64>(EFinareNativeCapabilities::OutputAndReference) |
		static_cast<uint64>(EFinareNativeCapabilities::Utf8Results) |
		static_cast<uint64>(EFinareNativeCapabilities::ContainerResults) |
		static_cast<uint64>(EFinareNativeCapabilities::Structs) |
		static_cast<uint64>(EFinareNativeCapabilities::ByteBuffers) |
		static_cast<uint64>(EFinareNativeCapabilities::CallbackArguments) |
		static_cast<uint64>(EFinareNativeCapabilities::CorrelatedResults) |
		static_cast<uint64>(EFinareNativeCapabilities::BlueprintParentCalls) |
		static_cast<uint64>(EFinareNativeCapabilities::DirectScalarProperties);

	static const FFinareDispatchApi DispatchApi = {
		sizeof(FFinareDispatchApi),
		sizeof(FFinareNativeValue),
		sizeof(FFinareNativeCallFrame),
		0,
		DispatchCapabilities,
		&DispatchReadPropertyByPath,
		&DispatchWritePropertyByPath,
		&DispatchInvokeByPath,
		&DispatchReadPropertyById,
		&DispatchWritePropertyById,
		&DispatchInvokeById,
		&DispatchInvokeInt32x2ById,
		&DispatchInvokeFixedById,
		&DispatchInvokeCorrelatedById,
		&DispatchReleaseCorrelatedResult,
		&ExecuteNativeData,
		&BorrowNativeData,
		&DispatchTryReadScalarPropertyById,
		&DispatchTryWriteScalarPropertyById,
	};

	static const FFinareObjectApi ObjectApi = []()
	{
		FFinareObjectApi Api;
		PopulateUObjectApi(Api);
		PopulateNativeObjectApi(Api);
		return Api;
	}();

	static const FFinareCallbackApi CallbackApi = []()
	{
		FFinareCallbackApi Api;
		Api.SubscribeEvent = &SubscribeEvent;
		Api.UnsubscribeEvent = &UnsubscribeEvent;
		PopulateCallbackApi(Api);
		return Api;
	}();

	static const FFinareServiceApi ServiceApi = {
		sizeof(FFinareServiceApi),
		0,
		GetSharedDataTransport(),
		GetGameplayDataTransport(),
		GetAsyncTransport(),
	};

	static const FFinareHostApi HostApi = {
		UE::Finare::HostAbi::AbiVersion,
		sizeof(FFinareHostApi),
		static_cast<uint64>(
			EFinareHostCapabilities::Dispatch |
			EFinareHostCapabilities::Objects |
			EFinareHostCapabilities::Callbacks |
			EFinareHostCapabilities::Services),
		&RetainContext,
		&ReleaseContext,
		&DispatchApi,
		&ObjectApi,
		&CallbackApi,
		&ServiceApi,
		nullptr,
	};
	return &HostApi;
}
