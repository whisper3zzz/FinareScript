#include "Transport/FinareNativeTransportInternal.h"
#include "FinareDelegateProxy.h"
#include "FinareCallbackProxy.h"
#include "FinareCppCallback.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopeLock.h"
#include "UObject/Field.h"

#include <atomic>

namespace UE::Finare::NativeTransport::LifecycleDiagnostics
{
	std::atomic<int32> GLiveContextCount{0};
	std::atomic<int32> GAttachedContextCount{0};
	std::atomic<int32> GPendingWorkerDispatchCount{0};
	std::atomic<uint64> GRejectedWorkerDispatchCount{0};

	bool TryReserveWorkerDispatch()
	{
		int32 Count = GPendingWorkerDispatchCount.load(std::memory_order_relaxed);
		while (Count <
			FFinareNativeBridgeContext::MaximumPendingWorkerDispatchCount)
		{
			if (GPendingWorkerDispatchCount.compare_exchange_weak(
				Count,
				Count + 1,
				std::memory_order_acq_rel,
				std::memory_order_relaxed))
			{
				return true;
			}
		}
		GRejectedWorkerDispatchCount.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
}

struct FFinareNativeBridgeContext::FPendingGameThreadCall
{
	explicit FPendingGameThreadCall(
		TUniqueFunction<void(FFinareInvocationBridge&)>&& InOperation)
		: Operation(MoveTemp(InOperation))
		  , Completion(FPlatformProcess::GetSynchEventFromPool(true))
	{
	}

	~FPendingGameThreadCall()
	{
		FPlatformProcess::ReturnSynchEventToPool(Completion);
	}

