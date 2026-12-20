#include "FinareNativeTransport.h"
#include "Transport/FinareNativeTransportInternal.h"

extern "C" const FFinareHostApiV2*
Finare_GetHostApiV2()
{
	using namespace UE::Finare::NativeTransport::Private;
	using namespace UE::Finare::HostAbiV2::Internal;

	constexpr uint64 DispatchCapabilities =
		static_cast<uint64>(EFinareNativeCapabilitiesV3::FixedScalars) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::Enums) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::ObjectHandles) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::VectorAndRotator) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::Transform) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::Utf8Text) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::Containers) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::OutputAndReference) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::Utf8Results) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::ContainerResults) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::Structs) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::ByteBuffers) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::CallbackArguments) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::CorrelatedResults) |
		static_cast<uint64>(EFinareNativeCapabilitiesV3::BlueprintParentCalls);

	static const FFinareDispatchApiV2 DispatchApi = {
		sizeof(FFinareDispatchApiV2),
		sizeof(FFinareValueV2),
		sizeof(FFinareCallFrameV2),
		0,
		DispatchCapabilities,
		&ReadPropertyByPathV2,
		&WritePropertyByPathV2,
		&InvokeByPathV2,
		&ReadPropertyByIdV3,
		&WritePropertyByIdV3,
		&InvokeByIdV3,
		&InvokeInt32x2ByIdV3,
		&InvokeFixedByIdV3,
		&InvokeCorrelatedByIdV3,
		&ReleaseCorrelatedResultV3,
		&ExecuteNativeData,
		&BorrowNativeData,
	};

	static const FFinareObjectApiV2 ObjectApi = []()
	{
		FFinareObjectApiV2 Api;
		PopulateUObjectApiV2(Api);
		PopulateNativeObjectApiV2(Api);
		return Api;
	}();

	static const FFinareCallbackApiV2 CallbackApi = []()
	{
		FFinareCallbackApiV2 Api;
		Api.SubscribeEvent = &SubscribeEvent;
		Api.UnsubscribeEvent = &UnsubscribeEvent;
		PopulateCallbackApiV2(Api);
		return Api;
	}();

	static const FFinareServiceApiV2 ServiceApi = {
		sizeof(FFinareServiceApiV2),
		0,
		GetSharedDataTransport(),
		GetGameplayDataTransport(),
		GetAsyncTransport(),
	};

	static const FFinareHostApiV2 HostApi = {
		UE::Finare::HostAbiV2::AbiVersion,
		sizeof(FFinareHostApiV2),
		static_cast<uint64>(
			EFinareHostCapabilitiesV2::Dispatch |
			EFinareHostCapabilitiesV2::Objects |
			EFinareHostCapabilitiesV2::Callbacks |
			EFinareHostCapabilitiesV2::Services),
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
