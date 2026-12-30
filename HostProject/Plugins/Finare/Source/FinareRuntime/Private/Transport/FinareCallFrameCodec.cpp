#include "Transport/FinareNativeTransportInternal.h"
#include "FinareNativeValueCodec.h"
#include "Containers/StringConv.h"

#include <bit>

namespace UE::Finare::NativeTransport::Private
{
	bool TryDecodeUtf8(const uint8* Data, int32 Length, FString& OutValue)
	{
		if (Length < 0 || (Length > 0 && Data == nullptr))
		{
			return false;
		}
		if (Length == 0)
		{
			OutValue.Reset();
			return true;
		}

		const FUTF8ToTCHAR Converted(reinterpret_cast<const UTF8CHAR*>(Data), Length);
		OutValue = FString(Converted.Length(), Converted.Get());
		return true;
	}


	bool AddArenaBytes(uint32& ByteCursor, uint64 ByteCount)
	{
		if (ByteCount > MAX_uint32 || ByteCursor > MAX_uint32 - ByteCount)
		{
			return false;
		}
		ByteCursor += static_cast<uint32>(ByteCount);
		return true;
	}

	bool MeasureNativeValue(
		const FFinareValue& Value,
		uint32& ByteCursor,
		uint32 Depth)
	{
		if (Depth > NativeMaxContainerDepth)
		{
			return false;
		}
		switch (Value.Kind)
		{
		case EFinareValueKind::ByteBuffer:
			return static_cast<uint32>(Value.ByteBufferValue.Num()) <= FFinareByteBuffer::MaximumLength &&
				AddArenaBytes(ByteCursor, Value.ByteBufferValue.Num());
		case EFinareValueKind::String:
			{
				const FTCHARToUTF8 Utf8(*Value.StringValue);
				return AddArenaBytes(ByteCursor, Utf8.Length());
			}
		case EFinareValueKind::Name:
			{
				const FString Text = Value.NameValue.ToString();
				const FTCHARToUTF8 Utf8(*Text);
				return AddArenaBytes(ByteCursor, Utf8.Length());
			}
		case EFinareValueKind::Text:
			{
				const FString Text = Value.TextValue.ToString();
				const FTCHARToUTF8 Utf8(*Text);
				return AddArenaBytes(ByteCursor, Utf8.Length());
			}
		case EFinareValueKind::Transform:
			return AddArenaBytes(ByteCursor, NativeTransformByteSize);
		case EFinareValueKind::Struct:
		case EFinareValueKind::Array:
		case EFinareValueKind::Set:
		case EFinareValueKind::Map:
			{
				if (Value.TypeIdValue == 0 ||
					(Value.Kind == EFinareValueKind::Map &&
						Value.ContainerValues.Num() % 2 != 0) ||
					!AddArenaBytes(
						ByteCursor,
						static_cast<uint64>(Value.ContainerValues.Num()) *
						sizeof(FFinareNativeValue)))
				{
					return false;
				}
				for (const FFinareValue& Element : Value.ContainerValues)
				{
					if (!MeasureNativeValue(Element, ByteCursor, Depth + 1))
					{
						return false;
					}
				}
				return true;
			}
		default:
			return true;
		}
	}

	void HashCallFrameBytes(uint64& Hash, const void* Data, uint64 ByteCount)
	{
		const uint8* Bytes = static_cast<const uint8*>(Data);
		for (uint64 Index = 0; Index < ByteCount; ++Index)
		{
			Hash ^= Bytes[Index];
			Hash *= 1099511628211ull;
		}
	}

	uint64 HashCallFrameRequest(
		const FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount)
	{
		uint64 Hash = 14695981039346656037ull;
		HashCallFrameBytes(Hash, &Frame.Flags, sizeof(Frame.Flags));
		HashCallFrameBytes(Hash, &Frame.ArgumentCount, sizeof(Frame.ArgumentCount));
		HashCallFrameBytes(Hash, &Frame.ResultCount, sizeof(Frame.ResultCount));
		if (Frame.ArgumentCount > 0)
		{
			HashCallFrameBytes(
				Hash,
				Frame.Arguments,
				static_cast<uint64>(Frame.ArgumentCount) *
				sizeof(FFinareNativeValue));
		}
		if (Frame.ResultCount > 0)
		{
			HashCallFrameBytes(
				Hash,
				Frame.Results,
				static_cast<uint64>(Frame.ResultCount) *
				sizeof(FFinareNativeValue));
		}
		if (EntryByteCount > 0)
		{
			HashCallFrameBytes(Hash, Frame.ByteBuffer, EntryByteCount);
		}
		return Hash;
	}

