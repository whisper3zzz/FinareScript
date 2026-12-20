#include "FinareNativeObjectTransport.h"
#include "FinareHostApiV2.h"
#include "FinareNativeTransport.h"

namespace
{
	using EStatus = EFinareNativeObjectStatus;

	template <typename F>
	EStatus Execute(void* Context, F&& Operation)
	{
		if (!IsInGameThread())
		{
			return EStatus::WrongThread;
		}
		if (!Context)
		{
			return EStatus::Unavailable;
		}
		EStatus Status = EStatus::Unavailable;
		static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteNativeObjects(
			[&](FFinareNativeObjectRegistry& Registry) { Status = Operation(Registry); });
		return Status;
	}

	EStatus OpenScope(void* Context, uint64* Scope)
	{
		if (!Scope)
		{
			return EStatus::InvalidArgument;
		}
		*Scope = 0;
		return Execute(Context, [&](auto& Registry) { return Registry.OpenScope(*Scope); });
	}

	EStatus CloseScope(void* Context, uint64 Scope)
	{
		return Execute(Context, [&](auto& Registry) { return Registry.CloseScope(Scope); });
	}

	EStatus ReleaseObject(void* Context, uint64 Scope, uint64 Handle)
	{
		return Execute(Context, [&](auto& Registry) { return Registry.Release(Scope, {Handle}); });
	}

	EStatus Invoke(void* Context, uint64 Scope, uint64 Target, uint64 MemberId,
	               const FFinareNativeValueV3* Arguments, uint32 Count,
	               FFinareNativeValueV3* OutValue, uint64* OutHandle)
	{
		if (OutValue)
		{
			*OutValue = {};
		}
		if (OutHandle)
		{
			*OutHandle = 0;
		}
		if (!OutValue || !OutHandle || Count > 16 || (Count && !Arguments))
		{
			return EStatus::InvalidArgument;
		}
		return Execute(Context, [&](auto& Registry)
		{
			FFinareNativeObjectHandle Handle;
			const auto Status = Registry.Invoke(Scope, {Target}, MemberId,
			                                    MakeArrayView(Arguments, static_cast<int32>(Count)), *OutValue, Handle);
			*OutHandle = Handle.Value;
			return Status;
		});
	}

	EStatus BeginText(void* Context, uint64 Scope, uint64 Target, uint64 MemberId,
	                  const FFinareNativeValueV3* Arguments, uint32 Count, const uint8* Input, uint32 InputBytes,
	                  uint64* Token, uint32* RequiredBytes)
	{
		if (!Token || !RequiredBytes || Count > 16 || InputBytes > 16u * 1024u * 1024u ||
			(Count && !Arguments) || (InputBytes && !Input))
		{
			return EStatus::InvalidArgument;
		}
		*Token = 0;
		*RequiredBytes = 0;
		return Execute(Context, [&](auto& Registry)
		{
			return Registry.BeginText(Scope, {Target}, MemberId,
			                          MakeArrayView(Arguments, static_cast<int32>(Count)),
			                          MakeArrayView(Input, static_cast<int32>(InputBytes)), *Token, *RequiredBytes);
		});
	}

	EStatus ReadText(void* Context, uint64 Scope, uint64 Token, uint8* Output, uint32 Capacity,
	                 uint32* RequiredBytes, FFinareNativeValueV3* OutValue, uint64* OutHandle)
	{
		if (!RequiredBytes || !OutValue || !OutHandle || (Capacity && !Output))
		{
			return EStatus::InvalidArgument;
		}
		*RequiredBytes = 0;
		*OutValue = {};
		*OutHandle = 0;
		return Execute(Context, [&](auto& Registry)
		{
			FFinareNativeObjectHandle Handle;
			const EStatus Status = Registry.ReadText(Scope, Token, Output, Capacity, *RequiredBytes, *OutValue, Handle);
			*OutHandle = Handle.Value;
			return Status;
		});
	}

	EStatus DiscardText(void* Context, uint64 Scope, uint64 Token)
	{
		return Execute(Context, [&](auto& Registry) { return Registry.DiscardText(Scope, Token); });
	}
	EStatus Borrow(void* Context, uint64 Scope, uint64 Target, uint64 Member, uint8 Kind, uint32 Size, uint8 Write,
		FFinareMemoryCallback Callback, void* UserData)
	{
		if (Write > 1) return EStatus::InvalidArgument;
		return Execute(Context, [&](auto& Registry) { return Registry.BorrowMemory(Scope, {Target}, Member, Kind, Size, Write != 0, Callback, UserData); });
	}
}

void UE::Finare::HostAbiV2::Internal::PopulateNativeObjectApiV2(FFinareObjectApiV2& OutApi)
{
	OutApi.NativeObjectCapabilities = static_cast<uint64>(
		EFinareNativeObjectCapabilitiesV2::ObjectArguments |
		EFinareNativeObjectCapabilitiesV2::TextLane |
		EFinareNativeObjectCapabilitiesV2::MemoryBorrow);
	OutApi.OpenNativeScope = &OpenScope;
	OutApi.CloseNativeScope = &CloseScope;
	OutApi.ReleaseNativeObject = &ReleaseObject;
	OutApi.InvokeNativeObject = &Invoke;
	OutApi.BorrowNativeObjectMemory = &Borrow;
	OutApi.MaxTextInputBytes = 16u * 1024u * 1024u;
	OutApi.MaxTextOutputBytes = 16u * 1024u * 1024u;
	OutApi.MaxTextPendingBytes = 16u * 1024u * 1024u;
	OutApi.MaxTextPendingCount = 64;
	OutApi.BeginNativeText = &BeginText;
	OutApi.ReadNativeText = &ReadText;
	OutApi.DiscardNativeText = &DiscardText;
}
