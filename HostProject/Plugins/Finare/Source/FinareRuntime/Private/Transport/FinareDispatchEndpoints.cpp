#include "Transport/FinareNativeTransportInternal.h"
#include "FinareGeneratedThunkRegistry.h"
#include "Containers/StringConv.h"

namespace UE::Finare::NativeTransport::Private
{
	bool PreflightResultV3(
		FFinareNativeCallFrameV3& Frame,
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
			InvalidFrameV3(&Frame, EntryByteCount);
			return false;
		}
		if (ExpectedResultCount == 0)
		{
			return true;
		}
		if (!ValidateResultDescriptorV3(Frame.Results[0], ExpectedKind, ExpectedTypeId))
		{
			InvalidFrameV3(&Frame, EntryByteCount);
			return false;
		}
		const uint32 RequiredBytes = EntryByteCount +
			(ExpectedKind == EFinareValueKind::Transform ? V3TransformByteSize : 0u);
		if (RequiredBytes > Frame.ByteCapacity)
		{
			ResetV3Output(Frame, EntryByteCount);
			Frame.RequiredResultCapacity = ExpectedResultCount;
			Frame.RequiredByteCapacity = RequiredBytes;
			Frame.Status = EFinareNativeCallStatusV3::BufferTooSmall;
			return false;
		}
		return true;
	}

	void ReadPropertyByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateFrameV3(Frame, 0, 1, EntryByteCount))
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
							bFastSucceeded = Bridge.TryReadPropertyByIdFastV2(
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
				ResetV3Output(*Frame, EntryByteCount);
				Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
				return;
			}
			if (bFastHandled)
			{
				if (!bFastSucceeded)
				{
					InvocationFailureV3(*Frame, EntryByteCount, FastResult);
					return;
				}
				Frame->RequiredResultCapacity = 0;
				Frame->RequiredByteCapacity = 0;
				Frame->InvocationError = 0;
				Frame->HandleError = 0;
				Frame->ErrorMessageOffset = 0;
				Frame->ErrorMessageLength = 0;
				Frame->ResultCount = 1;
				Frame->Status = EFinareNativeCallStatusV3::Success;
				return;
			}
			if (!bReflectedRead)
			{
				InvocationFailureV3(*Frame, EntryByteCount, FastResult);
				return;
			}
			NormalizeReflectedFrameValue(ReflectedValue);
			ExpectedKind = ReflectedValue.Kind;
			ExpectedTypeId = ReflectedValue.TypeIdValue;
			EFinareNativeValueKindV3 SupportedKind;
			if (!ToNativeKindV3(ExpectedKind, SupportedKind))
			{
				UnsupportedValueV3(*Frame, EntryByteCount);
				return;
			}
			if (!PreflightResultV3(*Frame, EntryByteCount, ExpectedKind, ExpectedTypeId))
			{
				return;
			}
			uint32 RequiredByteCapacity = EntryByteCount;
			if (!MeasureValueV3(ReflectedValue, RequiredByteCapacity))
			{
				UnsupportedValueV3(*Frame, EntryByteCount);
				return;
			}
			if (RequiredByteCapacity > Frame->ByteCapacity)
			{
				ResetV3Output(*Frame, EntryByteCount);
				Frame->RequiredResultCapacity = 1;
				Frame->RequiredByteCapacity = RequiredByteCapacity;
				Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
				return;
			}
			ResetV3Output(*Frame, EntryByteCount);
			uint32 ByteCursor = EntryByteCount;
			if (!EncodeValueV3(ReflectedValue, *Frame, Frame->Results[0], ByteCursor))
			{
				UnsupportedValueV3(*Frame, EntryByteCount);
				return;
			}
			Frame->ResultCount = 1;
			Frame->ByteCount = ByteCursor;
			Frame->Status = EFinareNativeCallStatusV3::Success;
			return;
		}
		EFinareNativeValueKindV3 SupportedKind;
		if (!ToNativeKindV3(ExpectedKind, SupportedKind))
		{
			UnsupportedValueV3(*Frame, EntryByteCount);
			return;
		}
		if (!PreflightResultV3(*Frame, EntryByteCount, ExpectedKind, ExpectedTypeId))
		{
			return;
		}
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					FFinareValue Value;
					FFinareInvocationResult Result;
					if (!Bridge.ReadPropertyById({Target}, MemberId, Value, Result))
					{
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					uint32 RequiredByteCapacity = EntryByteCount;
					if (!MeasureValueV3(Value, RequiredByteCapacity))
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					if (RequiredByteCapacity > Frame->ByteCapacity)
					{
						ResetV3Output(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = 1;
						Frame->RequiredByteCapacity = RequiredByteCapacity;
						Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
						return;
					}
					ResetV3Output(*Frame, EntryByteCount);
					uint32 ByteCursor = EntryByteCount;
					if (!EncodeValueV3(Value, *Frame, Frame->Results[0], ByteCursor))
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					Frame->ResultCount = 1;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatusV3::Success;
				});
		if (!bExecuted)
		{
			ResetV3Output(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
		}
	}

	void WritePropertyByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateFrameV3(Frame, 1, 0, EntryByteCount))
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
							bFastSucceeded = Bridge.TryWritePropertyByIdFastV2(
								{Target}, MemberId, *Frame, EntryByteCount, bFastHandled, FastResult);
						});
				if (!bExecuted)
				{
					ResetV3Output(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
					return;
				}
				if (bFastHandled)
				{
					if (!bFastSucceeded)
					{
						InvocationFailureV3(*Frame, EntryByteCount, FastResult);
						return;
					}
					Frame->RequiredResultCapacity = 0;
					Frame->RequiredByteCapacity = 0;
					Frame->InvocationError = 0;
					Frame->HandleError = 0;
					Frame->ErrorMessageOffset = 0;
					Frame->ErrorMessageLength = 0;
					Frame->ByteCount = EntryByteCount;
					Frame->Status = EFinareNativeCallStatusV3::Success;
					return;
				}
			}
		}
		FFinareValue Value;
		if (!DecodeValueV3(Frame->Arguments[0], *Frame, EntryByteCount, Value))
		{
			InvalidFrameV3(Frame, EntryByteCount);
			return;
		}
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteOwnerThreadFast(
				[&](FFinareInvocationBridge& Bridge)
				{
					FFinareInvocationResult Result;
					if (!Bridge.WritePropertyById({Target}, MemberId, Value, Result))
					{
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					ResetV3Output(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatusV3::Success;
				});
		if (!bExecuted)
		{
			ResetV3Output(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
		}
	}

	void InvokeByIdV3Core(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		FFinareNativeCallFrameV3* Frame,
		uint64 CorrelationId)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (Frame == nullptr || Frame->ArgumentCount > 64)
		{
			InvalidFrameV3(Frame, EntryByteCount);
			return;
		}
		const uint32 ParentFlag =
			static_cast<uint32>(EFinareNativeCallFrameFlagsV3::BlueprintParent);
		const bool bParentCall = Frame->Flags == ParentFlag;
		if (Frame->Flags != 0 && Frame->Flags != ParentFlag)
		{
			InvalidFrameV3(Frame, EntryByteCount);
			return;
		}
		if (bParentCall && CorrelationId == 0)
		{
			FFinareInvocationResult Result;
			Result.Error = EFinareInvocationError::FunctionNotCallable;
			Result.Message = TEXT("Blueprint parent calls require a correlated ABI v3 invocation.");
			InvocationFailureV3(*Frame, EntryByteCount, Result);
			return;
		}
		TArray<FFinareValue> ReflectedDescriptors;
		bool bReflected = false;
		uint32 ExpectedResultCount = 0;
		if (bParentCall)
		{
			ExpectedResultCount = Frame->ResultCount;
		}
		else if (!FFinareGeneratedThunkRegistry::DescribeInvokeResultCount(MemberId, ExpectedResultCount))
		{
			if ((CorrelationId == 0 ||
					(Context != nullptr && !static_cast<FFinareNativeBridgeContext*>(Context)->HasPendingCallFrameResult(CorrelationId))) &&
				ValidateFrameV3(Frame, Frame->ArgumentCount, Frame->ResultCount, EntryByteCount))
			{
				bool bFastHandled = false;
				bool bFastSucceeded = false;
				bool bFastOverflow = false;
				FFinareValue OverflowReturnValue;
				FFinareInvocationResult FastResult;
				const bool bFastExecuted = Context != nullptr &&
					static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteCallFrame(
						[&](FFinareInvocationBridge& Bridge,
						    FFinareNativeBridgeContext::FPendingCallFrameResult& Pending)
						{
							bFastSucceeded = Bridge.TryInvokeCallFrameByIdFastV2(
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
								InvocationFailureV3(*Frame, EntryByteCount, FastResult);
								return;
							}
							if (bFastOverflow)
							{
								uint32 MeasuredByteCapacity = EntryByteCount;
								if (!MeasureValueV3(OverflowReturnValue, MeasuredByteCapacity))
								{
									Pending.Reset();
									UnsupportedValueV3(*Frame, EntryByteCount);
									return;
								}
								if (MeasuredByteCapacity > Frame->ByteCapacity)
								{
									Pending.bValid = true;
									Pending.Operation = 2;
									Pending.Target = Target;
									Pending.MemberId = MemberId;
									Pending.RequestHash = HashRequestV3(*Frame, EntryByteCount);
									Pending.EncodedByteCount = MeasuredByteCapacity;
									Pending.ReturnValue = MoveTemp(OverflowReturnValue);
									Pending.OutputValues.Reset();
									ResetV3Output(*Frame, EntryByteCount);
									Frame->RequiredResultCapacity = 1;
									Frame->RequiredByteCapacity = MeasuredByteCapacity;
									Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
									return;
								}
								ResetV3Output(*Frame, EntryByteCount);
								uint32 ByteCursor = EntryByteCount;
								if (!EncodeValueV3(OverflowReturnValue, *Frame, Frame->Results[0], ByteCursor))
								{
									Pending.Reset();
									UnsupportedValueV3(*Frame, EntryByteCount);
									return;
								}
								Pending.Reset();
								Frame->ResultCount = 1;
								Frame->ByteCount = ByteCursor;
								Frame->Status = EFinareNativeCallStatusV3::Success;
								return;
							}
							Pending.Reset();
							Frame->RequiredResultCapacity = 0;
							Frame->RequiredByteCapacity = 0;
							Frame->InvocationError = 0;
							Frame->HandleError = 0;
							Frame->ErrorMessageOffset = 0;
							Frame->ErrorMessageLength = 0;
							Frame->Status = EFinareNativeCallStatusV3::Success;
						},
						CorrelationId);
				if (!bFastExecuted)
				{
					ResetV3Output(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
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
				InvocationFailureV3(*Frame, EntryByteCount, Result);
				return;
			}
			ExpectedResultCount = ReflectedDescriptors.Num();
		}
		if (ExpectedResultCount > 64)
		{
			FFinareInvocationResult Result;
			Result.Error = EFinareInvocationError::InvalidMemberPath;
			InvocationFailureV3(*Frame, EntryByteCount, Result);
			return;
		}
		if (!ValidateFrameV3(
			Frame,
			Frame->ArgumentCount,
			ExpectedResultCount,
			EntryByteCount,
			bParentCall
				? EFinareNativeCallFrameFlagsV3::BlueprintParent
				: EFinareNativeCallFrameFlagsV3::None))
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
			if (Argument.Kind != EFinareNativeValueKindV3::ByteBuffer)
			{
				continue;
			}
			bHasBinaryPayload = true;
			// Check before decoding: repeated offsets must not amplify allocation.
			if (Argument.Payload1 > FFinareByteBuffer::MaximumLength ||
				EntryByteCount > FFinareByteBuffer::MaximumCallBytes ||
				BinaryInputBytes + Argument.Payload1 > FFinareByteBuffer::MaximumCallBytes)
			{
				InvalidFrameV3(Frame, EntryByteCount);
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
				InvalidFrameV3(Frame, EntryByteCount);
				return;
			}
			EFinareNativeValueKindV3 SupportedKind;
			if (!ToNativeKindV3(ExpectedKind, SupportedKind))
			{
				UnsupportedValueV3(*Frame, EntryByteCount);
				return;
			}
			if (!ValidateResultDescriptorV3(
				Frame->Results[ResultIndex], ExpectedKind, ExpectedTypeId))
			{
				InvalidFrameV3(Frame, EntryByteCount);
				return;
			}
			bHasBinaryPayload |= ExpectedKind == EFinareValueKind::ByteBuffer;
			if (ExpectedKind == EFinareValueKind::Transform)
			{
				if (RequiredByteCapacity > MAX_uint32 - V3TransformByteSize)
				{
					InvalidFrameV3(Frame, EntryByteCount);
					return;
				}
				RequiredByteCapacity += V3TransformByteSize;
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
			ResetV3Output(*Frame, EntryByteCount);
			Frame->RequiredResultCapacity = ExpectedResultCount;
			Frame->RequiredByteCapacity = RequiredByteCapacity;
			Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
			return;
		}
		TArray<FFinareValue, TInlineAllocator<8>> Arguments;
		Arguments.Reserve(Frame->ArgumentCount);
		for (uint32 Index = 0; Index < Frame->ArgumentCount && !bParentCall; ++Index)
		{
			FFinareValue Value;
			if (!DecodeValueV3(Frame->Arguments[Index], *Frame, EntryByteCount, Value))
			{
				InvalidFrameV3(Frame, EntryByteCount);
				return;
			}
			Arguments.Add(MoveTemp(Value));
		}
		const uint64 RequestHash = bParentCall || bRequiresRequestHash
			                           ? HashRequestV3(*Frame, EntryByteCount)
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
						InvalidFrameV3(Frame, EntryByteCount);
						return; // An identity cannot be reused for a different pending request.
					}
					if (bParentCall)
					{
						auto PublishParentResult = [&](
							const TArray<uint8>& ResultCells,
							const TArray<uint8>& Arena)
						{
							const uint32 CellBytes = ExpectedResultCount *
								sizeof(FFinareNativeValueV3);
							if (ResultCells.Num() != static_cast<int32>(CellBytes) ||
								Arena.Num() < static_cast<int32>(EntryByteCount) ||
								Arena.Num() > static_cast<int32>(FFinareByteBuffer::MaximumCallBytes))
							{
								Pending.Reset();
								UnsupportedValueV3(*Frame, EntryByteCount);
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
							ResetV3Output(*Frame, EntryByteCount);
							Frame->ResultCount = ExpectedResultCount;
							Frame->ByteCount = PublishedByteCount;
							Frame->Status = EFinareNativeCallStatusV3::Success;
						};

						if (bUsePending)
						{
							if (Pending.ParentArena.Num() > static_cast<int32>(Frame->ByteCapacity))
							{
								ResetV3Output(*Frame, EntryByteCount);
								Frame->RequiredResultCapacity = ExpectedResultCount;
								Frame->RequiredByteCapacity = Pending.ParentArena.Num();
								Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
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
							InvocationFailureV3(*Frame, EntryByteCount, Result);
							return;
						}
						if (ParentResult.ResultCells.Num() != static_cast<int32>(
								ExpectedResultCount * sizeof(FFinareNativeValueV3)) ||
							ParentResult.Arena.Num() < static_cast<int32>(EntryByteCount))
						{
							UnsupportedValueV3(*Frame, EntryByteCount);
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
							ResetV3Output(*Frame, EntryByteCount);
							Frame->RequiredResultCapacity = ExpectedResultCount;
							Frame->RequiredByteCapacity = Pending.EncodedByteCount;
							Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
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
							InvocationFailureV3(*Frame, EntryByteCount, Result);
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
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					uint32 MeasuredByteCapacity = EntryByteCount;
					bool bMeasured = ReturnValue.Kind == EFinareValueKind::Void ||
						MeasureValueV3(ReturnValue, MeasuredByteCapacity);
					for (const FFinareValue& OutputValue : OutputValues)
					{
						bMeasured = bMeasured &&
							MeasureValueV3(OutputValue, MeasuredByteCapacity);
					}
					if (!bMeasured || (bHasBinaryPayload && MeasuredByteCapacity > FFinareByteBuffer::MaximumCallBytes))
					{
						Pending.Reset();
						UnsupportedValueV3(*Frame, EntryByteCount);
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
						ResetV3Output(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = ExpectedResultCount;
						Frame->RequiredByteCapacity = MeasuredByteCapacity;
						Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
						return;
					}
					Pending.Reset();
					ResetV3Output(*Frame, EntryByteCount);
					uint32 ResultIndex = 0;
					uint32 ByteCursor = EntryByteCount;
					if (ReturnValue.Kind != EFinareValueKind::Void &&
						!EncodeValueV3(
							ReturnValue,
							*Frame,
							Frame->Results[ResultIndex++],
							ByteCursor))
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					for (const FFinareValue& OutputValue : OutputValues)
					{
						if (!EncodeValueV3(
							OutputValue,
							*Frame,
							Frame->Results[ResultIndex++],
							ByteCursor))
						{
							UnsupportedValueV3(*Frame, EntryByteCount);
							return;
						}
					}
					Frame->ResultCount = ResultIndex;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatusV3::Success;
				}, CorrelationId);
		if (!bExecuted)
		{
			ResetV3Output(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
		}
	}

	void InvokeByIdV3(void* Context, uint64 Target, uint64 MemberId, FFinareNativeCallFrameV3* Frame)
	{
		InvokeByIdV3Core(Context, Target, MemberId, Frame, 0);
	}

	void InvokeCorrelatedByIdV3(void* Context, uint64 CorrelationId, uint64 Target,
	                            uint64 MemberId, FFinareNativeCallFrameV3* Frame)
	{
		if (CorrelationId == 0)
		{
			InvalidFrameV3(Frame, Frame ? Frame->ByteCount : 0);
			return;
		}
		InvokeByIdV3Core(Context, Target, MemberId, Frame, CorrelationId);
	}

	void ReleaseCorrelatedResultV3(void* Context, uint64 CorrelationId)
	{
		if (Context && CorrelationId != 0)
		{
			static_cast<FFinareNativeBridgeContext*>(Context)->ReleaseCorrelatedResult(CorrelationId);
		}
	}

	uint8 InvokeInt32x2ByIdV3(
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
			return static_cast<uint8>(EFinareNativeCallStatusV3::InvalidFrame);
		}

		*OutReturnValue = 0;
		*OutInvocationError = 0;
		*OutHandleError = 0;
		EFinareNativeCallStatusV3 Status =
			EFinareNativeCallStatusV3::TransportUnavailable;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteGameThreadFast(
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
						Status = EFinareNativeCallStatusV3::InvocationFailure;
						return;
					}
					Status = EFinareNativeCallStatusV3::Success;
				});
		return static_cast<uint8>(
			bExecuted ? Status : EFinareNativeCallStatusV3::TransportUnavailable);
	}

	uint8 InvokeFixedByIdV3(
		void* Context,
		uint64 Target,
		uint64 MemberId,
		const FFinareNativeValueV3* Arguments,
		uint32 ArgumentCount,
		FFinareNativeValueV3* OutReturnValue,
		uint8* OutInvocationError,
		uint8* OutHandleError)
	{
		constexpr uint32 MaximumArgumentCount = 4;
		if (OutInvocationError == nullptr || OutHandleError == nullptr ||
			ArgumentCount > MaximumArgumentCount ||
			(ArgumentCount > 0 && Arguments == nullptr))
		{
			return static_cast<uint8>(EFinareNativeCallStatusV3::InvalidFrame);
		}

		*OutInvocationError = 0;
		*OutHandleError = 0;
		EFinareNativeCallStatusV3 Status =
			EFinareNativeCallStatusV3::TransportUnavailable;
		const bool bExecuted = Context != nullptr &&
			static_cast<FFinareNativeBridgeContext*>(Context)->ExecuteGameThreadFast(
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
						Status = EFinareNativeCallStatusV3::InvocationFailure;
						return;
					}
					Status = EFinareNativeCallStatusV3::Success;
				});
		return static_cast<uint8>(
			bExecuted ? Status : EFinareNativeCallStatusV3::TransportUnavailable);
	}


	bool TryDecodeMemberPathV2(const uint8* PathData, int32 PathLength, FString& OutPath)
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

	void ReadPropertyByPathV2(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareCallFrameV2* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateFrameV3(Frame, 0, 1, EntryByteCount))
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
					bFastSucceeded = Bridge.TryReadPropertyByPathFastV2(
						{Target}, PathData, PathLength, Frame->Results[0], bFastHandled, FastResult);
					if (bFastHandled)
					{
						return;
					}
					FString Path;
					if (!TryDecodeMemberPathV2(PathData, PathLength, Path))
					{
						FFinareInvocationResult Result;
						Result.Error = EFinareInvocationError::InvalidMemberPath;
						Result.Message = TEXT("Member path must be non-empty UTF-8 within 4096 bytes.");
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					FFinareValue Value;
					FFinareInvocationResult Result;
					if (!Bridge.ReadProperty({Target}, Path, Value, Result))
					{
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					NormalizeReflectedFrameValue(Value);
					if (Value.Kind == EFinareValueKind::Void)
					{
						ResetV3Output(*Frame, EntryByteCount);
						Frame->Results[0] = {};
						Frame->ResultCount = 1;
						Frame->ByteCount = EntryByteCount;
						Frame->Status = EFinareNativeCallStatusV3::Success;
						return;
					}
					uint32 RequiredByteCapacity = EntryByteCount;
					if (!MeasureValueV3(Value, RequiredByteCapacity))
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					if (RequiredByteCapacity > Frame->ByteCapacity)
					{
						ResetV3Output(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = 1;
						Frame->RequiredByteCapacity = RequiredByteCapacity;
						Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
						return;
					}
					ResetV3Output(*Frame, EntryByteCount);
					uint32 ByteCursor = EntryByteCount;
					if (!EncodeValueV3(Value, *Frame, Frame->Results[0], ByteCursor))
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					Frame->ResultCount = 1;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatusV3::Success;
				});
		if (!bExecuted)
		{
			ResetV3Output(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
			return;
		}
		if (bFastHandled)
		{
			if (!bFastSucceeded)
			{
				InvocationFailureV3(*Frame, EntryByteCount, FastResult);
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
			Frame->Status = EFinareNativeCallStatusV3::Success;
		}
	}

	void WritePropertyByPathV2(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareCallFrameV2* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (!ValidateFrameV3(Frame, 1, 0, EntryByteCount))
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
					bFastSucceeded = Bridge.TryWritePropertyByPathFastV2(
						{Target}, PathData, PathLength, Frame->Arguments[0], bFastHandled, FastResult);
					if (bFastHandled)
					{
						return;
					}
					FString Path;
					if (!TryDecodeMemberPathV2(PathData, PathLength, Path))
					{
						FFinareInvocationResult Result;
						Result.Error = EFinareInvocationError::InvalidMemberPath;
						Result.Message = TEXT("Member path must be non-empty UTF-8 within 4096 bytes.");
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					FFinareValue Value;
					if (!DecodeValueV3(Frame->Arguments[0], *Frame, EntryByteCount, Value))
					{
						bInvalidFrame = true;
						return;
					}
					FFinareInvocationResult Result;
					if (!Bridge.WriteProperty({Target}, Path, Value, Result))
					{
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					ResetV3Output(*Frame, EntryByteCount);
					Frame->Status = EFinareNativeCallStatusV3::Success;
				});
		if (!bExecuted)
		{
			ResetV3Output(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
			return;
		}
		if (bInvalidFrame)
		{
			InvalidFrameV3(Frame, EntryByteCount);
			return;
		}
		if (bFastHandled)
		{
			if (!bFastSucceeded)
			{
				InvocationFailureV3(*Frame, EntryByteCount, FastResult);
				return;
			}
			Frame->RequiredResultCapacity = 0;
			Frame->RequiredByteCapacity = 0;
			Frame->InvocationError = 0;
			Frame->HandleError = 0;
			Frame->ErrorMessageOffset = 0;
			Frame->ErrorMessageLength = 0;
			Frame->ByteCount = EntryByteCount;
			Frame->Status = EFinareNativeCallStatusV3::Success;
		}
	}

	void InvokeByPathV2(
		void* Context,
		uint64 Target,
		const uint8* PathData,
		int32 PathLength,
		FFinareCallFrameV2* Frame)
	{
		uint32 EntryByteCount = Frame != nullptr ? Frame->ByteCount : 0;
		if (Frame == nullptr || Frame->ArgumentCount > 64 || Frame->ResultCount > Frame->ResultCapacity ||
			(Frame->ResultCapacity > 0 && Frame->Results == nullptr))
		{
			InvalidFrameV3(Frame, EntryByteCount);
			return;
		}
		if (!ValidateFrameV3(Frame, Frame->ArgumentCount, Frame->ResultCount, EntryByteCount))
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
					bFastSucceeded = Bridge.TryInvokeByPathFastV2(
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
					if (!TryDecodeMemberPathV2(PathData, PathLength, Path))
					{
						FFinareInvocationResult Result;
						Result.Error = EFinareInvocationError::InvalidMemberPath;
						Result.Message = TEXT("Member path must be non-empty UTF-8 within 4096 bytes.");
						InvocationFailureV3(*Frame, EntryByteCount, Result);
						return;
					}
					TArray<FFinareValue> Arguments;
					Arguments.Reserve(static_cast<int32>(Frame->ArgumentCount));
					for (uint32 Index = 0; Index < Frame->ArgumentCount; ++Index)
					{
						FFinareValue ArgValue;
						if (!DecodeValueV3(Frame->Arguments[Index], *Frame, EntryByteCount, ArgValue))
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
						InvocationFailureV3(*Frame, EntryByteCount, Result);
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
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					uint32 MeasuredByteCapacity = EntryByteCount;
					bool bMeasured = ReturnValue.Kind == EFinareValueKind::Void ||
						MeasureValueV3(ReturnValue, MeasuredByteCapacity);
					for (const FFinareValue& OutputValue : OutputValues)
					{
						bMeasured = bMeasured && MeasureValueV3(OutputValue, MeasuredByteCapacity);
					}
					if (!bMeasured || MeasuredByteCapacity > FFinareByteBuffer::MaximumCallBytes)
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					if (ProducedResultCount > Frame->ResultCapacity || MeasuredByteCapacity > Frame->ByteCapacity)
					{
						ResetV3Output(*Frame, EntryByteCount);
						Frame->RequiredResultCapacity = ProducedResultCount;
						Frame->RequiredByteCapacity = MeasuredByteCapacity;
						Frame->Status = EFinareNativeCallStatusV3::BufferTooSmall;
						return;
					}
					ResetV3Output(*Frame, EntryByteCount);
					uint32 ResultIndex = 0;
					uint32 ByteCursor = EntryByteCount;
					if (ReturnValue.Kind != EFinareValueKind::Void &&
						!EncodeValueV3(ReturnValue, *Frame, Frame->Results[ResultIndex++], ByteCursor))
					{
						UnsupportedValueV3(*Frame, EntryByteCount);
						return;
					}
					for (const FFinareValue& OutputValue : OutputValues)
					{
						if (!EncodeValueV3(OutputValue, *Frame, Frame->Results[ResultIndex++], ByteCursor))
						{
							UnsupportedValueV3(*Frame, EntryByteCount);
							return;
						}
					}
					Frame->ResultCount = ResultIndex;
					Frame->ByteCount = ByteCursor;
					Frame->Status = EFinareNativeCallStatusV3::Success;
				});
		if (!bExecuted)
		{
			ResetV3Output(*Frame, EntryByteCount);
			Frame->Status = EFinareNativeCallStatusV3::TransportUnavailable;
			return;
		}
		if (bInvalidFrame)
		{
			InvalidFrameV3(Frame, EntryByteCount);
			return;
		}
		if (bFastHandled)
		{
			if (!bFastSucceeded)
			{
				InvocationFailureV3(*Frame, EntryByteCount, FastResult);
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
			Frame->Status = EFinareNativeCallStatusV3::Success;
		}
	}
}

#include "../FinareNativeDataTransport.inl"
