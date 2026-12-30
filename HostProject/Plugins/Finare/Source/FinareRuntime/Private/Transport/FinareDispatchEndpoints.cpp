#include "Transport/FinareNativeTransportInternal.h"
#include "FinareGeneratedThunkRegistry.h"
#include "Containers/StringConv.h"

namespace UE::Finare::NativeTransport::Private
{
	bool PreflightCallFrameResult(
		FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount,
		EFinareValueKind ExpectedKind,
		uint64 ExpectedTypeId)
	{
		const uint32 ExpectedResultCount =
			ExpectedKind == EFinareValueKind::Void ? 0u : 1u;
		if (Frame.ResultCount != ExpectedResultCount ||
			Frame.ResultCapacity < ExpectedResultCount ||
			(ExpectedResultCount > 0 && Frame.Results == nullptr))
		{
			FailInvalidCallFrame(&Frame, EntryByteCount);
			return false;
		}
		if (ExpectedResultCount == 0)
		{
			return true;
		}
		if (!ValidateCallFrameResultDescriptor(Frame.Results[0], ExpectedKind, ExpectedTypeId))
		{
			FailInvalidCallFrame(&Frame, EntryByteCount);
			return false;
		}
		const uint32 RequiredBytes = EntryByteCount +
			(ExpectedKind == EFinareValueKind::Transform ? NativeTransformByteSize : 0u);
		if (RequiredBytes > Frame.ByteCapacity)
		{
			ResetCallFrameOutput(Frame, EntryByteCount);
			Frame.RequiredResultCapacity = ExpectedResultCount;
			Frame.RequiredByteCapacity = RequiredBytes;
			Frame.Status = EFinareNativeCallStatus::BufferTooSmall;
			return false;
		}
		return true;
	}