	void ResetCallFrameOutput(FFinareNativeCallFrame& Frame, uint32 EntryByteCount)
	{
		Frame.ResultCount = 0;
		Frame.ByteCount = EntryByteCount;
		Frame.RequiredResultCapacity = 0;
		Frame.RequiredByteCapacity = 0;
		Frame.InvocationError = 0;
		Frame.HandleError = 0;
		Frame.Status = EFinareNativeCallStatus::Uninitialized;
		Frame.ErrorMessageOffset = 0;
		Frame.ErrorMessageLength = 0;
	}

	void FailInvalidCallFrame(FFinareNativeCallFrame* Frame, uint32 EntryByteCount)
	{
		if (Frame == nullptr)
		{
			return;
		}
		ResetCallFrameOutput(*Frame, EntryByteCount);
		Frame->Status = EFinareNativeCallStatus::InvalidFrame;
	}

	void FailCallFrameInvocation(
		FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount,
		const FFinareInvocationResult& Result)
	{
		ResetCallFrameOutput(Frame, EntryByteCount);
		Frame.InvocationError = static_cast<uint8>(Result.Error);
		Frame.HandleError = static_cast<uint8>(Result.HandleError);
		Frame.Status = EFinareNativeCallStatus::InvocationFailure;
	}

	void FailCallFrameUnsupportedValue(FFinareNativeCallFrame& Frame, uint32 EntryByteCount)
	{
		FFinareInvocationResult Result;
		Result.Error = EFinareInvocationError::UnsupportedValueType;
		FailCallFrameInvocation(Frame, EntryByteCount, Result);
	}

	bool ValidateCallFrame(
		FFinareNativeCallFrame* Frame,
		uint32 ExpectedArgumentCount,
		uint32 ExpectedResultCount,
		uint32& OutEntryByteCount,
		EFinareNativeCallFrameFlags ExpectedFlags)
	{
		if (Frame == nullptr)
		{
			return false;
		}
		OutEntryByteCount = Frame->ByteCount;
		const bool bValid =
			Frame->Flags == static_cast<uint32>(ExpectedFlags) &&
			Frame->Reserved8 == 0 &&
			Frame->Reserved32 == 0 &&
			Frame->Status == EFinareNativeCallStatus::Uninitialized &&
			Frame->InvocationError == 0 &&
			Frame->HandleError == 0 &&
			Frame->RequiredResultCapacity == 0 &&
			Frame->RequiredByteCapacity == 0 &&
			Frame->ErrorMessageOffset == 0 &&
			Frame->ErrorMessageLength == 0 &&
			Frame->ArgumentCount == ExpectedArgumentCount &&
			(ExpectedArgumentCount == 0 || Frame->Arguments != nullptr) &&
			Frame->ResultCount == ExpectedResultCount &&
			Frame->ResultCapacity >= ExpectedResultCount &&
			(ExpectedResultCount == 0 || Frame->Results != nullptr) &&
			Frame->ByteCount <= Frame->ByteCapacity &&
			(Frame->ByteCapacity == 0 || Frame->ByteBuffer != nullptr);
		if (!bValid)
		{
			FailInvalidCallFrame(Frame, OutEntryByteCount);
			return false;
		}
		return true;
	}

	void NormalizeReflectedFrameValue(FFinareValue& Value)
	{
		if (Value.Kind == EFinareValueKind::SoftObject || Value.Kind == EFinareValueKind::SoftClass)
			Value.Kind = EFinareValueKind::String;
		for (auto& Child : Value.ContainerValues) NormalizeReflectedFrameValue(Child);
	}