	TUniqueFunction<void(FFinareInvocationBridge&)> Operation;
	FEvent* Completion = nullptr;
	std::atomic<bool> bExecuted{false};
};

FFinareNativeBridgeContext::FFinareNativeBridgeContext(
	FFinareInvocationBridge& InBridge)
	: Bridge(&InBridge)
	  , FastBridge(&InBridge)
	  , NativeObjects(MakeUnique<FFinareNativeObjectRegistry>())
{
	NativeObjects->SetCallbackContext(this);
	UE::Finare::NativeTransport::LifecycleDiagnostics::GLiveContextCount.fetch_add(
		1,
		std::memory_order_relaxed);
	UE::Finare::NativeTransport::LifecycleDiagnostics::GAttachedContextCount.fetch_add(
		1,
		std::memory_order_relaxed);
}

FFinareNativeBridgeContext::FFinareNativeBridgeContext(
	FFinareInvocationBridge& InBridge,
	uint32 InConstructionThreadId)
	: ConstructionThreadId(InConstructionThreadId)
	  , Bridge(&InBridge)
	  , FastBridge(&InBridge)
{
	bAcceptWorkerDispatch.store(false, std::memory_order_release);
	UE::Finare::NativeTransport::LifecycleDiagnostics::GLiveContextCount.fetch_add(
		1,
		std::memory_order_relaxed);
	UE::Finare::NativeTransport::LifecycleDiagnostics::GAttachedContextCount.fetch_add(
		1,
		std::memory_order_relaxed);
}

bool FFinareNativeBridgeContext::IsOnOwnerThread() const
{
	return ConstructionThreadId != 0
		? (FPlatformTLS::GetCurrentThreadId() == ConstructionThreadId)
		: IsInGameThread();
}

FFinareNativeBridgeContext::~FFinareNativeBridgeContext()
{
	UE::Finare::NativeTransport::LifecycleDiagnostics::GLiveContextCount.fetch_sub(
		1,
		std::memory_order_relaxed);
}

int32 FFinareNativeBridgeContext::GetLiveContextCount()
{
	return UE::Finare::NativeTransport::LifecycleDiagnostics::GLiveContextCount.load(
		std::memory_order_relaxed);
}

int32 FFinareNativeBridgeContext::GetAttachedContextCount()
{
	return UE::Finare::NativeTransport::LifecycleDiagnostics::GAttachedContextCount.load(
		std::memory_order_relaxed);
}

int32 FFinareNativeBridgeContext::GetGlobalPendingWorkerDispatchCount()
{
	return UE::Finare::NativeTransport::LifecycleDiagnostics::
		GPendingWorkerDispatchCount.load(std::memory_order_relaxed);
}

uint64 FFinareNativeBridgeContext::GetGlobalRejectedWorkerDispatchCount()
{
	return UE::Finare::NativeTransport::LifecycleDiagnostics::
		GRejectedWorkerDispatchCount.load(std::memory_order_relaxed);
}

int32 FFinareNativeBridgeContext::GetEventSubscriptionCount()
{
	FScopeLock Lock(&BridgeLock);
	return EventSubscriptions.Num();
}

void FFinareNativeBridgeContext::AttachSharedDataPlane(
	FFinareSharedDataPlane* InSharedDataPlane)
{
	check(IsInGameThread());
	FScopeLock Lock(&BridgeLock);
	check(Bridge != nullptr);
	SharedDataPlane = InSharedDataPlane;
}

void FFinareNativeBridgeContext::AttachGameplayDataPlane(
	FFinareGameplayDataPlane* InGameplayDataPlane)
{
	check(IsInGameThread());
	FScopeLock Lock(&BridgeLock);
	check(Bridge != nullptr);
	GameplayDataPlane = InGameplayDataPlane;
}

void FFinareNativeBridgeContext::AttachAsyncService(
	FFinareAsyncService* InAsyncService)
{
	check(IsInGameThread());
	FScopeLock Lock(&BridgeLock);
	check(Bridge != nullptr);
	AsyncService = InAsyncService;
}

bool FFinareNativeBridgeContext::TryRetain()
{
	FScopeLock Lock(&BridgeLock);
	if (Bridge == nullptr)
	{
		return false;
	}
	ReferenceCount.fetch_add(1, std::memory_order_relaxed);
	return true;
}

void FFinareNativeBridgeContext::Release()
{
	const uint32 Previous = ReferenceCount.fetch_sub(1, std::memory_order_acq_rel);
	check(Previous > 0);
	if (Previous == 1)
	{
		delete this;
	}
}

void FFinareNativeBridgeContext::Detach()
{
	check(IsOnOwnerThread());
	SuspendWorkerDispatch();
	TArray<TStrongObjectPtr<UObject>> Subscriptions;
	bool bWasAttached = false;
	{
		FScopeLock Lock(&BridgeLock);
		bWasAttached = Bridge != nullptr;
		for (auto& Entry : CallbackProxies)
		{
			CastChecked<UFinareCallbackProxy>(Entry.Value.Get())->Unbind();
			if (Bridge)
			{
				FFinareObjectHandleResult HandleResult;
				Bridge->GetObjectRegistry().ReleaseObject({Entry.Key}, HandleResult);
			}
		}
		CallbackProxies.Reset();
		for (auto& Entry : CppCallbacks) Entry.Value->Retire();
		CppCallbacks.Reset();
		CallbackScopes.Reset();
		FastBridge.store(nullptr, std::memory_order_release);
		Bridge = nullptr;
		SharedDataPlane = nullptr;
		GameplayDataPlane = nullptr;
		AsyncService = nullptr;
		PendingCallFrameResult.Reset();
		bHasPendingCallFrameResult.store(false, std::memory_order_release);
		CorrelatedResults.Reset();
		CorrelatedResultCount.store(0, std::memory_order_release);
		CorrelatedResultBytes = 0;
		EventSubscriptions.GenerateValueArray(Subscriptions);
		EventSubscriptions.Reset();
	}
	if (bWasAttached)
	{
		if (NativeObjects)
		{
			NativeObjects->Detach();
		}
		UE::Finare::NativeTransport::LifecycleDiagnostics::GAttachedContextCount.fetch_sub(
			1,
			std::memory_order_relaxed);
	}
	for (TStrongObjectPtr<UObject>& Subscription : Subscriptions)
	{
		if (UFinareDelegateProxy* Proxy =
			Cast<UFinareDelegateProxy>(Subscription.Get()))
		{
			Proxy->Unbind();
		}
		Release();
	}
}

bool FFinareNativeBridgeContext::Execute(
	TUniqueFunction<void(FFinareInvocationBridge&)>&& Operation)
{
	if (Finare_IsNativeMemoryBorrowed()) return false;
	if (IsOnOwnerThread())
	{
		FScopeLock Lock(&BridgeLock);
		if (Bridge == nullptr)
		{
			return false;
		}
		Operation(*Bridge);
		return true;
	}
	if (ConstructionThreadId != 0)
	{
		return false;
	}

	TSharedPtr<FPendingGameThreadCall> Pending =
		MakeShared<FPendingGameThreadCall>(MoveTemp(Operation));
	{
		FScopeLock Lock(&BridgeLock);
		if (Bridge == nullptr ||
			!bAcceptWorkerDispatch.load(std::memory_order_acquire))
		{
			return false;
		}
		if (!UE::Finare::NativeTransport::LifecycleDiagnostics::
			TryReserveWorkerDispatch())
		{
			return false;
		}
		ReferenceCount.fetch_add(1, std::memory_order_relaxed);
		PendingGameThreadCalls.Enqueue(Pending);
	}
	Pending->Completion->Wait();
	const bool bExecuted = Pending->bExecuted.load(std::memory_order_acquire);
	Release();
	return bExecuted;
}

bool FFinareNativeBridgeContext::ExecuteGameThreadFast(
	TUniqueFunction<void(FFinareInvocationBridge&)>&& Operation)
{
	if (Finare_IsNativeMemoryBorrowed()) return false;
	if (!IsOnOwnerThread())
	{
		return Execute(MoveTemp(Operation));
	}
	FFinareInvocationBridge* Current =
		FastBridge.load(std::memory_order_acquire);
	if (Current == nullptr)
	{
		return false;
	}
	Operation(*Current);
	return true;
}

bool FFinareNativeBridgeContext::CommitPendingCallFrameResult(
	FPendingCallFrameResult&& LocalPending,
	uint64 CorrelationId)
{
	FScopeLock Lock(&BridgeLock);
	if (Bridge == nullptr)
	{
		return false;
	}
	if (CorrelationId == 0)
	{
		PendingCallFrameResult = MoveTemp(LocalPending);
		bHasPendingCallFrameResult.store(PendingCallFrameResult.bValid, std::memory_order_release);
		return true;
	}
	TSharedPtr<FPendingCallFrameResult> Existing = CorrelatedResults.FindRef(CorrelationId);
	if (Existing)
	{
		if (Existing->bInFlight)
		{
			return false;
		}
		const uint32 PreviousBytes = Existing->EncodedByteCount;
		if (CorrelatedResultBytes - PreviousBytes + LocalPending.EncodedByteCount > MaximumCorrelatedResultBytes)
		{
			CorrelatedResultBytes -= PreviousBytes;
			CorrelatedResults.Remove(CorrelationId);
			CorrelatedResultCount.store(CorrelatedResults.Num(), std::memory_order_release);
			return false;
		}
		CorrelatedResultBytes = CorrelatedResultBytes - PreviousBytes + LocalPending.EncodedByteCount;
		*Existing = MoveTemp(LocalPending);
		return true;
	}
	if (CorrelatedResults.Num() >= MaximumCorrelatedResults ||
		CorrelatedResultBytes + LocalPending.EncodedByteCount > MaximumCorrelatedResultBytes)
	{
		return false;
	}
	CorrelatedResultBytes += LocalPending.EncodedByteCount;
	CorrelatedResults.Add(CorrelationId, MakeShared<FPendingCallFrameResult>(MoveTemp(LocalPending)));
	CorrelatedResultCount.store(CorrelatedResults.Num(), std::memory_order_release);
	return true;
}

bool FFinareNativeBridgeContext::ExecuteCallFrame(
	TUniqueFunction<void(
		FFinareInvocationBridge&,
		FPendingCallFrameResult&)>&& Operation,
	uint64 CorrelationId)
{
	bool bAccepted = true;
	const bool bExecuted = Execute(
		[this, CorrelationId, &bAccepted, Operation = MoveTemp(Operation)](
		FFinareInvocationBridge& CurrentBridge) mutable
		{
			if (CorrelationId == 0)
			{
				Operation(CurrentBridge, PendingCallFrameResult);
				bHasPendingCallFrameResult.store(PendingCallFrameResult.bValid, std::memory_order_release);
				return;
			}
			TSharedPtr<FPendingCallFrameResult> Pending = CorrelatedResults.FindRef(CorrelationId);
			if (!Pending)
			{
				if (CorrelatedResults.Num() >= MaximumCorrelatedResults)
				{
					bAccepted = false;
					return;
				}
				Pending = MakeShared<FPendingCallFrameResult>();
				CorrelatedResults.Add(CorrelationId, Pending);
				CorrelatedResultCount.store(CorrelatedResults.Num(), std::memory_order_release);
			}
			if (Pending->bInFlight)
			{
				bAccepted = false;
				return;
			}
			// Keep the entry stable when a callback reenters and grows the map.
			const uint32 PreviousBytes = Pending->EncodedByteCount;
			Pending->bInFlight = true;
			Operation(CurrentBridge, *Pending);
			Pending->bInFlight = false;
			if (Bridge == nullptr)
			{
				bAccepted = false;
				return; // Detach already cleared the map and accounting.
			}
			CorrelatedResultBytes -= PreviousBytes;
			if (Pending->bValid &&
				CorrelatedResultBytes + Pending->EncodedByteCount <= MaximumCorrelatedResultBytes)
			{
				CorrelatedResultBytes += Pending->EncodedByteCount;
			}
			else
			{
				bAccepted = !Pending->bValid;
				CorrelatedResults.Remove(CorrelationId);
				CorrelatedResultCount.store(CorrelatedResults.Num(), std::memory_order_release);
			}
		});
	return bExecuted && bAccepted;
}

void FFinareNativeBridgeContext::ReleaseCorrelatedResult(uint64 CorrelationId)
{
	Execute([this, CorrelationId](FFinareInvocationBridge&)
	{
		const auto Pending = CorrelatedResults.FindRef(CorrelationId);
		if (Pending && !Pending->bInFlight)
		{
			CorrelatedResultBytes -= Pending->EncodedByteCount;
			CorrelatedResults.Remove(CorrelationId);
			CorrelatedResultCount.store(CorrelatedResults.Num(), std::memory_order_release);
		}
	});
}

bool FFinareNativeBridgeContext::ExecuteNativeObjects(
	TFunctionRef<void(FFinareNativeObjectRegistry&)> Operation)
{
	if (Finare_IsNativeMemoryBorrowed()) return false;
	if (!NativeObjects || !IsInGameThread() || FastBridge.load(std::memory_order_acquire) == nullptr)
	{
		return false;
	}
	Operation(*NativeObjects);
	return true;
}

namespace
{
	EFinareUObjectReferenceStatus ToReferenceStatus(
		const FFinareObjectHandleResult& Result)
	{
		switch (Result.Error)
		{
		case EFinareObjectHandleError::None: return EFinareUObjectReferenceStatus::Success;
		case EFinareObjectHandleError::NotGameThread: return EFinareUObjectReferenceStatus::WrongThread;
		case EFinareObjectHandleError::WorldMismatch: return EFinareUObjectReferenceStatus::WorldMismatch;
		case EFinareObjectHandleError::InvalidHandle: return EFinareUObjectReferenceStatus::InvalidHandle;
		case EFinareObjectHandleError::StaleHandle: return EFinareUObjectReferenceStatus::StaleHandle;
		case EFinareObjectHandleError::InvalidScope: return EFinareUObjectReferenceStatus::InvalidScope;
		default: return EFinareUObjectReferenceStatus::Unavailable;
		}
	}
}

bool FFinareNativeBridgeContext::OpenUObjectReferenceScope(
	uint64& OutScope,
	FFinareObjectHandleResult& OutResult)
{
	OutScope = 0;
	if (!IsInGameThread())
	{
		OutResult.Error = EFinareObjectHandleError::NotGameThread;
		OutResult.Message = TEXT("UObject reference scopes are game-thread-only.");
		return false;
	}
	FFinareInvocationBridge* Current = FastBridge.load(std::memory_order_acquire);
	if (Current == nullptr)
	{
		OutResult.Error = EFinareObjectHandleError::RegistryWorldUnavailable;
		OutResult.Message = TEXT("The UObject reference registry is unavailable.");
		return false;
	}
	return Current->GetObjectRegistry().OpenReferenceScope(OutScope, OutResult);
}

EFinareUObjectReferenceStatus FFinareNativeBridgeContext::CloseUObjectReferenceScope(
	uint64 Scope,
	FFinareObjectHandleResult& OutResult)
{
	if (!IsInGameThread())
	{
		OutResult.Error = EFinareObjectHandleError::NotGameThread;
		OutResult.Message = TEXT("UObject reference scopes are game-thread-only.");
		return EFinareUObjectReferenceStatus::WrongThread;
	}
	FFinareInvocationBridge* Current = FastBridge.load(std::memory_order_acquire);
	if (Current == nullptr)
	{
		OutResult.Error = EFinareObjectHandleError::RegistryWorldUnavailable;
		OutResult.Message = TEXT("The UObject reference registry is unavailable.");
		return EFinareUObjectReferenceStatus::Unavailable;
	}
	Current->GetObjectRegistry().CloseReferenceScope(Scope, OutResult);
	return ToReferenceStatus(OutResult);
}

EFinareUObjectReferenceStatus FFinareNativeBridgeContext::RetainUObjectReference(
	uint64 Scope,
	uint64 Handle,
	FFinareObjectHandleResult& OutResult)
{
	if (!IsInGameThread())
	{
		OutResult.Error = EFinareObjectHandleError::NotGameThread;
		OutResult.Message = TEXT("UObject references are game-thread-only.");
		return EFinareUObjectReferenceStatus::WrongThread;
	}
	FFinareInvocationBridge* Current = FastBridge.load(std::memory_order_acquire);
	if (Current == nullptr)
	{
		OutResult.Error = EFinareObjectHandleError::RegistryWorldUnavailable;
		OutResult.Message = TEXT("The UObject reference registry is unavailable.");
		return EFinareUObjectReferenceStatus::Unavailable;
	}
	Current->GetObjectRegistry().RetainReference(Scope, {Handle}, OutResult);
	return ToReferenceStatus(OutResult);
}

EFinareUObjectReferenceStatus FFinareNativeBridgeContext::ReleaseUObjectReference(
	uint64 Scope,
	uint64 Handle,
	FFinareObjectHandleResult& OutResult)
{
	if (!IsInGameThread())
	{
		OutResult.Error = EFinareObjectHandleError::NotGameThread;
		OutResult.Message = TEXT("UObject references are game-thread-only.");
		return EFinareUObjectReferenceStatus::WrongThread;
	}
	FFinareInvocationBridge* Current = FastBridge.load(std::memory_order_acquire);
	if (Current == nullptr)
	{
		OutResult.Error = EFinareObjectHandleError::RegistryWorldUnavailable;
		OutResult.Message = TEXT("The UObject reference registry is unavailable.");
		return EFinareUObjectReferenceStatus::Unavailable;
	}
	Current->GetObjectRegistry().ReleaseReference(Scope, {Handle}, OutResult);
	return ToReferenceStatus(OutResult);
}

void FFinareNativeBridgeContext::PumpGameThreadCalls()
{
	check(IsInGameThread());
	TSharedPtr<FPendingGameThreadCall> Pending;
	while (PendingGameThreadCalls.Dequeue(Pending))
	{
		UE::Finare::NativeTransport::LifecycleDiagnostics::
			GPendingWorkerDispatchCount.fetch_sub(1, std::memory_order_relaxed);
		{
			FScopeLock Lock(&BridgeLock);
			if (Bridge != nullptr &&
				bAcceptWorkerDispatch.load(std::memory_order_acquire))
			{
				Pending->Operation(*Bridge);
				Pending->bExecuted.store(true, std::memory_order_release);
			}
		}
		Pending->Completion->Trigger();
	}
}

void FFinareNativeBridgeContext::SuspendWorkerDispatch()
{
	check(IsOnOwnerThread());
	bAcceptWorkerDispatch.store(false, std::memory_order_release);
	TSharedPtr<FPendingGameThreadCall> Pending;
	while (PendingGameThreadCalls.Dequeue(Pending))
	{
		UE::Finare::NativeTransport::LifecycleDiagnostics::
			GPendingWorkerDispatchCount.fetch_sub(1, std::memory_order_relaxed);
		Pending->Completion->Trigger();
	}
}

bool FFinareNativeBridgeContext::AcquireTransformSnapshot(
	FFinareSharedSnapshotView& OutView)
{
	if (!IsInGameThread())
	{
		OutView = {};
		return false;
	}
	FScopeLock Lock(&BridgeLock);
	return Bridge != nullptr && SharedDataPlane != nullptr &&
		SharedDataPlane->AcquireTransformSnapshot(OutView);
}

bool FFinareNativeBridgeContext::AcquireGeneratedSnapshot(
	uint64 SchemaId,
	uint32 EntrySize,
	FFinareGeneratedDataView& OutView)
{
	if (!IsInGameThread())
	{
		OutView = {};
		return false;
	}
	FScopeLock Lock(&BridgeLock);
	return Bridge != nullptr && SharedDataPlane != nullptr &&
		SharedDataPlane->AcquireGeneratedSnapshot(SchemaId, EntrySize, OutView);
}

bool FFinareNativeBridgeContext::GetSharedDataTelemetry(
	FFinareSharedDataTelemetry& OutTelemetry)
{
	if (!IsInGameThread())
	{
		OutTelemetry = {};
		return false;
	}
	FScopeLock Lock(&BridgeLock);
	return Bridge != nullptr && SharedDataPlane != nullptr &&
		SharedDataPlane->GetTelemetry(OutTelemetry);
}

bool FFinareNativeBridgeContext::ExecuteGameplayData(
	TFunctionRef<bool(FFinareGameplayDataPlane&)> Operation)
{
	if (!IsInGameThread())
	{
		return false;
	}
	FScopeLock Lock(&BridgeLock);
	return Bridge != nullptr && GameplayDataPlane != nullptr &&
		Operation(*GameplayDataPlane);
}

bool FFinareNativeBridgeContext::ExecuteAsyncService(
	TFunctionRef<bool(FFinareAsyncService&)> Operation)
{
	if (!IsInGameThread())
	{
		return false;
	}
	FScopeLock Lock(&BridgeLock);
	return Bridge != nullptr && AsyncService != nullptr && Operation(*AsyncService);
}


UFunction* UFinareDelegateProxy::FindOrCreateDispatchFunction(
	const UFunction* Signature)
{
	check(IsInGameThread());
	if (Signature == nullptr || Signature->GetReturnProperty() != nullptr)
	{
		return nullptr;
	}

	const uint64 SignatureId = FinareMemberId(
		TCHAR_TO_UTF8(*Signature->GetPathName()));
	const FName FunctionName(*FString::Printf(
		TEXT("FinareEvent_%016llX"),
		static_cast<unsigned long long>(SignatureId)));
	UClass* ProxyClass = StaticClass();
	if (UFunction* Existing = ProxyClass->FindFunctionByName(
		FunctionName,
		EIncludeSuperFlag::ExcludeSuper))
	{
		return Existing->IsSignatureCompatibleWith(Signature) ? Existing : nullptr;
	}

	UFunction* Function = NewObject<UFunction>(
		ProxyClass,
		FunctionName,
		RF_Public | RF_Transient);
	Function->FunctionFlags = FUNC_Native | FUNC_Public;
	FField::FLinkedListBuilder PropertyListBuilder(&Function->ChildProperties);
	for (TFieldIterator<FProperty> It(Signature, EFieldIteratorFlags::ExcludeSuper); It; ++It)
	{
		const FProperty* Parameter = *It;
		if (!Parameter->HasAnyPropertyFlags(CPF_Parm))
		{
			continue;
		}
		FProperty* Clone = CastFieldChecked<FProperty>(
			FField::Duplicate(Parameter, Function, Parameter->GetFName()));
		Clone->Next = nullptr;
		PropertyListBuilder.AppendNoTerminate(*Clone);
	}
	Function->StaticLink(true);
	Function->SetNativeFunc(&UFinareDelegateProxy::execDispatch);
	ProxyClass->AddFunctionToFunctionMap(Function, FunctionName);
	return Function->IsSignatureCompatibleWith(Signature) ? Function : nullptr;
}

bool UFinareDelegateProxy::Bind(
	FFinareNativeBridgeContext* InContext,
	uint64 InSubscriptionId,
	FFinareObjectHandle InSourceHandle,
	uint64 InEventId,
	UObject* InSource,
	const FMulticastDelegateProperty* InProperty,
	FFinareNativeEventCallback InCallback,
	void* InUserData)
{
	check(IsInGameThread());
	if (Context != nullptr || InContext == nullptr || InSubscriptionId == 0 ||
		InSourceHandle.IsNull() || InEventId == 0 || InSource == nullptr ||
		InProperty == nullptr || InProperty->SignatureFunction == nullptr ||
		InCallback == nullptr)
	{
		return false;
	}

	UFunction* Function = FindOrCreateDispatchFunction(InProperty->SignatureFunction);
	if (Function == nullptr)
	{
		return false;
	}

	FScriptDelegate Delegate;
	Delegate.BindUFunction(this, Function->GetFName());
	InProperty->AddDelegate(Delegate, InSource);

	Context = InContext;
	SubscriptionId = InSubscriptionId;
	SourceHandle = InSourceHandle;
	EventId = InEventId;
	Source = InSource;
	Property = InProperty;
	BoundDelegate = MoveTemp(Delegate);
	Callback = InCallback;
	UserData = InUserData;
	return true;
}

void UFinareDelegateProxy::Unbind()
{
	check(IsInGameThread());
	if (Property != nullptr)
	{
		if (UObject* SourceObject = Source.Get())
		{
			Property->RemoveDelegate(BoundDelegate, SourceObject);
		}
	}
	Context = nullptr;
	SubscriptionId = 0;
	SourceHandle = {};
	EventId = 0;
	Source.Reset();
	Property = nullptr;
	BoundDelegate.Unbind();
	Callback = nullptr;
	UserData = nullptr;
}

DEFINE_FUNCTION(UFinareDelegateProxy::execDispatch)
{
	UFinareDelegateProxy* Proxy = CastChecked<UFinareDelegateProxy>(Context);
	Proxy->Dispatch(Stack.Node, Stack.Locals);
}

void UFinareDelegateProxy::Dispatch(
	const UFunction* DispatchFunction,
	const void* ParameterMemory)
{
	using namespace UE::Finare::NativeTransport::Private;
	check(IsInGameThread());
	FFinareNativeBridgeContext* EventContext = Context;
	FFinareNativeEventCallback EventCallback = Callback;
	void* EventUserData = UserData;
	const uint64 LocalSubscriptionId = SubscriptionId;
	const FFinareObjectHandle LocalSourceHandle = SourceHandle;
	const uint64 LocalEventId = EventId;
	if (EventContext == nullptr || EventCallback == nullptr ||
		DispatchFunction == nullptr ||
		(DispatchFunction->ParmsSize > 0 && ParameterMemory == nullptr) ||
		!EventContext->TryRetain())
	{
		return;
	}
	ON_SCOPE_EXIT
	{
		EventContext->Release();
	};

	TArray<FFinareValue> Arguments;
	FFinareInvocationResult Result;
	const bool bRead = EventContext->Execute(
		[&](FFinareInvocationBridge& Bridge)
		{
			Bridge.ReadDelegateArguments(
				DispatchFunction,
				ParameterMemory,
				Arguments,
				Result);
		});
	if (!bRead || !Result.IsSuccess())
	{
		UE_LOG(
			LogTemp,
			Error,
			TEXT("Finare event argument marshalling failed: %s"),
			*Result.Message);
		return;
	}

	ON_SCOPE_EXIT
	{
		EventContext->Execute(
			[&](FFinareInvocationBridge& Bridge)
			{
				Bridge.ReleaseEventArguments(Arguments);
			});
	};

	TArray<FFinareNativeValue> NativeArguments;
	NativeArguments.SetNum(Arguments.Num());
	TArray<uint8> ByteBuffer;
	bool bEncoded = false;
	uint32 ByteCount = 0;
	constexpr uint32 MaximumByteCapacity = 16u * 1024u * 1024u;
	for (uint32 Capacity = 4096; Capacity <= MaximumByteCapacity; Capacity *= 2)
	{
		ByteBuffer.SetNumUninitialized(static_cast<int32>(Capacity));
		FFinareNativeCallFrame EncodingFrame;
		EncodingFrame.ByteBuffer = ByteBuffer.GetData();
		EncodingFrame.ByteCapacity = Capacity;
		ByteCount = 0;
		bEncoded = true;
		for (int32 Index = 0; Index < Arguments.Num(); ++Index)
		{
			if (!EncodeNativeValue(
				Arguments[Index],
				EncodingFrame,
				NativeArguments[Index],
				ByteCount))
			{
				bEncoded = false;
				break;
			}
		}
		if (bEncoded)
		{
			break;
		}
	}
	if (!bEncoded)
	{
		UE_LOG(LogTemp, Error, TEXT("Finare event payload exceeded the ABI v4 limit."));
		return;
	}

	FFinareNativeEventFrame Frame;
	Frame.FrameSize = sizeof(Frame);
	Frame.SubscriptionId = LocalSubscriptionId;
	Frame.Source = LocalSourceHandle.Value;
	Frame.EventId = LocalEventId;
	Frame.Arguments = NativeArguments.GetData();
	Frame.ArgumentCount = static_cast<uint32>(NativeArguments.Num());
	Frame.ByteBuffer = ByteCount > 0 ? ByteBuffer.GetData() : nullptr;
	Frame.ByteCount = ByteCount;
	EventCallback(EventUserData, &Frame);
}

bool FFinareNativeBridgeContext::SubscribeEvent(
	FFinareObjectHandle Source,
	uint64 EventId,
	const FString& EventPath,
	FFinareNativeEventCallback Callback,
	void* UserData,
	uint64& OutSubscriptionId)
{
	check(IsInGameThread());
	OutSubscriptionId = 0;
	if (Source.IsNull() || EventId == 0 || EventPath.IsEmpty() || Callback == nullptr ||
		!TryRetain())
	{
		return false;
	}

	bool bBound = false;
	{
		FScopeLock Lock(&BridgeLock);
		if (Bridge != nullptr)
		{
			UObject* SourceObject = nullptr;
			const FMulticastDelegateProperty* DelegateProperty = nullptr;
			FFinareInvocationResult Result;
			if (Bridge->ResolveMulticastDelegate(
				Source,
				EventPath,
				SourceObject,
				DelegateProperty,
				Result))
			{
				uint64 CandidateId = NextEventSubscriptionId++;
				if (CandidateId == 0)
				{
					CandidateId = NextEventSubscriptionId++;
				}
				TStrongObjectPtr<UObject> Proxy(NewObject<UFinareDelegateProxy>());
				if (CastChecked<UFinareDelegateProxy>(Proxy.Get())->Bind(
					this,
					CandidateId,
					Source,
					EventId,
					SourceObject,
					DelegateProperty,
					Callback,
					UserData))
				{
					EventSubscriptions.Add(CandidateId, MoveTemp(Proxy));
					OutSubscriptionId = CandidateId;
					bBound = true;
				}
			}
			else
			{
				UE_LOG(LogTemp, Error, TEXT("%s"), *Result.Message);
			}
		}
	}
	if (!bBound)
	{
		Release();
	}
	return bBound;
}

bool FFinareNativeBridgeContext::UnsubscribeEvent(uint64 SubscriptionId)
{
	check(IsInGameThread());
	TStrongObjectPtr<UObject> Subscription;
	{
		FScopeLock Lock(&BridgeLock);
		if (!EventSubscriptions.RemoveAndCopyValue(SubscriptionId, Subscription))
		{
			return false;
		}
	}
	CastChecked<UFinareDelegateProxy>(Subscription.Get())->Unbind();
	Release();
	return true;
}