	void DispatchReadPropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateCallFrame(Frame, 0, 1, EntryByteCount))
		{
			return;
		}
		EFinareValueKind ExpectedKind;
		uint64 ExpectedTypeId = 0;
		if (!FFinareGeneratedThunkRegistry::DescribeReadResult(
			MemberId, ExpectedKind, ExpectedTypeId))
		{
			bool bFastHandled = false;
			bool bFastSucceeded = false;
			FFinareInvocationResult FastResult;
			FFinareValue ReflectedValue;
			bool bReflectedRead = false;
			const bool bExecuted = Context != nullptr &&
				static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
					[&](FFinareInvocationBridge& Bridge)
					{
						if (Frame->ResultCount == 1 && Frame->ResultCapacity >= 1 && Frame->Results != nullptr)
						{
							bFastSucceeded = Bridge.TryReadPropertyByIdFast(
								{Target}, MemberId, *Frame, EntryByteCount, bFastHandled, FastResult);
							if (bFastHandled)
							{
								return;
							}
						}
						bReflectedRead = Bridge.ReadPropertyById({Target}, MemberId, ReflectedValue, FastResult);
					});
			if (!bExecuted)
			{
				ResetCallFrameOutput(*Frame, EntryByteCount);
				Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
				return;
			}
			if (bFastHandled)
			{
				if (!bFastSucceeded)
				{
					FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
					return;
				}
				Frame->RequiredResultCapacity = 0;
				Frame->RequiredByteCapacity = 0;
				Frame->InvocationError = 0;
				Frame->HandleError = 0;
				Frame->ErrorMessageOffset = 0;
				Frame->ErrorMessageLength = 0;
				Frame->ResultCount = 1;
				Frame->Status = EFinareNativeCallStatus::Success;
				return;
			}
			if (!bReflectedRead)
			{
				FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
				return;
			}
			NormalizeReflectedFrameValue(ReflectedValue);
			ExpectedKind = ReflectedValue.Kind;
			ExpectedTypeId = ReflectedValue.TypeIdValue;
			EFinareNativeValueKind SupportedKind;
			if (!ToNativeValueKind(ExpectedKind, SupportedKind))
			{
				FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
				return;
			}
			if (!PreflightCallFrameResult(*Frame, EntryByteCount, ExpectedKind, ExpectedTypeId))
			{
				return;
			}
			uint32 RequiredByteCapacity = EntryByteCount;
			if (!MeasureNativeValue(ReflectedValue, RequiredByteCapacity))
			{
				FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
				return;
			}
			if (RequiredByteCapacity > Frame->ByteCapacity)
			{
				ResetCallFrameOutput(*Frame, EntryByteCount);
				Frame->RequiredResultCapacity = 1;
				Frame->RequiredByteCapacity = RequiredByteCapacity;
				Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
				return;
			}
			ResetCallFrameOutput(*Frame, EntryByteCount);
			uint32 ByteCursor = EntryByteCount;
			if (!EncodeNativeValue(ReflectedValue, *Frame, Frame->Results[0], ByteCursor))
			{
				FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
				return;
			}
			Frame->ResultCount = 1;
			Frame->ByteCount = ByteCursor;
			Frame->Status = EFinareNativeCallStatus::Success;
			return;
		}
		EFinareNativeValueKind SupportedKind;
		if (!ToNativeValueKind(ExpectedKind, SupportedKind))
		{
			FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
			return;
		}
		if (!PreflightCallFrameResult(*Frame, EntryByteCount, ExpectedKind, ExpectedTypeId))
		{
			return;
		}
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					FFinareInvocationResult Result;
					bool bDirectHandled = false;
					FFinareObjectHandleResult HandleResult;
					UObject* DirectTarget = Bridge.GetObjectRegistry().ResolveObject({Target}, HandleResult);
					if (DirectTarget != nullptr && HandleResult.IsSuccess())
					{
						const bool bDirectOk = FFinareGeneratedThunkRegistry::ReadPropertyDirect(
							DirectTarget,
							Bridge.GetObjectRegistry(),
							MemberId,
							*Frame,
							EntryByteCount,
							bDirectHandled,
							Result);
						if (bDirectHandled)
						{
							if (!bDirectOk)
							{
								FailCallFrameInvocation(*Frame, EntryByteCount, Result);
								return;
							}
							Frame->RequiredResultCapacity = 0;
							Frame->RequiredByteCapacity = 0;
							Frame->InvocationError = 0;
							Frame->HandleError = 0;
							Frame->ErrorMessageOffset = 0;
							Frame->ErrorMessageLength = 0;
							Frame->ResultCount = 1;
							Frame->Status = EFinareNativeCallStatus::Success;
							return;
						}
					}
					FFinareValue Value;
					if (!Bridge.ReadPropertyById({Target}, MemberId, Value, Result))
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					uint32 RequiredByteCapacity = EntryByteCount;
					if (!MeasureNativeValue(Value, RequiredByteCapacity))
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					if (RequiredByteCapacity > Frame->ByteCapacity)
					{
						ResetCallFrameOutput(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = 1;
						Frame->RequiredByteCapacity = RequiredByteCapacity;
						Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
						return;
					}
					ResetCallFrameOutput(*Frame, EntryByteCount);
					uint32 ByteCursor = EntryByteCount;
					if (!EncodeNativeValue(Value, *Frame, Frame->Results[0], ByteCursor))
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					Frame->ResultCount = 1;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatus::Success;
				});
		if (!bExecuted)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
		}
	}

	void DispatchWritePropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateCallFrame(Frame, 1, 0, EntryByteCount))
		{
			return;
		}
		bool bFastHandled = false;
		bool bFastSucceeded = false;
		FFinareInvocationResult FastResult;
		{
			EFinareValueKind ThunkKind;
			uint64 ThunkTypeId = 0;
			if (!FFinareGeneratedThunkRegistry::DescribeReadResult(MemberId, ThunkKind, ThunkTypeId))
			{
				const bool bExecuted = Context != nullptr &&
					static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
						[&](FFinareInvocationBridge& Bridge)
						{
							bFastSucceeded = Bridge.TryWritePropertyByIdFast(
								{Target}, MemberId, *Frame, EntryByteCount, bFastHandled, FastResult);
						});
				if (!bExecuted)
				{
					ResetCallFrameOutput(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
					return;
				}
				if (bFastHandled)
				{
					if (!bFastSucceeded)
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
						return;
					}
					Frame->RequiredResultCapacity = 0;
					Frame->RequiredByteCapacity = 0;
					Frame->InvocationError = 0;
					Frame->HandleError = 0;
					Frame->ErrorMessageOffset = 0;
					Frame->ErrorMessageLength = 0;
					Frame->ByteCount = EntryByteCount;
					Frame->Status = EFinareNativeCallStatus::Success;
					return;
				}
			}
			else
			{
				const bool bDirectExecuted = Context != nullptr &&
					static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
						[&](FFinareInvocationBridge& Bridge)
						{
							FFinareObjectHandleResult HandleResult;
							UObject* DirectTarget = Bridge.GetObjectRegistry().ResolveObject({Target}, HandleResult);
							if (DirectTarget != nullptr && HandleResult.IsSuccess())
							{
								bFastSucceeded = FFinareGeneratedThunkRegistry::WritePropertyDirect(
									DirectTarget,
									Bridge.GetObjectRegistry(),
									MemberId,
									*Frame,
									EntryByteCount,
									bFastHandled,
									FastResult);
							}
						});
				if (!bDirectExecuted)
				{
					ResetCallFrameOutput(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
					return;
				}
				if (bFastHandled)
				{
					if (!bFastSucceeded)
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
						return;
					}
					Frame->RequiredResultCapacity = 0;
					Frame->RequiredByteCapacity = 0;
					Frame->InvocationError = 0;
					Frame->HandleError = 0;
					Frame->ErrorMessageOffset = 0;
					Frame->ErrorMessageLength = 0;
					Frame->ByteCount = EntryByteCount;
					Frame->Status = EFinareNativeCallStatus::Success;
					return;
				}
			}
		}
		FFinareValue Value;
		if (!DecodeNativeValue(Frame->Arguments[0], *Frame, EntryByteCount, Value))
		{
			FailInvalidCallFrame(Frame, EntryByteCount);
			return;
		}
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					FFinareInvocationResult Result;
					if (!Bridge.WritePropertyById({Target}, MemberId, Value, Result))
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					ResetCallFrameOutput(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatus::Success;
				});
		if (!bExecuted)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
		}
	}

	void DispatchInvokeByIdCore(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrame* Frame,
		uint64 CorrelationId)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (Frame == nullptr || Frame->ArgumentCount > 64)
		{
			FailInvalidCallFrame(Frame, EntryByteCount);
			return;
		}
		const uint32 ParentFlag =
			static_cast<uint32>(EFinareNativeCallFrameFlags::BlueprintParent);
		const bool bParentCall = Frame->Flags == ParentFlag;
		if (Frame->Flags != 0 && Frame->Flags != ParentFlag)
		{
			FailInvalidCallFrame(Frame, EntryByteCount);
			return;
		}
		if (bParentCall && CorrelationId == 0)
		{
			FFinareInvocationResult Result;
			Result.Error = EFinareInvocationError::FunctionNotCallable;
			Result.Message = TEXT("Blueprint parent calls require a correlated ABI v3 invocation.");
			FailCallFrameInvocation(*Frame, EntryByteCount, Result);
			return;
		}
		TArray<FFinareValue> ReflectedDescriptors;
		bool bReflected = false;
		uint32 ExpectedResultCount = 0;
		if (bParentCall)
		{
			ExpectedResultCount = Frame->ResultCount;
		}
		else if (FFinareGeneratedThunkRegistry::DescribeInvokeResultCount(MemberId, ExpectedResultCount))
		{
			if ((Context == nullptr ||
					!static_cast<FFinareNativeBridgeContext*>(Context)->HasPendingCallFrameResult(CorrelationId)) &&
				ValidateCallFrame(Frame, Frame->ArgumentCount, ExpectedResultCount, EntryByteCount))
			{
				bool bDirectHandled = false;
				bool bDirectSucceeded = false;
				bool bDirectOverflow = false;
				FFinareValue OverflowReturnValue;
				FFinareInvocationResult DirectResult;
				const bool bDirectExecuted = Context != nullptr &&
					static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteCallFrameFast(
						[&](FFinareInvocationBridge& Bridge,
						    FFinareNativeBridgeContext::FPendingCallFrameResult& Pending)
						{
							FFinareObjectHandleResult HandleResult;
							UObject* DirectTarget = Bridge.GetObjectRegistry().ResolveObject({Target}, HandleResult);
							if (DirectTarget == nullptr || !HandleResult.IsSuccess())
							{
								return;
							}
							bDirectSucceeded = FFinareGeneratedThunkRegistry::InvokeDirect(
								DirectTarget,
								Bridge.GetObjectRegistry(),
								MemberId,
								*Frame,
								EntryByteCount,
								bDirectHandled,
								bDirectOverflow,
								OverflowReturnValue,
								DirectResult);
							if (!bDirectHandled)
							{
								return;
							}
							if (!bDirectSucceeded)
							{
								FailCallFrameInvocation(*Frame, EntryByteCount, DirectResult);
								return;
							}
							if (bDirectOverflow)
							{
								uint32 MeasuredByteCapacity = EntryByteCount;
								if (!MeasureNativeValue(OverflowReturnValue, MeasuredByteCapacity))
								{
									Pending.Reset();
									FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
									return;
								}
								if (MeasuredByteCapacity > Frame->ByteCapacity)
								{
									Pending.bValid = true;
									Pending.Operation = 2;
									Pending.Target = Target;
									Pending.MemberId = MemberId;
									Pending.RequestHash = HashCallFrameRequest(*Frame, EntryByteCount);
									Pending.EncodedByteCount = MeasuredByteCapacity;
									Pending.ReturnValue = MoveTemp(OverflowReturnValue);
									Pending.OutputValues.Reset();
									ResetCallFrameOutput(*Frame, EntryByteCount);
									Frame->RequiredResultCapacity = 1;
									Frame->RequiredByteCapacity = MeasuredByteCapacity;
									Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
									return;
								}
								ResetCallFrameOutput(*Frame, EntryByteCount);
								uint32 ByteCursor = EntryByteCount;
								if (!EncodeNativeValue(OverflowReturnValue, *Frame, Frame->Results[0], ByteCursor))
								{
									Pending.Reset();
									FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
									return;
								}
								Pending.Reset();
								Frame->ResultCount = 1;
								Frame->ByteCount = ByteCursor;
								Frame->Status = EFinareNativeCallStatus::Success;
								return;
							}
							Pending.Reset();
							Frame->RequiredResultCapacity = 0;
							Frame->RequiredByteCapacity = 0;
							Frame->InvocationError = 0;
							Frame->HandleError = 0;
							Frame->ErrorMessageOffset = 0;
							Frame->ErrorMessageLength = 0;
							Frame->Status = EFinareNativeCallStatus::Success;
						},
						CorrelationId);
				if (!bDirectExecuted)
				{
					ResetCallFrameOutput(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
					return;
				}
				if (bDirectHandled)
				{
					return;
				}
			}
		}
		else
		{
			if ((Context == nullptr ||
					!static_cast<FFinareNativeBridgeContext*>(Context)->HasPendingCallFrameResult(CorrelationId)) &&
				ValidateCallFrame(Frame, Frame->ArgumentCount, Frame->ResultCount, EntryByteCount))
			{
				bool bFastHandled = false;
				bool bFastSucceeded = false;
				bool bFastOverflow = false;
				FFinareValue OverflowReturnValue;
				FFinareInvocationResult FastResult;
				const bool bFastExecuted = Context != nullptr &&
					static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteCallFrameFast(
						[&](FFinareInvocationBridge& Bridge,
						    FFinareNativeBridgeContext::FPendingCallFrameResult& Pending)
						{
							bFastSucceeded = Bridge.TryInvokeCallFrameByIdFast(
								{Target},
								MemberId,
								*Frame,
								EntryByteCount,
								bFastHandled,
								bFastOverflow,
								OverflowReturnValue,
								FastResult);
							if (!bFastHandled)
							{
								return;
							}
							if (!bFastSucceeded)
							{
								FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
								return;
							}
							if (bFastOverflow)
							{
								uint32 MeasuredByteCapacity = EntryByteCount;
								if (!MeasureNativeValue(OverflowReturnValue, MeasuredByteCapacity))
								{
									Pending.Reset();
									FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
									return;
								}
								if (MeasuredByteCapacity > Frame->ByteCapacity)
								{
									Pending.bValid = true;
									Pending.Operation = 2;
									Pending.Target = Target;
									Pending.MemberId = MemberId;
									Pending.RequestHash = HashCallFrameRequest(*Frame, EntryByteCount);
									Pending.EncodedByteCount = MeasuredByteCapacity;
									Pending.ReturnValue = MoveTemp(OverflowReturnValue);
									Pending.OutputValues.Reset();
									ResetCallFrameOutput(*Frame, EntryByteCount);
									Frame->RequiredResultCapacity = 1;
									Frame->RequiredByteCapacity = MeasuredByteCapacity;
									Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
									return;
								}
								ResetCallFrameOutput(*Frame, EntryByteCount);
								uint32 ByteCursor = EntryByteCount;
								if (!EncodeNativeValue(OverflowReturnValue, *Frame, Frame->Results[0], ByteCursor))
								{
									Pending.Reset();
									FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
									return;
								}
								Pending.Reset();
								Frame->ResultCount = 1;
								Frame->ByteCount = ByteCursor;
								Frame->Status = EFinareNativeCallStatus::Success;
								return;
							}
							Pending.Reset();
							Frame->RequiredResultCapacity = 0;
							Frame->RequiredByteCapacity = 0;
							Frame->InvocationError = 0;
							Frame->HandleError = 0;
							Frame->ErrorMessageOffset = 0;
							Frame->ErrorMessageLength = 0;
							Frame->Status = EFinareNativeCallStatus::Success;
						},
						CorrelationId);
				if (!bFastExecuted)
				{
					ResetCallFrameOutput(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
					return;
				}
				if (bFastHandled)
				{
					return;
				}
			}
			FFinareInvocationResult Result;
			const bool bExecuted = Context != nullptr &&
				static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast([&](FFinareInvocationBridge& Bridge)
				{
					bReflected = Bridge.DescribeReflectedInvocation({Target}, MemberId, ReflectedDescriptors, Result);
				});
			if (!bExecuted || !bReflected)
			{
				if (!bExecuted) Result.Error = EFinareInvocationError::InvalidMemberPath;
				FailCallFrameInvocation(*Frame, EntryByteCount, Result);
				return;
			}
			ExpectedResultCount = ReflectedDescriptors.Num();
		}
		if (ExpectedResultCount > 64)
		{
			FFinareInvocationResult Result;
			Result.Error = EFinareInvocationError::InvalidMemberPath;
			FailCallFrameInvocation(*Frame, EntryByteCount, Result);
			return;
		}
		if (!ValidateCallFrame(
			Frame,
			Frame->ArgumentCount,
			ExpectedResultCount,
			EntryByteCount,
			bParentCall
				? EFinareNativeCallFrameFlags::BlueprintParent
				: EFinareNativeCallFrameFlags::None))
		{
			return;
		}
		uint32 RequiredByteCapacity = EntryByteCount;
		bool bRequiresRequestHash = false;
		bool bHasBinaryPayload = false;
		uint64 BinaryInputBytes = 0;
		for (uint32 Index = 0; Index < Frame->ArgumentCount; ++Index)
		{
			const auto& Argument = Frame->Arguments[Index];
			if (Argument.Kind != EFinareNativeValueKind::ByteBuffer)
			{
				continue;
			}
			bHasBinaryPayload = true;
			// Check before decoding: repeated offsets must not amplify allocation.
			if (Argument.Payload1 > FFinareByteBuffer::MaximumLength ||
				EntryByteCount > FFinareByteBuffer::MaximumCallBytes ||
				BinaryInputBytes + Argument.Payload1 > FFinareByteBuffer::MaximumCallBytes)
			{
				FailInvalidCallFrame(Frame, EntryByteCount);
				return;
			}
			BinaryInputBytes += Argument.Payload1;
		}
		for (uint32 ResultIndex = 0;
		     ResultIndex < ExpectedResultCount && !bParentCall;
		     ++ResultIndex)
		{
			EFinareValueKind ExpectedKind;
			uint64 ExpectedTypeId = 0;
			if (bReflected)
			{
				ExpectedKind = ReflectedDescriptors[ResultIndex].Kind;
				ExpectedTypeId = ReflectedDescriptors[ResultIndex].TypeIdValue;
			}
			else if (!FFinareGeneratedThunkRegistry::DescribeInvokeResult(
				MemberId, ResultIndex, ExpectedKind, ExpectedTypeId))
			{
				FailInvalidCallFrame(Frame, EntryByteCount);
				return;
			}
			EFinareNativeValueKind SupportedKind;
			if (!ToNativeValueKind(ExpectedKind, SupportedKind))
			{
				FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
				return;
			}
			if (!ValidateCallFrameResultDescriptor(
				Frame->Results[ResultIndex], ExpectedKind, ExpectedTypeId))
			{
				FailInvalidCallFrame(Frame, EntryByteCount);
				return;
			}
			bHasBinaryPayload |= ExpectedKind == EFinareValueKind::ByteBuffer;
			if (ExpectedKind == EFinareValueKind::Transform)
			{
				if (RequiredByteCapacity > MAX_uint32 - NativeTransformByteSize)
				{
					FailInvalidCallFrame(Frame, EntryByteCount);
					return;
				}
				RequiredByteCapacity += NativeTransformByteSize;
			}
			else if (
				ExpectedKind == EFinareValueKind::Name ||
				ExpectedKind == EFinareValueKind::String ||
				ExpectedKind == EFinareValueKind::Text ||
				ExpectedKind == EFinareValueKind::Struct ||
				ExpectedKind == EFinareValueKind::Array ||
				ExpectedKind == EFinareValueKind::Set ||
				ExpectedKind == EFinareValueKind::Map ||
				ExpectedKind == EFinareValueKind::ByteBuffer)
			{
				bRequiresRequestHash = true;
			}
		}
		if (RequiredByteCapacity > Frame->ByteCapacity)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->RequiredResultCapacity = ExpectedResultCount;
			Frame->RequiredByteCapacity = RequiredByteCapacity;
			Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
			return;
		}
		TArray<FFinareValue, TInlineAllocator<8>> Arguments;
		Arguments.Reserve(Frame->ArgumentCount);
		for (uint32 Index = 0; Index < Frame->ArgumentCount && !bParentCall; ++Index)
		{
			FFinareValue Value;
			if (!DecodeNativeValue(Frame->Arguments[Index], *Frame, EntryByteCount, Value))
			{
				FailInvalidCallFrame(Frame, EntryByteCount);
				return;
			}
			Arguments.Add(MoveTemp(Value));
		}
		const uint64 RequestHash = bParentCall || bRequiresRequestHash
			                           ? HashCallFrameRequest(*Frame, EntryByteCount)
			                           : 0;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteCallFrame(
				[&](FFinareInvocationBridge& Bridge,
				    FFinareNativeBridgeContext::FPendingCallFrameResult& Pending)
				{
					FFinareValue ReturnValue;
					TArray<FFinareValue> OutputValues;
					FFinareInvocationResult Result;
					const uint8 ExpectedOperation = bParentCall ? 3 : 2;
					const bool bUsePending = Pending.bValid &&
						Pending.Operation == ExpectedOperation &&
						Pending.Target == Target && Pending.MemberId == MemberId &&
						Pending.RequestHash == RequestHash;
					if (CorrelationId != 0 && Pending.bValid && !bUsePending)
					{
						FailInvalidCallFrame(Frame, EntryByteCount);
						return; // An identity cannot be reused for a different pending request.
					}
					if (bParentCall)
					{
						auto PublishParentResult = [&](
							const TArray<uint8>& ResultCells,
							const TArray<uint8>& Arena)
						{
							const uint32 CellBytes = ExpectedResultCount *
								sizeof(FFinareNativeValue);
							if (ResultCells.Num() != static_cast<int32>(CellBytes) ||
								Arena.Num() < static_cast<int32>(EntryByteCount) ||
								Arena.Num() > static_cast<int32>(FFinareByteBuffer::MaximumCallBytes))
							{
								Pending.Reset();
								FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
								return;
							}
							if (CellBytes > 0)
							{
								FMemory::Memcpy(
									Frame->Results,
									ResultCells.GetData(),
									CellBytes);
							}
							const uint32 PublishedByteCount = Arena.Num();
							if (PublishedByteCount > 0)
							{
								FMemory::Memcpy(
									Frame->ByteBuffer,
									Arena.GetData(),
									PublishedByteCount);
							}
							Pending.Reset();
							ResetCallFrameOutput(*Frame, EntryByteCount);
							Frame->ResultCount = ExpectedResultCount;
							Frame->ByteCount = PublishedByteCount;
							Frame->Status = EFinareNativeCallStatus::Success;
						};

						if (bUsePending)
						{
							if (Pending.ParentArena.Num() > static_cast<int32>(Frame->ByteCapacity))
							{
								ResetCallFrameOutput(*Frame, EntryByteCount);
								Frame->RequiredResultCapacity = ExpectedResultCount;
								Frame->RequiredByteCapacity = Pending.ParentArena.Num();
								Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
								return;
							}
							PublishParentResult(Pending.ParentResultCells, Pending.ParentArena);
							return;
						}

						Pending.Reset();
						FFinareParentCallResult ParentResult;
						if (!Bridge.InvokeParentById(
							{Target},
							MemberId,
							*Frame,
							EntryByteCount,
							ParentResult,
							Result))
						{
							FailCallFrameInvocation(*Frame, EntryByteCount, Result);
							return;
						}
						if (ParentResult.ResultCells.Num() != static_cast<int32>(
								ExpectedResultCount * sizeof(FFinareNativeValue)) ||
							ParentResult.Arena.Num() < static_cast<int32>(EntryByteCount))
						{
							FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
							return;
						}
						if (ParentResult.Arena.Num() > static_cast<int32>(Frame->ByteCapacity))
						{
							Pending.bValid = true;
							Pending.Operation = ExpectedOperation;
							Pending.Target = Target;
							Pending.MemberId = MemberId;
							Pending.RequestHash = RequestHash;
							Pending.EncodedByteCount = ParentResult.Arena.Num();
							Pending.ParentResultCells = MoveTemp(ParentResult.ResultCells);
							Pending.ParentArena = MoveTemp(ParentResult.Arena);
							ResetCallFrameOutput(*Frame, EntryByteCount);
							Frame->RequiredResultCapacity = ExpectedResultCount;
							Frame->RequiredByteCapacity = Pending.EncodedByteCount;
							Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
							return;
						}
						PublishParentResult(ParentResult.ResultCells, ParentResult.Arena);
						return;
					}
					if (bUsePending)
					{
						ReturnValue = Pending.ReturnValue;
						OutputValues = Pending.OutputValues;
					}
					else
					{
						Pending.Reset();
						if (!Bridge.InvokeById(
							{Target},
							MemberId,
							Arguments,
							ReturnValue,
							OutputValues,
							Result))
						{
							FailCallFrameInvocation(*Frame, EntryByteCount, Result);
							return;
						}
					}
					const uint32 ProducedResultCount =
						// Reflected soft references share the v3 string representation.
						(ReturnValue.Kind == EFinareValueKind::Void ? 0u : 1u) +
						static_cast<uint32>(OutputValues.Num());
					if (bReflected)
					{
						NormalizeReflectedFrameValue(ReturnValue);
						for (auto& Value : OutputValues) NormalizeReflectedFrameValue(Value);
					}
					if (ProducedResultCount != ExpectedResultCount)
					{
						Pending.Reset();
						Result.Error = EFinareInvocationError::UnsupportedParameter;
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					uint32 MeasuredByteCapacity = EntryByteCount;
					bool bMeasured = ReturnValue.Kind == EFinareValueKind::Void ||
						MeasureNativeValue(ReturnValue, MeasuredByteCapacity);
					for (const FFinareValue& OutputValue : OutputValues)
					{
						bMeasured = bMeasured &&
							MeasureNativeValue(OutputValue, MeasuredByteCapacity);
					}
					if (!bMeasured || (bHasBinaryPayload && MeasuredByteCapacity > FFinareByteBuffer::MaximumCallBytes))
					{
						Pending.Reset();
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					if (MeasuredByteCapacity > Frame->ByteCapacity)
					{
						Pending.bValid = true;
						Pending.Operation = ExpectedOperation;
						Pending.Target = Target;
						Pending.MemberId = MemberId;
						Pending.RequestHash = RequestHash;
						Pending.EncodedByteCount = MeasuredByteCapacity;
						Pending.ReturnValue = ReturnValue;
						Pending.OutputValues = OutputValues;
						ResetCallFrameOutput(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = ExpectedResultCount;
						Frame->RequiredByteCapacity = MeasuredByteCapacity;
						Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
						return;
					}
					Pending.Reset();
					ResetCallFrameOutput(*Frame, EntryByteCount);
					uint32 ResultIndex = 0;
					uint32 ByteCursor = EntryByteCount;
					if (ReturnValue.Kind != EFinareValueKind::Void &&
						!EncodeNativeValue(
							ReturnValue,
							*Frame,
							Frame->Results[ResultIndex++],
							ByteCursor))
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					for (const FFinareValue& OutputValue : OutputValues)
					{
						if (!EncodeNativeValue(
							OutputValue,
							*Frame,
							Frame->Results[ResultIndex++],
							ByteCursor))
						{
							FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
							return;
						}
					}
					Frame->ResultCount = ResultIndex;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatus::Success;
				}, CorrelationId);
		if (!bExecuted)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
		}
	}

	void DispatchInvokeById(void* Context, uint64 Target, uint64 MemberId, FFinareNativeCallFrame* Frame)
	{
		DispatchInvokeByIdCore(Context, Target, MemberId, Frame, 0);
	}

	void DispatchInvokeCorrelatedById(void* Context, uint64 CorrelationId, uint64 Target,
	                            uint64 MemberId, FFinareNativeCallFrame* Frame)
	{
		if (CorrelationId == 0)
		{
			FailInvalidCallFrame(Frame, Frame ? Frame->ByteCount : 0);
			return;
		}
		DispatchInvokeByIdCore(Context, Target, MemberId, Frame, CorrelationId);
	}

	void DispatchReleaseCorrelatedResult(void* Context, uint64 CorrelationId)
	{
		if (Context && CorrelationId != 0)
		{
			static_cast<FFinareNativeBridgeContext*>(Context)->ReleaseCorrelatedResult(CorrelationId);
		}
	}

	uint8 DispatchTryReadScalarPropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeValue* OutValue)
	{
		if (Context == nullptr || OutValue == nullptr || FFinareGeneratedThunkRegistry::HasExternalTables())
		{
			return 0;
		}
		FFinareInvocationBridge* Bridge =
			static_cast<FFinareNativeBridgeContext*>(Context)->TryGetOwnerThreadBridgeFast();
		if (Bridge == nullptr)
		{
			return 0;
		}
		return Bridge->TryReadScalarPropertyByIdFast({Target}, MemberId, *OutValue) ? 1u : 0u;
	}

	uint8 DispatchTryWriteScalarPropertyById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		const FFinareNativeValue* Value)
	{
		if (Context == nullptr || Value == nullptr || FFinareGeneratedThunkRegistry::HasExternalTables())
		{
			return 0;
		}
		FFinareInvocationBridge* Bridge =
			static_cast<FFinareNativeBridgeContext*>(Context)->TryGetOwnerThreadBridgeFast();
		if (Bridge == nullptr)
		{
			return 0;
		}
		return Bridge->TryWriteScalarPropertyByIdFast({Target}, MemberId, *Value) ? 1u : 0u;
	}

	uint8 DispatchInvokeInt32x2ById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		int32 Argument0,
		int32 Argument1,
		int32* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError)
	{
		if (OutReturnValue == nullptr || OutInvocationError == nullptr ||
			OutHandleError == nullptr)
		{
			return static_cast<uint8>(EFinareNativeCallStatus::InvalidFrame);
		}

		*OutReturnValue = 0;
		*OutInvocationError = 0;
		*OutHandleError = 0;
		EFinareNativeCallStatus Status =
			EFinareNativeCallStatus::TransportUnavailable;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					FFinareInvocationResult Result;
					if (!Bridge.InvokeInt32x2ById(
						{Target},
						MemberId,
						Argument0,
						Argument1,
						*OutReturnValue,
						Result))
					{
						*OutInvocationError = static_cast<uint8>(Result.Error);
						*OutHandleError = static_cast<uint8>(Result.HandleError);
						Status = EFinareNativeCallStatus::InvocationFailure;
						return;
					}
					Status = EFinareNativeCallStatus::Success;
				});
		return static_cast<uint8>(
			bExecuted ? Status : EFinareNativeCallStatus::TransportUnavailable);
	}

	uint8 DispatchInvokeFixedById(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		const FFinareNativeValue* Arguments,
		uint32 ArgumentCount,
		FFinareNativeValue* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError)
	{
		constexpr uint32 MaximumArgumentCount = 4;
		if (OutInvocationError == nullptr || OutHandleError == nullptr ||
			ArgumentCount > MaximumArgumentCount ||
			(ArgumentCount > 0 && Arguments == nullptr))
		{
			return static_cast<uint8>(EFinareNativeCallStatus::InvalidFrame);
		}

		*OutInvocationError = 0;
		*OutHandleError = 0;
		EFinareNativeCallStatus Status =
			EFinareNativeCallStatus::TransportUnavailable;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					FFinareInvocationResult Result;
					if (!Bridge.InvokeFixedById(
						{Target},
						MemberId,
						MakeArrayView(Arguments, static_cast<int32>(ArgumentCount)),
						OutReturnValue,
						Result))
					{
						*OutInvocationError = static_cast<uint8>(Result.Error);
						*OutHandleError = static_cast<uint8>(Result.HandleError);
						Status = EFinareNativeCallStatus::InvocationFailure;
						return;
					}
					Status = EFinareNativeCallStatus::Success;
				});
		return static_cast<uint8>(
			bExecuted ? Status : EFinareNativeCallStatus::TransportUnavailable);
	}


	bool TryDecodeMemberPath(const uint8* PathData, int32 PathLength, FString& OutPath)
	{
		if (PathData == nullptr || PathLength <= 0 || PathLength > 4096)
		{
			return false;
		}
		for (int32 Index = 0; Index < PathLength; ++Index)
		{
			if (PathData[Index] == 0)
			{
				return false;
			}
		}
		return TryDecodeUtf8(PathData, PathLength, OutPath) && !OutPath.IsEmpty();
	}

	void DispatchReadPropertyByPath(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareNativeCallFrame* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateCallFrame(Frame, 0, 1, EntryByteCount))
		{
			return;
		}
		bool bFastHandled = false;
		bool bFastSucceeded = false;
		FFinareInvocationResult FastResult;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					bFastSucceeded = Bridge.TryReadPropertyByPathFast(
						{Target}, PathData, PathLength, Frame->Results[0], bFastHandled, FastResult);
					if (bFastHandled)
					{
						return;
					}
					FString Path;
					if (!TryDecodeMemberPath(PathData, PathLength, Path))
					{
						FFinareInvocationResult Result;
						Result.Error = EFinareInvocationError::InvalidMemberPath;
						Result.Message = TEXT("Member path must be non-empty UTF-8 within 4096 bytes.");
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					FFinareValue Value;
					FFinareInvocationResult Result;
					if (!Bridge.ReadProperty({Target}, Path, Value, Result))
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					NormalizeReflectedFrameValue(Value);
					if (Value.Kind == EFinareValueKind::Void)
					{
						ResetCallFrameOutput(*Frame, EntryByteCount);
						Frame->Results[0] = {};
						Frame->ResultCount = 1;
						Frame->ByteCount = EntryByteCount;
						Frame->Status = EFinareNativeCallStatus::Success;
						return;
					}
					uint32 RequiredByteCapacity = EntryByteCount;
					if (!MeasureNativeValue(Value, RequiredByteCapacity))
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					if (RequiredByteCapacity > Frame->ByteCapacity)
					{
						ResetCallFrameOutput(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = 1;
						Frame->RequiredByteCapacity = RequiredByteCapacity;
						Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
						return;
					}
					ResetCallFrameOutput(*Frame, EntryByteCount);
					uint32 ByteCursor = EntryByteCount;
					if (!EncodeNativeValue(Value, *Frame, Frame->Results[0], ByteCursor))
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					Frame->ResultCount = 1;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatus::Success;
				});
		if (!bExecuted)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
			return;
		}
		if (bFastHandled)
		{
			if (!bFastSucceeded)
			{
				FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
				return;
			}
			Frame->RequiredResultCapacity = 0;
			Frame->RequiredByteCapacity = 0;
			Frame->InvocationError = 0;
			Frame->HandleError = 0;
			Frame->ErrorMessageOffset = 0;
			Frame->ErrorMessageLength = 0;
			Frame->ResultCount = 1;
			Frame->ByteCount = EntryByteCount;
			Frame->Status = EFinareNativeCallStatus::Success;
		}
	}

	void DispatchWritePropertyByPath(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareNativeCallFrame* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateCallFrame(Frame, 1, 0, EntryByteCount))
		{
			return;
		}
		bool bFastHandled = false;
		bool bFastSucceeded = false;
		FFinareInvocationResult FastResult;
		bool bInvalidFrame = false;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					bFastSucceeded = Bridge.TryWritePropertyByPathFast(
						{Target}, PathData, PathLength, Frame->Arguments[0], bFastHandled, FastResult);
					if (bFastHandled)
					{
						return;
					}
					FString Path;
					if (!TryDecodeMemberPath(PathData, PathLength, Path))
					{
						FFinareInvocationResult Result;
						Result.Error = EFinareInvocationError::InvalidMemberPath;
						Result.Message = TEXT("Member path must be non-empty UTF-8 within 4096 bytes.");
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					FFinareValue Value;
					if (!DecodeNativeValue(Frame->Arguments[0], *Frame, EntryByteCount, Value))
					{
						bInvalidFrame = true;
						return;
					}
					FFinareInvocationResult Result;
					if (!Bridge.WriteProperty({Target}, Path, Value, Result))
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					ResetCallFrameOutput(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatus::Success;
				});
		if (!bExecuted)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
			return;
		}
		if (bInvalidFrame)
		{
			FailInvalidCallFrame(Frame, EntryByteCount);
			return;
		}
		if (bFastHandled)
		{
			if (!bFastSucceeded)
			{
				FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
				return;
			}
			Frame->RequiredResultCapacity = 0;
			Frame->RequiredByteCapacity = 0;
			Frame->InvocationError = 0;
			Frame->HandleError = 0;
			Frame->ErrorMessageOffset = 0;
			Frame->ErrorMessageLength = 0;
			Frame->ByteCount = EntryByteCount;
			Frame->Status = EFinareNativeCallStatus::Success;
		}
	}

	void DispatchInvokeByPath(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareNativeCallFrame* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (Frame == nullptr || Frame->ArgumentCount > 64 || Frame->ResultCount > Frame->ResultCapacity ||
			(Frame->ResultCapacity > 0 && Frame->Results == nullptr))
		{
			FailInvalidCallFrame(Frame, EntryByteCount);
			return;
		}
		if (!ValidateCallFrame(Frame, Frame->ArgumentCount, Frame->ResultCount, EntryByteCount))
		{
			return;
		}
		bool bFastHandled = false;
		bool bFastSucceeded = false;
		uint32 FastResultCount = 0;
		FFinareInvocationResult FastResult;
		bool bInvalidFrame = false;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					bFastSucceeded = Bridge.TryInvokeByPathFast(
						{Target},
						PathData,
						PathLength,
						Frame->Arguments,
						Frame->ArgumentCount,
						Frame->Results,
						Frame->ResultCapacity,
						FastResultCount,
						bFastHandled,
						FastResult);
					if (bFastHandled)
					{
						return;
					}
					FString Path;
					if (!TryDecodeMemberPath(PathData, PathLength, Path))
					{
						FFinareInvocationResult Result;
						Result.Error = EFinareInvocationError::InvalidMemberPath;
						Result.Message = TEXT("Member path must be non-empty UTF-8 within 4096 bytes.");
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					TArray<FFinareValue> Arguments;
					Arguments.Reserve(static_cast<int32>(Frame->ArgumentCount));
					for (uint32 Index = 0; Index < Frame->ArgumentCount; ++Index)
					{
						FFinareValue ArgValue;
						if (!DecodeNativeValue(Frame->Arguments[Index], *Frame, EntryByteCount, ArgValue))
						{
							bInvalidFrame = true;
							return;
						}
						Arguments.Add(MoveTemp(ArgValue));
					}
					FFinareValue ReturnValue;
					TArray<FFinareValue> OutputValues;
					FFinareInvocationResult Result;
					if (!Bridge.Invoke({Target}, Path, Arguments, ReturnValue, OutputValues, Result))
					{
						FailCallFrameInvocation(*Frame, EntryByteCount, Result);
						return;
					}
					NormalizeReflectedFrameValue(ReturnValue);
					for (auto& OutputValue : OutputValues)
					{
						NormalizeReflectedFrameValue(OutputValue);
					}
					const uint32 ProducedResultCount =
						(ReturnValue.Kind == EFinareValueKind::Void ? 0u : 1u) +
						static_cast<uint32>(OutputValues.Num());
					if (ProducedResultCount > 64)
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					uint32 MeasuredByteCapacity = EntryByteCount;
					bool bMeasured = ReturnValue.Kind == EFinareValueKind::Void ||
						MeasureNativeValue(ReturnValue, MeasuredByteCapacity);
					for (const FFinareValue& OutputValue : OutputValues)
					{
						bMeasured = bMeasured && MeasureNativeValue(OutputValue, MeasuredByteCapacity);
					}
					if (!bMeasured || MeasuredByteCapacity > FFinareByteBuffer::MaximumCallBytes)
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					if (ProducedResultCount > Frame->ResultCapacity || MeasuredByteCapacity > Frame->ByteCapacity)
					{
						ResetCallFrameOutput(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = ProducedResultCount;
						Frame->RequiredByteCapacity = MeasuredByteCapacity;
						Frame->Status = EFinareNativeCallStatus::BufferTooSmall;
						return;
					}
					ResetCallFrameOutput(*Frame, EntryByteCount);
					uint32 ResultIndex = 0;
					uint32 ByteCursor = EntryByteCount;
					if (ReturnValue.Kind != EFinareValueKind::Void &&
						!EncodeNativeValue(ReturnValue, *Frame, Frame->Results[ResultIndex++], ByteCursor))
					{
						FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
						return;
					}
					for (const FFinareValue& OutputValue : OutputValues)
					{
						if (!EncodeNativeValue(OutputValue, *Frame, Frame->Results[ResultIndex++], ByteCursor))
						{
							FailCallFrameUnsupportedValue(*Frame, EntryByteCount);
							return;
						}
					}
					Frame->ResultCount = ResultIndex;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatus::Success;
				});
		if (!bExecuted)
		{
			ResetCallFrameOutput(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatus::TransportUnavailable;
			return;
		}
		if (bInvalidFrame)
		{
			FailInvalidCallFrame(Frame, EntryByteCount);
			return;
		}
		if (bFastHandled)
		{
			if (!bFastSucceeded)
			{
				FailCallFrameInvocation(*Frame, EntryByteCount, FastResult);
				return;
			}
			Frame->RequiredResultCapacity = 0;
			Frame->RequiredByteCapacity = 0;
			Frame->InvocationError = 0;
			Frame->HandleError = 0;
			Frame->ErrorMessageOffset = 0;
			Frame->ErrorMessageLength = 0;
			Frame->ResultCount = FastResultCount;
			Frame->ByteCount = EntryByteCount;
			Frame->Status = EFinareNativeCallStatus::Success;
		}
	}
}

#include "../FinareNativeDataTransport.inl"