	bool ToNativeValueKind(
		EFinareValueKind Kind,
		EFinareNativeValueKind& OutKind)
	{
		switch (Kind)
		{
		case EFinareValueKind::Void:
			OutKind = EFinareNativeValueKind::Void;
			return true;
		case EFinareValueKind::Boolean:
			OutKind = EFinareNativeValueKind::Boolean;
			return true;
		case EFinareValueKind::Int8:
			OutKind = EFinareNativeValueKind::Int8;
			return true;
		case EFinareValueKind::UInt8:
			OutKind = EFinareNativeValueKind::UInt8;
			return true;
		case EFinareValueKind::Int16:
			OutKind = EFinareNativeValueKind::Int16;
			return true;
		case EFinareValueKind::UInt16:
			OutKind = EFinareNativeValueKind::UInt16;
			return true;
		case EFinareValueKind::Int32:
			OutKind = EFinareNativeValueKind::Int32;
			return true;
		case EFinareValueKind::UInt32:
			OutKind = EFinareNativeValueKind::UInt32;
			return true;
		case EFinareValueKind::Int64:
			OutKind = EFinareNativeValueKind::Int64;
			return true;
		case EFinareValueKind::UInt64:
			OutKind = EFinareNativeValueKind::UInt64;
			return true;
		case EFinareValueKind::Float32:
			OutKind = EFinareNativeValueKind::Float32;
			return true;
		case EFinareValueKind::Float64:
			OutKind = EFinareNativeValueKind::Float64;
			return true;
		case EFinareValueKind::Enum:
			OutKind = EFinareNativeValueKind::Enum;
			return true;
		case EFinareValueKind::String:
			OutKind = EFinareNativeValueKind::String;
			return true;
		case EFinareValueKind::Name:
			OutKind = EFinareNativeValueKind::Name;
			return true;
		case EFinareValueKind::Text:
			OutKind = EFinareNativeValueKind::Text;
			return true;
		case EFinareValueKind::Object:
			OutKind = EFinareNativeValueKind::Object;
			return true;
		case EFinareValueKind::Class:
			OutKind = EFinareNativeValueKind::Class;
			return true;
		case EFinareValueKind::Vector:
			OutKind = EFinareNativeValueKind::Vector3;
			return true;
		case EFinareValueKind::Rotator:
			OutKind = EFinareNativeValueKind::Rotator3;
			return true;
		case EFinareValueKind::Transform:
			OutKind = EFinareNativeValueKind::Transform;
			return true;
		case EFinareValueKind::Struct:
			OutKind = EFinareNativeValueKind::Struct;
			return true;
		case EFinareValueKind::Array:
			OutKind = EFinareNativeValueKind::Array;
			return true;
		case EFinareValueKind::Set:
			OutKind = EFinareNativeValueKind::Set;
			return true;
		case EFinareValueKind::ByteBuffer:
			OutKind = EFinareNativeValueKind::ByteBuffer;
			return true;
		case EFinareValueKind::Map:
			OutKind = EFinareNativeValueKind::Map;
			return true;
		default:
			return false;
		}
	}

	bool ValidateCallFrameResultDescriptor(
		const FFinareNativeValue& Descriptor,
		EFinareValueKind ExpectedKind,
		uint64 ExpectedTypeId)
	{
		EFinareNativeValueKind NativeKind;
		if (!ToNativeValueKind(ExpectedKind, NativeKind) || Descriptor.Kind != NativeKind ||
			Descriptor.Reserved16 != 0 || Descriptor.Auxiliary != 0)
		{
			return false;
		}
		if (ExpectedKind == EFinareValueKind::Enum)
		{
			return ExpectedTypeId != 0 && Descriptor.TypeId == ExpectedTypeId &&
				Descriptor.Flags == EFinareNativeValueFlags::None;
		}
		if (ExpectedKind == EFinareValueKind::Transform)
		{
			return Descriptor.TypeId == 0 &&
				Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked &&
				(Descriptor.Payload1 == 0 || Descriptor.Payload1 == NativeTransformByteSize);
		}
		if (ExpectedKind == EFinareValueKind::ByteBuffer)
		{
			return Descriptor.TypeId == 0 && Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked &&
				Descriptor.Payload0 == 0 && Descriptor.Payload1 == 0 && Descriptor.Payload2 == 0 && Descriptor.Payload3
				== 0;
		}
		if (ExpectedKind == EFinareValueKind::String ||
			ExpectedKind == EFinareValueKind::Name ||
			ExpectedKind == EFinareValueKind::Text)
		{
			return Descriptor.TypeId == 0 &&
				Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked;
		}
		if (ExpectedKind == EFinareValueKind::Struct ||
			ExpectedKind == EFinareValueKind::Array ||
			ExpectedKind == EFinareValueKind::Set ||
			ExpectedKind == EFinareValueKind::Map)
		{
			return ExpectedTypeId != 0 && Descriptor.TypeId == ExpectedTypeId &&
				Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked &&
				(Descriptor.Payload3 == 0 ||
					Descriptor.Payload3 == sizeof(FFinareNativeValue));
		}
		return Descriptor.TypeId == 0 &&
			Descriptor.Flags == EFinareNativeValueFlags::None;
	}

