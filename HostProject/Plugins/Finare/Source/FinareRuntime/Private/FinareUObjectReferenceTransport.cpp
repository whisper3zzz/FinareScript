#include "FinareHostApiV2.h"
#include "FinareNativeTransport.h"

namespace UE::Finare::UObjectReferenceTransport::Private
{
	EFinareUObjectReferenceStatus OpenScope(void* Context, uint64* OutScope)
	{
		if (Context == nullptr || OutScope == nullptr)
		{
			return EFinareUObjectReferenceStatus::Unavailable;
		}
		FFinareObjectHandleResult Result;
		return static_cast<FFinareNativeBridgeContext*>(Context)->OpenUObjectReferenceScope(*OutScope, Result)
			       ? EFinareUObjectReferenceStatus::Success
			       : (Result.Error == EFinareObjectHandleError::NotGameThread
				          ? EFinareUObjectReferenceStatus::WrongThread
				          : EFinareUObjectReferenceStatus::Unavailable);
	}

	EFinareUObjectReferenceStatus CloseScope(void* Context, uint64 Scope)
	{
		if (Context == nullptr || Scope == 0)
		{
			return EFinareUObjectReferenceStatus::InvalidScope;
		}
		FFinareObjectHandleResult Result;
		return static_cast<FFinareNativeBridgeContext*>(Context)->CloseUObjectReferenceScope(Scope, Result);
	}

	EFinareUObjectReferenceStatus Retain(void* Context, uint64 Scope, uint64 Handle)
	{
		if (Context == nullptr || Scope == 0)
		{
			return EFinareUObjectReferenceStatus::InvalidScope;
		}
		FFinareObjectHandleResult Result;
		return static_cast<FFinareNativeBridgeContext*>(Context)->RetainUObjectReference(Scope, Handle, Result);
	}

	EFinareUObjectReferenceStatus Release(void* Context, uint64 Scope, uint64 Handle)
	{
		if (Context == nullptr || Scope == 0)
		{
			return EFinareUObjectReferenceStatus::InvalidScope;
		}
		FFinareObjectHandleResult Result;
		return static_cast<FFinareNativeBridgeContext*>(Context)->ReleaseUObjectReference(Scope, Handle, Result);
	}
}

void UE::Finare::HostAbiV2::Internal::PopulateUObjectApiV2(FFinareObjectApiV2& OutApi)
{
	using namespace UE::Finare::UObjectReferenceTransport::Private;
	OutApi.OpenUObjectScope = &OpenScope;
	OutApi.CloseUObjectScope = &CloseScope;
	OutApi.RetainUObject = &Retain;
	OutApi.ReleaseUObject = &Release;
}