	double ReadArenaDouble(const uint8* Buffer, uint64 Offset)
	{
		uint64 Bits = 0;
		FMemory::Memcpy(&Bits, Buffer + Offset, sizeof(Bits));
		return std::bit_cast<double>(Bits);
	}

	void WriteArenaDouble(uint8* Buffer, uint32 Offset, double Value)
	{
		const uint64 Bits = std::bit_cast<uint64>(Value);
		FMemory::Memcpy(Buffer + Offset, &Bits, sizeof(Bits));
	}

	bool DecodeNativeValue(
		const FFinareNativeValue& Native,
		const FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount,
		FFinareValue& OutValue,
		uint32 Depth)
	{
		constexpr uint32 MaxContainerDepth = 16;
		if (Native.Reserved16 != 0 || Native.Auxiliary != 0 || Depth > MaxContainerDepth)
		{
			return false;
		}
		switch (Native.Kind)
		{
		case EFinareNativeValueKind::Callback:
			if (Depth || Native.Flags != EFinareNativeValueFlags::None || !Native.TypeId ||
				!Native.Payload0 || !Native.Payload1 || Native.Payload2 || Native.Payload3)
			{
				return false;
			}
			OutValue = FFinareValue::FromCallbackToken(Native.Payload0, Native.Payload1, Native.TypeId);
			return true;
		case EFinareNativeValueKind::ByteBuffer:
			{
				if (Native.Flags != EFinareNativeValueFlags::ArenaBacked || Native.TypeId || Native.Payload2 || Native
					.Payload3 ||
					Native.Payload0 > EntryByteCount || Native.Payload1 > EntryByteCount - Native.Payload0 ||
					Native.Payload1 > FFinareByteBuffer::MaximumLength)
				{
					return false;
				}
				const auto View = Native.Payload1 == 0
					                  ? TConstArrayView<uint8>()
					                  : MakeArrayView(Frame.ByteBuffer + Native.Payload0,
					                                  static_cast<int32>(Native.Payload1));
				OutValue = FFinareValue::FromByteBuffer(FFinareByteBuffer::CopyFrom(View));
				return true;
			}
		case EFinareNativeValueKind::Boolean:
			if (Native.Flags != EFinareNativeValueFlags::None ||
				Native.TypeId != 0 || Native.Payload0 > 1)
			{
				return false;
			}
			OutValue = FFinareValue::FromBoolean(Native.Payload0 != 0);
			return true;
		case EFinareNativeValueKind::Int8:
			OutValue = FFinareValue::FromInt8(static_cast<int8>(Native.Payload0));
			break;
		case EFinareNativeValueKind::UInt8:
			OutValue = FFinareValue::FromUInt8(static_cast<uint8>(Native.Payload0));
			break;
		case EFinareNativeValueKind::Int16:
			OutValue = FFinareValue::FromInt16(static_cast<int16>(Native.Payload0));
			break;
		case EFinareNativeValueKind::UInt16:
			OutValue = FFinareValue::FromUInt16(static_cast<uint16>(Native.Payload0));
			break;
		case EFinareNativeValueKind::Int32:
			OutValue = FFinareValue::FromInt32(static_cast<int32>(Native.Payload0));
			break;
		case EFinareNativeValueKind::UInt32:
			OutValue = FFinareValue::FromUInt32(static_cast<uint32>(Native.Payload0));
			break;
		case EFinareNativeValueKind::Int64:
			OutValue = FFinareValue::FromInt64(static_cast<int64>(Native.Payload0));
			break;
		case EFinareNativeValueKind::UInt64:
			OutValue = FFinareValue::FromUInt64(Native.Payload0);
			break;
		case EFinareNativeValueKind::Float32:
			OutValue = FFinareValue::FromFloat32(
				std::bit_cast<float>(static_cast<uint32>(Native.Payload0)));
			break;
		case EFinareNativeValueKind::Float64:
			OutValue = FFinareValue::FromFloat64(std::bit_cast<double>(Native.Payload0));
			break;
		case EFinareNativeValueKind::Enum:
			if (Native.TypeId == 0)
			{
				return false;
			}
			OutValue = FFinareValue::FromEnumTypeId(
				static_cast<int64>(Native.Payload0),
				Native.TypeId);
			return Native.Flags == EFinareNativeValueFlags::None;
		case EFinareNativeValueKind::Object:
		case EFinareNativeValueKind::Class:
			if (Native.Flags != EFinareNativeValueFlags::None ||
				Native.TypeId != 0 || Native.Payload1 != 0 ||
				Native.Payload2 != 0 || Native.Payload3 != 0)
			{
				return false;
			}
			OutValue = FFinareValue::FromObjectHandle(
				{Native.Payload0},
				Native.Kind == EFinareNativeValueKind::Class);
			return true;
		case EFinareNativeValueKind::String:
		case EFinareNativeValueKind::Name:
		case EFinareNativeValueKind::Text:
			{
				if (Native.Flags != EFinareNativeValueFlags::ArenaBacked ||
					Native.TypeId != 0 || Native.Payload0 > EntryByteCount ||
					Native.Payload1 > EntryByteCount - Native.Payload0 ||
					Native.Payload1 > MAX_int32)
				{
					return false;
				}
				FString Decoded;
				const uint8* Utf8Data = Native.Payload1 == 0
					                        ? nullptr
					                        : Frame.ByteBuffer + static_cast<uint32>(Native.Payload0);
				if (!TryDecodeUtf8(
					Utf8Data,
					static_cast<int32>(Native.Payload1),
					Decoded))
				{
					return false;
				}
				if (Native.Kind == EFinareNativeValueKind::String)
				{
					OutValue = FFinareValue::FromString(MoveTemp(Decoded));
				}
				else if (Native.Kind == EFinareNativeValueKind::Name)
				{
					OutValue = FFinareValue::FromName(FName(*Decoded));
				}
				else
				{
					OutValue = FFinareValue::FromText(FText::FromString(Decoded));
				}
				return true;
			}
		case EFinareNativeValueKind::Vector3:
			OutValue = FFinareValue::FromVector(FVector(
				std::bit_cast<double>(Native.Payload0),
				std::bit_cast<double>(Native.Payload1),
				std::bit_cast<double>(Native.Payload2)));
			break;
		case EFinareNativeValueKind::Rotator3:
			OutValue = FFinareValue::FromRotator(FRotator(
				std::bit_cast<double>(Native.Payload0),
				std::bit_cast<double>(Native.Payload1),
				std::bit_cast<double>(Native.Payload2)));
			break;
		case EFinareNativeValueKind::Transform:
			{
				if (Native.Flags != EFinareNativeValueFlags::ArenaBacked ||
					Native.TypeId != 0 || Native.Payload1 != NativeTransformByteSize ||
					Native.Payload0 > EntryByteCount ||
					EntryByteCount - static_cast<uint32>(Native.Payload0) < NativeTransformByteSize)
				{
					return false;
				}
				const uint64 Offset = Native.Payload0;
				OutValue = FFinareValue::FromTransform(FTransform(
					FQuat(
						ReadArenaDouble(Frame.ByteBuffer, Offset + 0 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 1 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 2 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 3 * sizeof(double))),
					FVector(
						ReadArenaDouble(Frame.ByteBuffer, Offset + 4 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 5 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 6 * sizeof(double))),
					FVector(
						ReadArenaDouble(Frame.ByteBuffer, Offset + 7 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 8 * sizeof(double)),
						ReadArenaDouble(Frame.ByteBuffer, Offset + 9 * sizeof(double)))));
				return true;
			}
		case EFinareNativeValueKind::Struct:
		case EFinareNativeValueKind::Array:
		case EFinareNativeValueKind::Set:
		case EFinareNativeValueKind::Map:
			{
				const uint64 CellsPerEntry =
					Native.Kind == EFinareNativeValueKind::Map ? 2ull : 1ull;
				if (Native.Flags != EFinareNativeValueFlags::ArenaBacked ||
					Native.TypeId == 0 || Native.Payload3 != sizeof(FFinareNativeValue) ||
					Native.Payload2 > MAX_int32 ||
					Native.Payload2 > MAX_uint64 / CellsPerEntry)
				{
					return false;
				}
				const uint64 CellCount = Native.Payload2 * CellsPerEntry;
				if (CellCount > MAX_uint32 / sizeof(FFinareNativeValue))
				{
					return false;
				}
				const uint64 DescriptorBytes = CellCount * sizeof(FFinareNativeValue);
				if (Native.Payload1 != DescriptorBytes ||
					Native.Payload0 > EntryByteCount ||
					DescriptorBytes > EntryByteCount - Native.Payload0)
				{
					return false;
				}
				TArray<FFinareValue> Values;
				Values.Reserve(static_cast<int32>(CellCount));
				for (uint64 Index = 0; Index < CellCount; ++Index)
				{
					FFinareNativeValue Cell;
					FMemory::Memcpy(
						&Cell,
						Frame.ByteBuffer + Native.Payload0 +
						Index * sizeof(FFinareNativeValue),
						sizeof(Cell));
					FFinareValue Decoded;
					if (!DecodeNativeValue(Cell, Frame, EntryByteCount, Decoded, Depth + 1))
					{
						return false;
					}
					Values.Add(MoveTemp(Decoded));
				}
				if (Native.Kind == EFinareNativeValueKind::Struct)
				{
					OutValue = FFinareValue::FromStruct(MoveTemp(Values), Native.TypeId);
				}
				else if (Native.Kind == EFinareNativeValueKind::Array)
				{
					OutValue = FFinareValue::FromArray(MoveTemp(Values), Native.TypeId);
				}
				else if (Native.Kind == EFinareNativeValueKind::Set)
				{
					OutValue = FFinareValue::FromSet(MoveTemp(Values), Native.TypeId);
				}
				else
				{
					OutValue = FFinareValue::FromMap(MoveTemp(Values), Native.TypeId);
				}
				return true;
			}
		default:
			return false;
		}
		return Native.Flags == EFinareNativeValueFlags::None && Native.TypeId == 0;
	}

	bool EncodeNativeValue(
		const FFinareValue& Value,
		FFinareNativeCallFrame& Frame,
		FFinareNativeValue& Native,
		uint32& ByteCursor,
		uint32 Depth)
	{
		if (Depth > NativeMaxContainerDepth)
		{
			return false;
		}
		Native = {};
		switch (Value.Kind)
		{
		case EFinareValueKind::ByteBuffer:
			{
				const auto View = Value.ByteBufferValue.GetView();
				const uint32 Count = static_cast<uint32>(View.Num());
				if (Count > FFinareByteBuffer::MaximumLength || ByteCursor > Frame.ByteCapacity ||
					Count > Frame.ByteCapacity - ByteCursor)
				{
					return false;
				}
				Native.Kind = EFinareNativeValueKind::ByteBuffer;
				Native.Flags = EFinareNativeValueFlags::ArenaBacked;
				Native.Payload0 = ByteCursor;
				Native.Payload1 = Count;
				if (Count)
				{
					FMemory::Memcpy(Frame.ByteBuffer + ByteCursor, View.GetData(), Count);
				}
				ByteCursor += Count;
				break;
			}
		case EFinareValueKind::Boolean:
			Native.Kind = EFinareNativeValueKind::Boolean;
			Native.Payload0 = Value.BooleanValue ? 1 : 0;
			break;
		case EFinareValueKind::Int8:
			Native.Kind = EFinareNativeValueKind::Int8;
			Native.Payload0 = static_cast<uint64>(Value.Int8Value);
			break;
		case EFinareValueKind::UInt8:
			Native.Kind = EFinareNativeValueKind::UInt8;
			Native.Payload0 = Value.UInt8Value;
			break;
		case EFinareValueKind::Int16:
			Native.Kind = EFinareNativeValueKind::Int16;
			Native.Payload0 = static_cast<uint64>(Value.Int16Value);
			break;
		case EFinareValueKind::UInt16:
			Native.Kind = EFinareNativeValueKind::UInt16;
			Native.Payload0 = Value.UInt16Value;
			break;
		case EFinareValueKind::Int32:
			Native.Kind = EFinareNativeValueKind::Int32;
			Native.Payload0 = static_cast<uint64>(Value.Int32Value);
			break;
		case EFinareValueKind::UInt32:
			Native.Kind = EFinareNativeValueKind::UInt32;
			Native.Payload0 = Value.UInt32Value;
			break;
		case EFinareValueKind::Int64:
			Native.Kind = EFinareNativeValueKind::Int64;
			Native.Payload0 = static_cast<uint64>(Value.Int64Value);
			break;
		case EFinareValueKind::UInt64:
			Native.Kind = EFinareNativeValueKind::UInt64;
			Native.Payload0 = Value.UInt64Value;
			break;
		case EFinareValueKind::Float32:
			Native.Kind = EFinareNativeValueKind::Float32;
			Native.Payload0 = std::bit_cast<uint32>(Value.Float32Value);
			break;
		case EFinareValueKind::Float64:
			Native.Kind = EFinareNativeValueKind::Float64;
			Native.Payload0 = std::bit_cast<uint64>(Value.Float64Value);
			break;
		case EFinareValueKind::Enum:
			Native.Kind = EFinareNativeValueKind::Enum;
			Native.TypeId = Value.TypeIdValue;
			Native.Payload0 = static_cast<uint64>(Value.Int64Value);
			break;
		case EFinareValueKind::String:
		case EFinareValueKind::Name:
		case EFinareValueKind::Text:
			{
				const FString Text = Value.Kind == EFinareValueKind::String
					                     ? Value.StringValue
					                     : Value.Kind == EFinareValueKind::Name
					                     ? Value.NameValue.ToString()
					                     : Value.TextValue.ToString();
				const FTCHARToUTF8 Utf8(*Text);
				const uint32 Utf8Length = static_cast<uint32>(Utf8.Length());
				if (ByteCursor > Frame.ByteCapacity ||
					Utf8Length > Frame.ByteCapacity - ByteCursor)
				{
					return false;
				}
				Native.Kind = Value.Kind == EFinareValueKind::String
					              ? EFinareNativeValueKind::String
					              : Value.Kind == EFinareValueKind::Name
					              ? EFinareNativeValueKind::Name
					              : EFinareNativeValueKind::Text;
				Native.Flags = EFinareNativeValueFlags::ArenaBacked;
				Native.Payload0 = ByteCursor;
				Native.Payload1 = Utf8Length;
				if (Utf8Length > 0)
				{
					FMemory::Memcpy(Frame.ByteBuffer + ByteCursor, Utf8.Get(), Utf8Length);
				}
				ByteCursor += Utf8Length;
				break;
			}
		case EFinareValueKind::Object:
			Native.Kind = EFinareNativeValueKind::Object;
			Native.Payload0 = Value.ObjectHandleValue.Value;
			break;
		case EFinareValueKind::Class:
			Native.Kind = EFinareNativeValueKind::Class;
			Native.Payload0 = Value.ObjectHandleValue.Value;
			break;
		case EFinareValueKind::Vector:
			Native.Kind = EFinareNativeValueKind::Vector3;
			Native.Payload0 = std::bit_cast<uint64>(Value.VectorValue.X);
			Native.Payload1 = std::bit_cast<uint64>(Value.VectorValue.Y);
			Native.Payload2 = std::bit_cast<uint64>(Value.VectorValue.Z);
			break;
		case EFinareValueKind::Rotator:
			Native.Kind = EFinareNativeValueKind::Rotator3;
			Native.Payload0 = std::bit_cast<uint64>(Value.RotatorValue.Pitch);
			Native.Payload1 = std::bit_cast<uint64>(Value.RotatorValue.Yaw);
			Native.Payload2 = std::bit_cast<uint64>(Value.RotatorValue.Roll);
			break;
		case EFinareValueKind::Transform:
			{
				if (ByteCursor > Frame.ByteCapacity ||
					NativeTransformByteSize > Frame.ByteCapacity - ByteCursor)
				{
					return false;
				}
				Native.Kind = EFinareNativeValueKind::Transform;
				Native.Flags = EFinareNativeValueFlags::ArenaBacked;
				Native.Payload0 = ByteCursor;
				Native.Payload1 = NativeTransformByteSize;
				const FQuat Rotation = Value.TransformValue.GetRotation();
				const FVector Translation = Value.TransformValue.GetTranslation();
				const FVector Scale = Value.TransformValue.GetScale3D();
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 0 * sizeof(double), Rotation.X);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 1 * sizeof(double), Rotation.Y);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 2 * sizeof(double), Rotation.Z);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 3 * sizeof(double), Rotation.W);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 4 * sizeof(double), Translation.X);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 5 * sizeof(double), Translation.Y);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 6 * sizeof(double), Translation.Z);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 7 * sizeof(double), Scale.X);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 8 * sizeof(double), Scale.Y);
				WriteArenaDouble(Frame.ByteBuffer, ByteCursor + 9 * sizeof(double), Scale.Z);
				ByteCursor += NativeTransformByteSize;
				break;
			}
		case EFinareValueKind::Struct:
		case EFinareValueKind::Array:
		case EFinareValueKind::Set:
		case EFinareValueKind::Map:
			{
				if (Value.TypeIdValue == 0 ||
					(Value.Kind == EFinareValueKind::Map &&
						Value.ContainerValues.Num() % 2 != 0))
				{
					return false;
				}
				const uint64 DescriptorByteCount =
					static_cast<uint64>(Value.ContainerValues.Num()) *
					sizeof(FFinareNativeValue);
				if (ByteCursor > Frame.ByteCapacity ||
					DescriptorByteCount > Frame.ByteCapacity - ByteCursor)
				{
					return false;
				}
				const uint32 DescriptorOffset = ByteCursor;
				ByteCursor += static_cast<uint32>(DescriptorByteCount);
				for (int32 Index = 0; Index < Value.ContainerValues.Num(); ++Index)
				{
					FFinareNativeValue Element;
					if (!EncodeNativeValue(
						Value.ContainerValues[Index],
						Frame,
						Element,
						ByteCursor,
						Depth + 1))
					{
						return false;
					}
					FMemory::Memcpy(
						Frame.ByteBuffer + DescriptorOffset +
						Index * sizeof(FFinareNativeValue),
						&Element,
						sizeof(Element));
				}
				Native.Kind = Value.Kind == EFinareValueKind::Struct
					              ? EFinareNativeValueKind::Struct
					              : Value.Kind == EFinareValueKind::Array
					              ? EFinareNativeValueKind::Array
					              : Value.Kind == EFinareValueKind::Set
					              ? EFinareNativeValueKind::Set
					              : EFinareNativeValueKind::Map;
				Native.Flags = EFinareNativeValueFlags::ArenaBacked;
				Native.TypeId = Value.TypeIdValue;
				Native.Payload0 = DescriptorOffset;
				Native.Payload1 = DescriptorByteCount;
				Native.Payload2 = Value.Kind == EFinareValueKind::Map
					                  ? Value.ContainerValues.Num() / 2
					                  : Value.ContainerValues.Num();
				Native.Payload3 = sizeof(FFinareNativeValue);
				break;
			}
		default:
			return false;
		}
		return true;
	}

}
