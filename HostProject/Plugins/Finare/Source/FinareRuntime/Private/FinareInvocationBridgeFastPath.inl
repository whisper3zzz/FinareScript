// Included by FinareInvocationBridge.cpp to keep World-scoped ABI v2.0 fast-path
// caches self-contained with zero ABI changes and zero header bloat.

#include <bit>

namespace UE::Finare::FastPath
{
	static constexpr uint32 DirectMaxContainerDepth = 16;
	static constexpr uint32 DirectTransformByteSize = 10 * sizeof(double);
	static constexpr uint16 DirectMaxParmsBytes = 512;
	static constexpr uint32 DirectMaxInputs = 8;

	enum class EScalarKind : uint8
	{
		None = 0,
		Void = 1,
		Boolean = 2,
		Int8 = 3,
		UInt8 = 4,
		Int16 = 5,
		UInt16 = 6,
		Int32 = 7,
		UInt32 = 8,
		Int64 = 9,
		UInt64 = 10,
		Float32 = 11,
		Float64 = 12,
		ObjectHandle = 13,
		Vector3 = 14,
		Rotator3 = 15,
	};

	struct FScalarSlot
	{
		EScalarKind Kind = EScalarKind::None;
		int32 Offset = 0;
		const FBoolProperty* BoolProp = nullptr;
		const FObjectPropertyBase* ObjectProp = nullptr;
	};

	enum class EDirectValueKind : uint8
	{
		None = 0,
		Void = 1,
		Boolean = 2,
		Int8 = 3,
		UInt8 = 4,
		Int16 = 5,
		UInt16 = 6,
		Int32 = 7,
		UInt32 = 8,
		Int64 = 9,
		UInt64 = 10,
		Float32 = 11,
		Float64 = 12,
		String = 13,
		Name = 14,
		Text = 15,
		Vector3 = 16,
		Rotator3 = 17,
		Transform = 18,
		Enum = 19,
		ObjectHandle = 20,
		ClassHandle = 21,
		Struct = 22,
		Array = 23,
	};

	struct FCachedStructSchema;

	struct FDirectFieldSlot
	{
		EDirectValueKind Kind = EDirectValueKind::None;
		int32 Offset = 0;
		uint64 TypeId = 0;
		FProperty* Property = nullptr;
		const FBoolProperty* BoolProp = nullptr;
		const FObjectPropertyBase* ObjectProp = nullptr;
		const FEnumProperty* EnumProp = nullptr;
		const FByteProperty* ByteEnumProp = nullptr;
		const FStructProperty* StructProp = nullptr;
		const FArrayProperty* ArrayProp = nullptr;
		TSharedPtr<FCachedStructSchema> StructSchema;
		TSharedPtr<FDirectFieldSlot> ElementSlot;
	};

	struct FCachedStructSchema
	{
		TWeakObjectPtr<const UScriptStruct> Struct;
		uint64 TypeId = 0;
		int32 StructSize = 0;
		bool bSupported = false;
		TArray<FDirectFieldSlot> Fields;
	};

	using FStructSchemaCache = TMap<const UScriptStruct*, TSharedPtr<FCachedStructSchema>>;

	enum class EDirectEncodeStatus : uint8
	{
		Success = 0,
		BufferTooSmall = 1,
		Fallback = 2,
		HandleError = 3,
	};

	struct FCachedPropertyEntry
	{
		TArray<uint8, TInlineAllocator<96>> PathBytes;
		TWeakObjectPtr<UClass> TargetClass;
		TWeakObjectPtr<UClass> ReceiverClass;
		uint64 MemberId = 0;
		FProperty* Property = nullptr;
		FScalarSlot Scalar;
		FDirectFieldSlot DirectSlot;
		bool bReadable = false;
		bool bWritable = false;
		bool bIsReplicated = false;
		bool bRequiresAuthorityCheck = false;
	};

	struct FCachedFunctionEntry
	{
		TArray<uint8, TInlineAllocator<96>> PathBytes;
		TWeakObjectPtr<UClass> TargetClass;
		TWeakObjectPtr<UClass> ReceiverClass;
		TWeakObjectPtr<UFunction> Function;
		uint64 MemberId = 0;
		bool bStaticFunction = false;
		bool bAllScalarPodParams = false;
		bool bDirectCallFrameSupported = false;
		bool bCanDirectNativeInvoke = false;
		uint16 ParmsSize = 0;
		uint16 DirectParmsSize = 0;
		uint16 ReturnValueOffset = MAX_uint16;
		TArray<FScalarSlot, TInlineAllocator<8>> InputSlots;
		FScalarSlot ReturnSlot;
		TArray<FDirectFieldSlot, TInlineAllocator<8>> DirectInputSlots;
		FDirectFieldSlot DirectReturnSlot;
		TArray<const FProperty*, TInlineAllocator<8>> InitProps;
		TArray<const FProperty*, TInlineAllocator<8>> DestroyProps;
		struct FCachedOutParm
		{
			FProperty* Property = nullptr;
			int32 Offset = 0;
		};
		TArray<FCachedOutParm, TInlineAllocator<4>> OutParms;
	};

	inline uint64 HashUtf8Bytes(const uint8* Data, int32 Length)
	{
		uint64 Hash = 14695981039346656037ull;
		for (int32 Index = 0; Index < Length; ++Index)
		{
			Hash ^= Data[Index];
			Hash *= 1099511628211ull;
		}
		return Hash;
	}

	inline uint64 MakeClassMemberKey(const UClass* Cls, uint64 MemberId)
	{
		const uint64 ClassPtr = static_cast<uint64>(reinterpret_cast<uintptr_t>(Cls));
		uint64 Mixed = MemberId ^ (ClassPtr * 11400714819323198485ull);
		Mixed ^= Mixed >> 33;
		Mixed *= 0xff51afd7ed558ccdull;
		Mixed ^= Mixed >> 33;
		return Mixed;
	}

	inline bool IsValidUtf8MemberPath(const uint8* PathData, int32 PathLength)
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
		return true;
	}

	inline bool IsStableClassPrefix(const uint8* PathData, int32 PathLength)
	{
		static constexpr ANSICHAR Prefix[] = "finare-class/";
		static constexpr int32 PrefixLen = UE_ARRAY_COUNT(Prefix) - 1;
		return PathLength >= PrefixLen && FMemory::Memcmp(PathData, Prefix, PrefixLen) == 0;
	}

	inline EScalarKind ClassifyScalarProperty(const FProperty* Property, const FBoolProperty*& OutBoolProp)
	{
		OutBoolProp = nullptr;
		if (Property == nullptr || Property->ArrayDim != 1)
		{
			return EScalarKind::None;
		}
		if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
		{
			OutBoolProp = BoolProp;
			return EScalarKind::Boolean;
		}
		if (CastField<FInt8Property>(Property)) return EScalarKind::Int8;
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			return ByteProp->Enum == nullptr ? EScalarKind::UInt8 : EScalarKind::None;
		}
		if (CastField<FInt16Property>(Property)) return EScalarKind::Int16;
		if (CastField<FUInt16Property>(Property)) return EScalarKind::UInt16;
		if (CastField<FIntProperty>(Property)) return EScalarKind::Int32;
		if (CastField<FUInt32Property>(Property)) return EScalarKind::UInt32;
		if (CastField<FInt64Property>(Property)) return EScalarKind::Int64;
		if (CastField<FUInt64Property>(Property)) return EScalarKind::UInt64;
		if (CastField<FFloatProperty>(Property)) return EScalarKind::Float32;
		if (CastField<FDoubleProperty>(Property)) return EScalarKind::Float64;
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			if (StructProp->Struct != nullptr)
			{
				if (StructProp->Struct->IsChildOf(TBaseStructure<FVector>::Get()))
				{
					return EScalarKind::Vector3;
				}
				if (StructProp->Struct->IsChildOf(TBaseStructure<FRotator>::Get()))
				{
					return EScalarKind::Rotator3;
				}
			}
			return EScalarKind::None;
		}
		if (CastField<FObjectPropertyBase>(Property) &&
			!CastField<FClassProperty>(Property) &&
			!CastField<FSoftObjectProperty>(Property) &&
			!CastField<FWeakObjectProperty>(Property) &&
			!CastField<FLazyObjectProperty>(Property))
		{
			return EScalarKind::ObjectHandle;
		}
		return EScalarKind::None;
	}

	inline EFinareNativeValueKind ToWireKind(EScalarKind Kind)
	{
		switch (Kind)
		{
		case EScalarKind::Void: return EFinareNativeValueKind::Void;
		case EScalarKind::Boolean: return EFinareNativeValueKind::Boolean;
		case EScalarKind::Int8: return EFinareNativeValueKind::Int8;
		case EScalarKind::UInt8: return EFinareNativeValueKind::UInt8;
		case EScalarKind::Int16: return EFinareNativeValueKind::Int16;
		case EScalarKind::UInt16: return EFinareNativeValueKind::UInt16;
		case EScalarKind::Int32: return EFinareNativeValueKind::Int32;
		case EScalarKind::UInt32: return EFinareNativeValueKind::UInt32;
		case EScalarKind::Int64: return EFinareNativeValueKind::Int64;
		case EScalarKind::UInt64: return EFinareNativeValueKind::UInt64;
		case EScalarKind::Float32: return EFinareNativeValueKind::Float32;
		case EScalarKind::Float64: return EFinareNativeValueKind::Float64;
		case EScalarKind::ObjectHandle: return EFinareNativeValueKind::Object;
		case EScalarKind::Vector3: return EFinareNativeValueKind::Vector3;
		case EScalarKind::Rotator3: return EFinareNativeValueKind::Rotator3;
		default: return EFinareNativeValueKind::Void;
		}
	}

	inline EFinareNativeValueKind DirectToWireKind(EDirectValueKind Kind)
	{
		switch (Kind)
		{
		case EDirectValueKind::Void: return EFinareNativeValueKind::Void;
		case EDirectValueKind::Boolean: return EFinareNativeValueKind::Boolean;
		case EDirectValueKind::Int8: return EFinareNativeValueKind::Int8;
		case EDirectValueKind::UInt8: return EFinareNativeValueKind::UInt8;
		case EDirectValueKind::Int16: return EFinareNativeValueKind::Int16;
		case EDirectValueKind::UInt16: return EFinareNativeValueKind::UInt16;
		case EDirectValueKind::Int32: return EFinareNativeValueKind::Int32;
		case EDirectValueKind::UInt32: return EFinareNativeValueKind::UInt32;
		case EDirectValueKind::Int64: return EFinareNativeValueKind::Int64;
		case EDirectValueKind::UInt64: return EFinareNativeValueKind::UInt64;
		case EDirectValueKind::Float32: return EFinareNativeValueKind::Float32;
		case EDirectValueKind::Float64: return EFinareNativeValueKind::Float64;
		case EDirectValueKind::String: return EFinareNativeValueKind::String;
		case EDirectValueKind::Name: return EFinareNativeValueKind::Name;
		case EDirectValueKind::Text: return EFinareNativeValueKind::Text;
		case EDirectValueKind::Vector3: return EFinareNativeValueKind::Vector3;
		case EDirectValueKind::Rotator3: return EFinareNativeValueKind::Rotator3;
		case EDirectValueKind::Transform: return EFinareNativeValueKind::Transform;
		case EDirectValueKind::Enum: return EFinareNativeValueKind::Enum;
		case EDirectValueKind::ObjectHandle: return EFinareNativeValueKind::Object;
		case EDirectValueKind::ClassHandle: return EFinareNativeValueKind::Class;
		case EDirectValueKind::Struct: return EFinareNativeValueKind::Struct;
		case EDirectValueKind::Array: return EFinareNativeValueKind::Array;
		default: return EFinareNativeValueKind::Void;
		}
	}

	inline bool IsDescriptorCompatible(const FFinareNativeValue& Descriptor, EScalarKind Kind)
	{
		if (Descriptor.Flags != EFinareNativeValueFlags::None ||
			Descriptor.Reserved16 != 0 ||
			Descriptor.Auxiliary != 0 ||
			Descriptor.Payload0 != 0 || Descriptor.Payload1 != 0 ||
			Descriptor.Payload2 != 0 || Descriptor.Payload3 != 0)
		{
			return false;
		}
		if (Descriptor.Kind == EFinareNativeValueKind::Void)
		{
			return Descriptor.TypeId == 0;
		}
		return Descriptor.Kind == ToWireKind(Kind) && Descriptor.TypeId == 0;
	}

	inline bool IsDirectDescriptorCompatible(const FFinareNativeValue& Descriptor, const FDirectFieldSlot& Slot)
	{
		if (Slot.Kind == EDirectValueKind::None ||
			Descriptor.Reserved16 != 0 ||
			Descriptor.Auxiliary != 0 ||
			Descriptor.Kind != DirectToWireKind(Slot.Kind))
		{
			return false;
		}
		switch (Slot.Kind)
		{
		case EDirectValueKind::Enum:
			return Slot.TypeId != 0 &&
				Descriptor.TypeId == Slot.TypeId &&
				Descriptor.Flags == EFinareNativeValueFlags::None;
		case EDirectValueKind::Transform:
			return Descriptor.TypeId == 0 &&
				Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked &&
				(Descriptor.Payload1 == 0 || Descriptor.Payload1 == DirectTransformByteSize);
		case EDirectValueKind::String:
		case EDirectValueKind::Name:
		case EDirectValueKind::Text:
			return Descriptor.TypeId == 0 &&
				Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked;
		case EDirectValueKind::Struct:
		case EDirectValueKind::Array:
			return Slot.TypeId != 0 &&
				Descriptor.TypeId == Slot.TypeId &&
				Descriptor.Flags == EFinareNativeValueFlags::ArenaBacked &&
				(Descriptor.Payload3 == 0 || Descriptor.Payload3 == sizeof(FFinareNativeValue));
		default:
			return Descriptor.TypeId == 0 &&
				Descriptor.Flags == EFinareNativeValueFlags::None;
		}
	}

	inline void ReadScalarIntoCell(const void* Container, const FScalarSlot& Slot, FFinareNativeValue& OutCell)
	{
		OutCell = {};
		const uint8* Addr = static_cast<const uint8*>(Container) + Slot.Offset;
		switch (Slot.Kind)
		{
		case EScalarKind::Boolean:
			OutCell.Kind = EFinareNativeValueKind::Boolean;
			OutCell.Payload0 = Slot.BoolProp->GetPropertyValue_InContainer(Container) ? 1ull : 0ull;
			break;
		case EScalarKind::Int8:
			OutCell.Kind = EFinareNativeValueKind::Int8;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int8*>(Addr)));
			break;
		case EScalarKind::UInt8:
			OutCell.Kind = EFinareNativeValueKind::UInt8;
			OutCell.Payload0 = *Addr;
			break;
		case EScalarKind::Int16:
			OutCell.Kind = EFinareNativeValueKind::Int16;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int16*>(Addr)));
			break;
		case EScalarKind::UInt16:
			OutCell.Kind = EFinareNativeValueKind::UInt16;
			OutCell.Payload0 = *reinterpret_cast<const uint16*>(Addr);
			break;
		case EScalarKind::Int32:
			OutCell.Kind = EFinareNativeValueKind::Int32;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int32*>(Addr)));
			break;
		case EScalarKind::UInt32:
			OutCell.Kind = EFinareNativeValueKind::UInt32;
			OutCell.Payload0 = *reinterpret_cast<const uint32*>(Addr);
			break;
		case EScalarKind::Int64:
			OutCell.Kind = EFinareNativeValueKind::Int64;
			OutCell.Payload0 = static_cast<uint64>(*reinterpret_cast<const int64*>(Addr));
			break;
		case EScalarKind::UInt64:
			OutCell.Kind = EFinareNativeValueKind::UInt64;
			OutCell.Payload0 = *reinterpret_cast<const uint64*>(Addr);
			break;
		case EScalarKind::Float32:
		{
			OutCell.Kind = EFinareNativeValueKind::Float32;
			const float Val = *reinterpret_cast<const float*>(Addr);
			OutCell.Payload0 = std::bit_cast<uint32>(Val);
			break;
		}
		case EScalarKind::Float64:
		{
			OutCell.Kind = EFinareNativeValueKind::Float64;
			const double Val = *reinterpret_cast<const double*>(Addr);
			OutCell.Payload0 = std::bit_cast<uint64>(Val);
			break;
		}
		case EScalarKind::Vector3:
		{
			OutCell.Kind = EFinareNativeValueKind::Vector3;
			const FVector& Vec = *reinterpret_cast<const FVector*>(Addr);
			OutCell.Payload0 = std::bit_cast<uint64>(Vec.X);
			OutCell.Payload1 = std::bit_cast<uint64>(Vec.Y);
			OutCell.Payload2 = std::bit_cast<uint64>(Vec.Z);
			break;
		}
		case EScalarKind::Rotator3:
		{
			OutCell.Kind = EFinareNativeValueKind::Rotator3;
			const FRotator& Rot = *reinterpret_cast<const FRotator*>(Addr);
			OutCell.Payload0 = std::bit_cast<uint64>(Rot.Pitch);
			OutCell.Payload1 = std::bit_cast<uint64>(Rot.Yaw);
			OutCell.Payload2 = std::bit_cast<uint64>(Rot.Roll);
			break;
		}
		case EScalarKind::ObjectHandle:
		{
			OutCell.Kind = EFinareNativeValueKind::Object;
			OutCell.Payload0 = 0;
			break;
		}
		default:
			break;
		}
	}

	inline bool WriteScalarFromCell(void* Container, const FScalarSlot& Slot, const FFinareNativeValue& Cell)
	{
		if (Cell.Flags != EFinareNativeValueFlags::None ||
			Cell.Reserved16 != 0 ||
			Cell.Auxiliary != 0 ||
			Cell.TypeId != 0 ||
			Cell.Payload3 != 0)
		{
			return false;
		}
		if (Cell.Kind != ToWireKind(Slot.Kind))
		{
			return false;
		}
		if (Slot.Kind != EScalarKind::Vector3 && Slot.Kind != EScalarKind::Rotator3 &&
			(Cell.Payload1 != 0 || Cell.Payload2 != 0))
		{
			return false;
		}
		uint8* Addr = static_cast<uint8*>(Container) + Slot.Offset;
		switch (Slot.Kind)
		{
		case EScalarKind::Boolean:
			if (Cell.Payload0 > 1ull) return false;
			Slot.BoolProp->SetPropertyValue_InContainer(Container, Cell.Payload0 != 0ull);
			return true;
		case EScalarKind::Int8:
			if (static_cast<int64>(Cell.Payload0) < MIN_int8 || static_cast<int64>(Cell.Payload0) > MAX_int8) return false;
			*reinterpret_cast<int8*>(Addr) = static_cast<int8>(static_cast<int64>(Cell.Payload0));
			return true;
		case EScalarKind::UInt8:
			if (Cell.Payload0 > MAX_uint8) return false;
			*Addr = static_cast<uint8>(Cell.Payload0);
			return true;
		case EScalarKind::Int16:
			if (static_cast<int64>(Cell.Payload0) < MIN_int16 || static_cast<int64>(Cell.Payload0) > MAX_int16) return false;
			*reinterpret_cast<int16*>(Addr) = static_cast<int16>(static_cast<int64>(Cell.Payload0));
			return true;
		case EScalarKind::UInt16:
			if (Cell.Payload0 > MAX_uint16) return false;
			*reinterpret_cast<uint16*>(Addr) = static_cast<uint16>(Cell.Payload0);
			return true;
		case EScalarKind::Int32:
			if (static_cast<int64>(Cell.Payload0) < MIN_int32 || static_cast<int64>(Cell.Payload0) > MAX_int32) return false;
			*reinterpret_cast<int32*>(Addr) = static_cast<int32>(static_cast<int64>(Cell.Payload0));
			return true;
		case EScalarKind::UInt32:
			if (Cell.Payload0 > MAX_uint32) return false;
			*reinterpret_cast<uint32*>(Addr) = static_cast<uint32>(Cell.Payload0);
			return true;
		case EScalarKind::Int64:
			*reinterpret_cast<int64*>(Addr) = static_cast<int64>(Cell.Payload0);
			return true;
		case EScalarKind::UInt64:
			*reinterpret_cast<uint64*>(Addr) = Cell.Payload0;
			return true;
		case EScalarKind::Float32:
		{
			if ((Cell.Payload0 >> 32) != 0) return false;
			const float Val = std::bit_cast<float>(static_cast<uint32>(Cell.Payload0));
			*reinterpret_cast<float*>(Addr) = Val;
			return true;
		}
		case EScalarKind::Float64:
		{
			const double Val = std::bit_cast<double>(Cell.Payload0);
			*reinterpret_cast<double*>(Addr) = Val;
			return true;
		}
		case EScalarKind::Vector3:
		{
			FVector& Vec = *reinterpret_cast<FVector*>(Addr);
			Vec.X = std::bit_cast<double>(Cell.Payload0);
			Vec.Y = std::bit_cast<double>(Cell.Payload1);
			Vec.Z = std::bit_cast<double>(Cell.Payload2);
			return true;
		}
		case EScalarKind::Rotator3:
		{
			FRotator& Rot = *reinterpret_cast<FRotator*>(Addr);
			Rot.Pitch = std::bit_cast<double>(Cell.Payload0);
			Rot.Yaw = std::bit_cast<double>(Cell.Payload1);
			Rot.Roll = std::bit_cast<double>(Cell.Payload2);
			return true;
		}
		default:
			return false;
		}
	}

	TSharedPtr<FCachedStructSchema> BuildOrGetStructSchema(
		const UScriptStruct* Struct,
		FStructSchemaCache& Cache,
		uint32 Depth);

	inline bool BuildDirectFieldSlot(
		FProperty* Property,
		bool bUsePropertyOffset,
		FStructSchemaCache& SchemaCache,
		uint32 Depth,
		FDirectFieldSlot& OutSlot)
	{
		OutSlot = {};
		if (Property == nullptr || Property->ArrayDim != 1 || Depth > DirectMaxContainerDepth)
		{
			return false;
		}
		OutSlot.Property = Property;
		OutSlot.Offset = bUsePropertyOffset ? Property->GetOffset_ForInternal() : 0;

		if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
		{
			OutSlot.Kind = EDirectValueKind::Boolean;
			OutSlot.BoolProp = BoolProp;
			return true;
		}
		if (CastField<FInt8Property>(Property)) { OutSlot.Kind = EDirectValueKind::Int8; return true; }
		if (const FByteProperty* ByteProp = CastField<FByteProperty>(Property))
		{
			if (ByteProp->Enum == nullptr)
			{
				OutSlot.Kind = EDirectValueKind::UInt8;
				return true;
			}
			const uint64 TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(ByteProp->Enum->GetPathName());
			if (TypeId == 0) return false;
			OutSlot.Kind = EDirectValueKind::Enum;
			OutSlot.ByteEnumProp = ByteProp;
			OutSlot.TypeId = TypeId;
			return true;
		}
		if (CastField<FInt16Property>(Property)) { OutSlot.Kind = EDirectValueKind::Int16; return true; }
		if (CastField<FUInt16Property>(Property)) { OutSlot.Kind = EDirectValueKind::UInt16; return true; }
		if (CastField<FIntProperty>(Property)) { OutSlot.Kind = EDirectValueKind::Int32; return true; }
		if (CastField<FUInt32Property>(Property)) { OutSlot.Kind = EDirectValueKind::UInt32; return true; }
		if (CastField<FInt64Property>(Property)) { OutSlot.Kind = EDirectValueKind::Int64; return true; }
		if (CastField<FUInt64Property>(Property)) { OutSlot.Kind = EDirectValueKind::UInt64; return true; }
		if (CastField<FFloatProperty>(Property)) { OutSlot.Kind = EDirectValueKind::Float32; return true; }
		if (CastField<FDoubleProperty>(Property)) { OutSlot.Kind = EDirectValueKind::Float64; return true; }
		if (CastField<FStrProperty>(Property)) { OutSlot.Kind = EDirectValueKind::String; return true; }
		if (CastField<FNameProperty>(Property)) { OutSlot.Kind = EDirectValueKind::Name; return true; }
		if (CastField<FTextProperty>(Property)) { OutSlot.Kind = EDirectValueKind::Text; return true; }
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			if (EnumProp->GetEnum() == nullptr || EnumProp->GetUnderlyingProperty() == nullptr) return false;
			const uint64 TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(EnumProp->GetEnum()->GetPathName());
			if (TypeId == 0) return false;
			OutSlot.Kind = EDirectValueKind::Enum;
			OutSlot.EnumProp = EnumProp;
			OutSlot.TypeId = TypeId;
			return true;
		}
		if (const FClassProperty* ClassProp = CastField<FClassProperty>(Property))
		{
			OutSlot.Kind = EDirectValueKind::ClassHandle;
			OutSlot.ObjectProp = ClassProp;
			return true;
		}
		if (const FObjectPropertyBase* ObjectProp = CastField<FObjectPropertyBase>(Property))
		{
			if (CastField<FSoftObjectProperty>(Property) ||
				CastField<FWeakObjectProperty>(Property) ||
				CastField<FLazyObjectProperty>(Property))
			{
				return false;
			}
			OutSlot.Kind = EDirectValueKind::ObjectHandle;
			OutSlot.ObjectProp = ObjectProp;
			return true;
		}
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			const UScriptStruct* Struct = StructProp->Struct;
			if (Struct == nullptr) return false;
			if (Struct->IsChildOf(TBaseStructure<FVector>::Get()))
			{
				OutSlot.Kind = EDirectValueKind::Vector3;
				OutSlot.StructProp = StructProp;
				return true;
			}
			if (Struct->IsChildOf(TBaseStructure<FRotator>::Get()))
			{
				OutSlot.Kind = EDirectValueKind::Rotator3;
				OutSlot.StructProp = StructProp;
				return true;
			}
			if (Struct->IsChildOf(TBaseStructure<FTransform>::Get()))
			{
				OutSlot.Kind = EDirectValueKind::Transform;
				OutSlot.StructProp = StructProp;
				return true;
			}
			TSharedPtr<FCachedStructSchema> Schema = BuildOrGetStructSchema(Struct, SchemaCache, Depth + 1);
			if (!Schema.IsValid() || !Schema->bSupported)
			{
				return false;
			}
			OutSlot.Kind = EDirectValueKind::Struct;
			OutSlot.StructProp = StructProp;
			OutSlot.StructSchema = MoveTemp(Schema);
			OutSlot.TypeId = OutSlot.StructSchema->TypeId;
			return true;
		}
		if (const FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
		{
			if (ArrayProp->Inner == nullptr) return false;
			// Keep soft-object arrays on canonical path where they convert to string cells.
			if (CastField<FSoftObjectProperty>(ArrayProp->Inner) != nullptr ||
				CastField<FSoftClassProperty>(ArrayProp->Inner) != nullptr)
			{
				return false;
			}
			const FString NativeName = UE::Finare::PropertyValueCodec::ContainerValueNativeName(*Property);
			const uint64 TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(NativeName);
			if (TypeId == 0) return false;
			TSharedPtr<FDirectFieldSlot> ElementSlot = MakeShared<FDirectFieldSlot>();
			if (!BuildDirectFieldSlot(ArrayProp->Inner, false, SchemaCache, Depth + 1, *ElementSlot))
			{
				return false;
			}
			OutSlot.Kind = EDirectValueKind::Array;
			OutSlot.ArrayProp = ArrayProp;
			OutSlot.ElementSlot = MoveTemp(ElementSlot);
			OutSlot.TypeId = TypeId;
			return true;
		}
		return false;
	}

	inline TSharedPtr<FCachedStructSchema> BuildOrGetStructSchema(
		const UScriptStruct* Struct,
		FStructSchemaCache& Cache,
		uint32 Depth)
	{
		if (Struct == nullptr || Depth > DirectMaxContainerDepth)
		{
			return nullptr;
		}
		if (const TSharedPtr<FCachedStructSchema>* Found = Cache.Find(Struct))
		{
			if (Found->IsValid() && (*Found)->Struct.Get() == Struct)
			{
				return *Found;
			}
			Cache.Remove(Struct);
		}
		TSharedPtr<FCachedStructSchema> Schema = MakeShared<FCachedStructSchema>();
		Schema->Struct = Struct;
		Schema->StructSize = Struct->GetStructureSize();
		Schema->TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(Struct->GetPathName());
		Schema->bSupported = false;
		Cache.Add(Struct, Schema);

		if (Schema->TypeId == 0)
		{
			return Schema;
		}
		const TArray<FProperty*>& Fields = UE::Finare::Invocation::Private::ReflectedStructFields(Struct);
		if (Fields.IsEmpty())
		{
			return Schema;
		}
		Schema->Fields.Reserve(Fields.Num());
		for (FProperty* Field : Fields)
		{
			FDirectFieldSlot Slot;
			if (!BuildDirectFieldSlot(Field, true, Cache, Depth, Slot))
			{
				Schema->Fields.Reset();
				return Schema;
			}
			Schema->Fields.Add(MoveTemp(Slot));
		}
		Schema->bSupported = true;
		return Schema;
	}

	inline EDirectEncodeStatus TryEncodeDirectToArena(
		const void* BasePtr,
		const FDirectFieldSlot& Slot,
		FFinareObjectRegistry& Registry,
		uint8* ByteBuffer,
		uint32 ByteCapacity,
		uint32& InOutByteCursor,
		FFinareNativeValue& OutCell,
		uint32 Depth,
		FFinareInvocationResult& OutResult)
	{
		if (Depth > DirectMaxContainerDepth)
		{
			return EDirectEncodeStatus::Fallback;
		}
		OutCell = {};
		const uint8* Addr = static_cast<const uint8*>(BasePtr) + Slot.Offset;
		switch (Slot.Kind)
		{
		case EDirectValueKind::Boolean:
			OutCell.Kind = EFinareNativeValueKind::Boolean;
			OutCell.Payload0 = Slot.BoolProp->GetPropertyValue(Addr) ? 1ull : 0ull;
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Int8:
			OutCell.Kind = EFinareNativeValueKind::Int8;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int8*>(Addr)));
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::UInt8:
			OutCell.Kind = EFinareNativeValueKind::UInt8;
			OutCell.Payload0 = *Addr;
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Int16:
			OutCell.Kind = EFinareNativeValueKind::Int16;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int16*>(Addr)));
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::UInt16:
			OutCell.Kind = EFinareNativeValueKind::UInt16;
			OutCell.Payload0 = *reinterpret_cast<const uint16*>(Addr);
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Int32:
			OutCell.Kind = EFinareNativeValueKind::Int32;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int32*>(Addr)));
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::UInt32:
			OutCell.Kind = EFinareNativeValueKind::UInt32;
			OutCell.Payload0 = *reinterpret_cast<const uint32*>(Addr);
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Int64:
			OutCell.Kind = EFinareNativeValueKind::Int64;
			OutCell.Payload0 = static_cast<uint64>(*reinterpret_cast<const int64*>(Addr));
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::UInt64:
			OutCell.Kind = EFinareNativeValueKind::UInt64;
			OutCell.Payload0 = *reinterpret_cast<const uint64*>(Addr);
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Float32:
			OutCell.Kind = EFinareNativeValueKind::Float32;
			OutCell.Payload0 = std::bit_cast<uint32>(*reinterpret_cast<const float*>(Addr));
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Float64:
			OutCell.Kind = EFinareNativeValueKind::Float64;
			OutCell.Payload0 = std::bit_cast<uint64>(*reinterpret_cast<const double*>(Addr));
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::Enum:
			OutCell.Kind = EFinareNativeValueKind::Enum;
			OutCell.TypeId = Slot.TypeId;
			if (Slot.EnumProp != nullptr)
			{
				OutCell.Payload0 = static_cast<uint64>(
					Slot.EnumProp->GetUnderlyingProperty()->GetSignedIntPropertyValue(Addr));
			}
			else if (Slot.ByteEnumProp != nullptr)
			{
				OutCell.Payload0 = static_cast<uint64>(*Addr);
			}
			else
			{
				return EDirectEncodeStatus::Fallback;
			}
			return EDirectEncodeStatus::Success;
		case EDirectValueKind::ObjectHandle:
		case EDirectValueKind::ClassHandle:
		{
			UObject* Object = Slot.ObjectProp->GetObjectPropertyValue(Addr);
			const bool bIsClass = Slot.Kind == EDirectValueKind::ClassHandle;
			OutCell.Kind = bIsClass ? EFinareNativeValueKind::Class : EFinareNativeValueKind::Object;
			if (Object != nullptr)
			{
				FFinareObjectHandleResult HandleResult;
				const FFinareObjectHandle Handle = Registry.RegisterObject(Object, HandleResult);
				if (!HandleResult.IsSuccess())
				{
					OutResult.Error = EFinareInvocationError::ObjectHandleFailure;
					OutResult.HandleError = HandleResult.Error;
					OutResult.Message = MoveTemp(HandleResult.Message);
					return EDirectEncodeStatus::HandleError;
				}
				OutCell.Payload0 = Handle.Value;
			}
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Vector3:
		{
			const FVector& Vec = *reinterpret_cast<const FVector*>(Addr);
			OutCell.Kind = EFinareNativeValueKind::Vector3;
			OutCell.Payload0 = std::bit_cast<uint64>(Vec.X);
			OutCell.Payload1 = std::bit_cast<uint64>(Vec.Y);
			OutCell.Payload2 = std::bit_cast<uint64>(Vec.Z);
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Rotator3:
		{
			const FRotator& Rot = *reinterpret_cast<const FRotator*>(Addr);
			OutCell.Kind = EFinareNativeValueKind::Rotator3;
			OutCell.Payload0 = std::bit_cast<uint64>(Rot.Pitch);
			OutCell.Payload1 = std::bit_cast<uint64>(Rot.Yaw);
			OutCell.Payload2 = std::bit_cast<uint64>(Rot.Roll);
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Transform:
		{
			if (InOutByteCursor > ByteCapacity || DirectTransformByteSize > ByteCapacity - InOutByteCursor)
			{
				return EDirectEncodeStatus::BufferTooSmall;
			}
			const FTransform& Transform = *reinterpret_cast<const FTransform*>(Addr);
			const FQuat Rotation = Transform.GetRotation();
			const FVector Translation = Transform.GetTranslation();
			const FVector Scale = Transform.GetScale3D();
			const double Values[10] = {
				Rotation.X, Rotation.Y, Rotation.Z, Rotation.W,
				Translation.X, Translation.Y, Translation.Z,
				Scale.X, Scale.Y, Scale.Z
			};
			if (ByteBuffer == nullptr) return EDirectEncodeStatus::BufferTooSmall;
			FMemory::Memcpy(ByteBuffer + InOutByteCursor, Values, DirectTransformByteSize);
			OutCell.Kind = EFinareNativeValueKind::Transform;
			OutCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			OutCell.Payload0 = InOutByteCursor;
			OutCell.Payload1 = DirectTransformByteSize;
			InOutByteCursor += DirectTransformByteSize;
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::String:
		{
			const FString& Str = *reinterpret_cast<const FString*>(Addr);
			const FTCHARToUTF8 Utf8(*Str);
			const uint32 Utf8Len = static_cast<uint32>(Utf8.Length());
			if (InOutByteCursor > ByteCapacity || Utf8Len > ByteCapacity - InOutByteCursor)
			{
				return EDirectEncodeStatus::BufferTooSmall;
			}
			if (Utf8Len > 0)
			{
				if (ByteBuffer == nullptr) return EDirectEncodeStatus::BufferTooSmall;
				FMemory::Memcpy(ByteBuffer + InOutByteCursor, Utf8.Get(), Utf8Len);
			}
			OutCell.Kind = EFinareNativeValueKind::String;
			OutCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			OutCell.Payload0 = InOutByteCursor;
			OutCell.Payload1 = Utf8Len;
			InOutByteCursor += Utf8Len;
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Name:
		{
			const FString Str = reinterpret_cast<const FName*>(Addr)->ToString();
			const FTCHARToUTF8 Utf8(*Str);
			const uint32 Utf8Len = static_cast<uint32>(Utf8.Length());
			if (InOutByteCursor > ByteCapacity || Utf8Len > ByteCapacity - InOutByteCursor)
			{
				return EDirectEncodeStatus::BufferTooSmall;
			}
			if (Utf8Len > 0)
			{
				if (ByteBuffer == nullptr) return EDirectEncodeStatus::BufferTooSmall;
				FMemory::Memcpy(ByteBuffer + InOutByteCursor, Utf8.Get(), Utf8Len);
			}
			OutCell.Kind = EFinareNativeValueKind::Name;
			OutCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			OutCell.Payload0 = InOutByteCursor;
			OutCell.Payload1 = Utf8Len;
			InOutByteCursor += Utf8Len;
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Text:
		{
			const FString Str = reinterpret_cast<const FText*>(Addr)->ToString();
			const FTCHARToUTF8 Utf8(*Str);
			const uint32 Utf8Len = static_cast<uint32>(Utf8.Length());
			if (InOutByteCursor > ByteCapacity || Utf8Len > ByteCapacity - InOutByteCursor)
			{
				return EDirectEncodeStatus::BufferTooSmall;
			}
			if (Utf8Len > 0)
			{
				if (ByteBuffer == nullptr) return EDirectEncodeStatus::BufferTooSmall;
				FMemory::Memcpy(ByteBuffer + InOutByteCursor, Utf8.Get(), Utf8Len);
			}
			OutCell.Kind = EFinareNativeValueKind::Text;
			OutCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			OutCell.Payload0 = InOutByteCursor;
			OutCell.Payload1 = Utf8Len;
			InOutByteCursor += Utf8Len;
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Struct:
		{
			const FCachedStructSchema* Schema = Slot.StructSchema.Get();
			if (Schema == nullptr || !Schema->bSupported)
			{
				return EDirectEncodeStatus::Fallback;
			}
			const int32 FieldCount = Schema->Fields.Num();
			const uint64 DescriptorBytes = static_cast<uint64>(FieldCount) * sizeof(FFinareNativeValue);
			if (InOutByteCursor > ByteCapacity || DescriptorBytes > ByteCapacity - InOutByteCursor || ByteBuffer == nullptr)
			{
				return EDirectEncodeStatus::BufferTooSmall;
			}
			const uint32 DescriptorOffset = InOutByteCursor;
			InOutByteCursor += static_cast<uint32>(DescriptorBytes);
			for (int32 Index = 0; Index < FieldCount; ++Index)
			{
				FFinareNativeValue ChildCell;
				const EDirectEncodeStatus Status = TryEncodeDirectToArena(
					Addr,
					Schema->Fields[Index],
					Registry,
					ByteBuffer,
					ByteCapacity,
					InOutByteCursor,
					ChildCell,
					Depth + 1,
					OutResult);
				if (Status != EDirectEncodeStatus::Success)
				{
					return Status;
				}
				FMemory::Memcpy(
					ByteBuffer + DescriptorOffset + Index * sizeof(FFinareNativeValue),
					&ChildCell,
					sizeof(ChildCell));
			}
			OutCell.Kind = EFinareNativeValueKind::Struct;
			OutCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			OutCell.TypeId = Schema->TypeId;
			OutCell.Payload0 = DescriptorOffset;
			OutCell.Payload1 = DescriptorBytes;
			OutCell.Payload2 = static_cast<uint64>(FieldCount);
			OutCell.Payload3 = sizeof(FFinareNativeValue);
			return EDirectEncodeStatus::Success;
		}
		case EDirectValueKind::Array:
		{
			const FDirectFieldSlot* ElementSlot = Slot.ElementSlot.Get();
			if (Slot.ArrayProp == nullptr || ElementSlot == nullptr)
			{
				return EDirectEncodeStatus::Fallback;
			}
			FScriptArrayHelper ArrayHelper(Slot.ArrayProp, const_cast<uint8*>(Addr));
			const int32 Count = ArrayHelper.Num();
			const uint64 DescriptorBytes = static_cast<uint64>(Count) * sizeof(FFinareNativeValue);
			if (InOutByteCursor > ByteCapacity || DescriptorBytes > ByteCapacity - InOutByteCursor ||
				(DescriptorBytes > 0 && ByteBuffer == nullptr))
			{
				return EDirectEncodeStatus::BufferTooSmall;
			}
			const uint32 DescriptorOffset = InOutByteCursor;
			InOutByteCursor += static_cast<uint32>(DescriptorBytes);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				FFinareNativeValue ChildCell;
				const EDirectEncodeStatus Status = TryEncodeDirectToArena(
					ArrayHelper.GetRawPtr(Index),
					*ElementSlot,
					Registry,
					ByteBuffer,
					ByteCapacity,
					InOutByteCursor,
					ChildCell,
					Depth + 1,
					OutResult);
				if (Status != EDirectEncodeStatus::Success)
				{
					return Status;
				}
				FMemory::Memcpy(
					ByteBuffer + DescriptorOffset + Index * sizeof(FFinareNativeValue),
					&ChildCell,
					sizeof(ChildCell));
			}
			OutCell.Kind = EFinareNativeValueKind::Array;
			OutCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			OutCell.TypeId = Slot.TypeId;
			OutCell.Payload0 = DescriptorOffset;
			OutCell.Payload1 = DescriptorBytes;
			OutCell.Payload2 = static_cast<uint64>(Count);
			OutCell.Payload3 = sizeof(FFinareNativeValue);
			return EDirectEncodeStatus::Success;
		}
		default:
			return EDirectEncodeStatus::Fallback;
		}
	}

	inline bool TryDecodeDirectFromArena(
		const FFinareNativeValue& Cell,
		const uint8* ByteBuffer,
		uint32 EntryByteCount,
		const FDirectFieldSlot& Slot,
		FFinareObjectRegistry& Registry,
		void* BasePtr,
		uint32 Depth,
		bool& bOutFatalError,
		FFinareInvocationResult& OutResult)
	{
		bOutFatalError = false;
		if (Depth > DirectMaxContainerDepth || Cell.Reserved16 != 0 || Cell.Auxiliary != 0 ||
			Cell.Kind != DirectToWireKind(Slot.Kind))
		{
			return false;
		}
		uint8* Addr = static_cast<uint8*>(BasePtr) + Slot.Offset;
		switch (Slot.Kind)
		{
		case EDirectValueKind::Boolean:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload0 > 1ull || Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			Slot.BoolProp->SetPropertyValue(Addr, Cell.Payload0 != 0ull);
			return true;
		case EDirectValueKind::Int8:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				static_cast<int64>(Cell.Payload0) < MIN_int8 || static_cast<int64>(Cell.Payload0) > MAX_int8)
			{
				return false;
			}
			*reinterpret_cast<int8*>(Addr) = static_cast<int8>(static_cast<int64>(Cell.Payload0));
			return true;
		case EDirectValueKind::UInt8:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > MAX_uint8)
			{
				return false;
			}
			*Addr = static_cast<uint8>(Cell.Payload0);
			return true;
		case EDirectValueKind::Int16:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				static_cast<int64>(Cell.Payload0) < MIN_int16 || static_cast<int64>(Cell.Payload0) > MAX_int16)
			{
				return false;
			}
			*reinterpret_cast<int16*>(Addr) = static_cast<int16>(static_cast<int64>(Cell.Payload0));
			return true;
		case EDirectValueKind::UInt16:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > MAX_uint16)
			{
				return false;
			}
			*reinterpret_cast<uint16*>(Addr) = static_cast<uint16>(Cell.Payload0);
			return true;
		case EDirectValueKind::Int32:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				static_cast<int64>(Cell.Payload0) < MIN_int32 || static_cast<int64>(Cell.Payload0) > MAX_int32)
			{
				return false;
			}
			*reinterpret_cast<int32*>(Addr) = static_cast<int32>(static_cast<int64>(Cell.Payload0));
			return true;
		case EDirectValueKind::UInt32:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > MAX_uint32)
			{
				return false;
			}
			*reinterpret_cast<uint32*>(Addr) = static_cast<uint32>(Cell.Payload0);
			return true;
		case EDirectValueKind::Int64:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			*reinterpret_cast<int64*>(Addr) = static_cast<int64>(Cell.Payload0);
			return true;
		case EDirectValueKind::UInt64:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			*reinterpret_cast<uint64*>(Addr) = Cell.Payload0;
			return true;
		case EDirectValueKind::Float32:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				(Cell.Payload0 >> 32) != 0)
			{
				return false;
			}
			*reinterpret_cast<float*>(Addr) = std::bit_cast<float>(static_cast<uint32>(Cell.Payload0));
			return true;
		case EDirectValueKind::Float64:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			*reinterpret_cast<double*>(Addr) = std::bit_cast<double>(Cell.Payload0);
			return true;
		case EDirectValueKind::Enum:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != Slot.TypeId ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			if (Slot.EnumProp != nullptr)
			{
				Slot.EnumProp->GetUnderlyingProperty()->SetIntPropertyValue(Addr, static_cast<int64>(Cell.Payload0));
				return true;
			}
			if (Slot.ByteEnumProp != nullptr && Cell.Payload0 <= MAX_uint8)
			{
				*Addr = static_cast<uint8>(Cell.Payload0);
				return true;
			}
			return false;
		case EDirectValueKind::Vector3:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			{
				FVector& Vec = *reinterpret_cast<FVector*>(Addr);
				Vec.X = std::bit_cast<double>(Cell.Payload0);
				Vec.Y = std::bit_cast<double>(Cell.Payload1);
				Vec.Z = std::bit_cast<double>(Cell.Payload2);
			}
			return true;
		case EDirectValueKind::Rotator3:
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			{
				FRotator& Rot = *reinterpret_cast<FRotator*>(Addr);
				Rot.Pitch = std::bit_cast<double>(Cell.Payload0);
				Rot.Yaw = std::bit_cast<double>(Cell.Payload1);
				Rot.Roll = std::bit_cast<double>(Cell.Payload2);
			}
			return true;
		case EDirectValueKind::Transform:
		{
			if (Cell.Flags != EFinareNativeValueFlags::ArenaBacked || Cell.TypeId != 0 ||
				Cell.Payload1 != DirectTransformByteSize || Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > EntryByteCount || DirectTransformByteSize > EntryByteCount - Cell.Payload0 ||
				ByteBuffer == nullptr)
			{
				return false;
			}
			double V[10];
			FMemory::Memcpy(V, ByteBuffer + Cell.Payload0, DirectTransformByteSize);
			*reinterpret_cast<FTransform*>(Addr) = FTransform(
				FQuat(V[0], V[1], V[2], V[3]),
				FVector(V[4], V[5], V[6]),
				FVector(V[7], V[8], V[9]));
			return true;
		}
		case EDirectValueKind::String:
		{
			if (Cell.Flags != EFinareNativeValueFlags::ArenaBacked || Cell.TypeId != 0 ||
				Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > EntryByteCount || Cell.Payload1 > EntryByteCount - Cell.Payload0 ||
				Cell.Payload1 > static_cast<uint64>(MAX_int32))
			{
				return false;
			}
			FString& Str = *reinterpret_cast<FString*>(Addr);
			if (Cell.Payload1 == 0)
			{
				Str.Reset();
				return true;
			}
			if (ByteBuffer == nullptr) return false;
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const UTF8CHAR*>(ByteBuffer + Cell.Payload0),
				static_cast<int32>(Cell.Payload1));
			Str = FString(Converted.Length(), Converted.Get());
			return true;
		}
		case EDirectValueKind::Name:
		{
			if (Cell.Flags != EFinareNativeValueFlags::ArenaBacked || Cell.TypeId != 0 ||
				Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > EntryByteCount || Cell.Payload1 > EntryByteCount - Cell.Payload0 ||
				Cell.Payload1 > static_cast<uint64>(MAX_int32))
			{
				return false;
			}
			FName& Name = *reinterpret_cast<FName*>(Addr);
			if (Cell.Payload1 == 0)
			{
				Name = NAME_None;
				return true;
			}
			if (ByteBuffer == nullptr) return false;
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const UTF8CHAR*>(ByteBuffer + Cell.Payload0),
				static_cast<int32>(Cell.Payload1));
			Name = FName(FStringView(Converted.Get(), Converted.Length()));
			return true;
		}
		case EDirectValueKind::Text:
		{
			if (Cell.Flags != EFinareNativeValueFlags::ArenaBacked || Cell.TypeId != 0 ||
				Cell.Payload2 != 0 || Cell.Payload3 != 0 ||
				Cell.Payload0 > EntryByteCount || Cell.Payload1 > EntryByteCount - Cell.Payload0 ||
				Cell.Payload1 > static_cast<uint64>(MAX_int32))
			{
				return false;
			}
			FText& Text = *reinterpret_cast<FText*>(Addr);
			if (Cell.Payload1 == 0)
			{
				Text = FText::GetEmpty();
				return true;
			}
			if (ByteBuffer == nullptr) return false;
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const UTF8CHAR*>(ByteBuffer + Cell.Payload0),
				static_cast<int32>(Cell.Payload1));
			Text = FText::FromString(FString(Converted.Length(), Converted.Get()));
			return true;
		}
		case EDirectValueKind::ObjectHandle:
		case EDirectValueKind::ClassHandle:
		{
			if (Cell.Flags != EFinareNativeValueFlags::None || Cell.TypeId != 0 ||
				Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
			{
				return false;
			}
			const FFinareObjectHandle Handle{Cell.Payload0};
			if (Handle.IsNull())
			{
				Slot.ObjectProp->SetObjectPropertyValue(Addr, nullptr);
				return true;
			}
			FFinareObjectHandleResult HandleResult;
			UObject* Resolved = Registry.ResolveObject(Handle, HandleResult);
			if (!HandleResult.IsSuccess())
			{
				OutResult.Error = EFinareInvocationError::ObjectHandleFailure;
				OutResult.HandleError = HandleResult.Error;
				OutResult.Message = MoveTemp(HandleResult.Message);
				bOutFatalError = true;
				return false;
			}
			if (Slot.Kind == EDirectValueKind::ClassHandle)
			{
				UClass* ClassObj = Cast<UClass>(Resolved);
				const FClassProperty* ClassProp = CastField<FClassProperty>(Slot.ObjectProp);
				if (ClassObj == nullptr || ClassProp == nullptr ||
					(ClassProp->MetaClass != nullptr && !ClassObj->IsChildOf(ClassProp->MetaClass)))
				{
					return false;
				}
				Slot.ObjectProp->SetObjectPropertyValue(Addr, ClassObj);
			}
			else
			{
				if (Resolved == nullptr ||
					(Slot.ObjectProp->PropertyClass != nullptr && !Resolved->IsA(Slot.ObjectProp->PropertyClass)))
				{
					return false;
				}
				Slot.ObjectProp->SetObjectPropertyValue(Addr, Resolved);
			}
			return true;
		}
		case EDirectValueKind::Struct:
		{
			const FCachedStructSchema* Schema = Slot.StructSchema.Get();
			if (Schema == nullptr || !Schema->bSupported)
			{
				return false;
			}
			const int32 FieldCount = Schema->Fields.Num();
			const uint64 DescriptorBytes = static_cast<uint64>(FieldCount) * sizeof(FFinareNativeValue);
			if (Cell.Flags != EFinareNativeValueFlags::ArenaBacked ||
				Cell.TypeId != Schema->TypeId ||
				Cell.Payload2 != static_cast<uint64>(FieldCount) ||
				Cell.Payload3 != sizeof(FFinareNativeValue) ||
				Cell.Payload1 != DescriptorBytes ||
				Cell.Payload0 > EntryByteCount ||
				DescriptorBytes > EntryByteCount - Cell.Payload0 ||
				ByteBuffer == nullptr)
			{
				return false;
			}
			for (int32 Index = 0; Index < FieldCount; ++Index)
			{
				FFinareNativeValue ChildCell;
				FMemory::Memcpy(
					&ChildCell,
					ByteBuffer + Cell.Payload0 + Index * sizeof(FFinareNativeValue),
					sizeof(ChildCell));
				if (!TryDecodeDirectFromArena(
					ChildCell,
					ByteBuffer,
					EntryByteCount,
					Schema->Fields[Index],
					Registry,
					Addr,
					Depth + 1,
					bOutFatalError,
					OutResult))
				{
					return false;
				}
			}
			return true;
		}
		case EDirectValueKind::Array:
		{
			const FDirectFieldSlot* ElementSlot = Slot.ElementSlot.Get();
			if (Slot.ArrayProp == nullptr || ElementSlot == nullptr)
			{
				return false;
			}
			if (Cell.Flags != EFinareNativeValueFlags::ArenaBacked ||
				Cell.TypeId != Slot.TypeId ||
				Cell.Payload2 > static_cast<uint64>(MAX_int32) ||
				Cell.Payload3 != sizeof(FFinareNativeValue))
			{
				return false;
			}
			const uint64 Count = Cell.Payload2;
			if (Count > static_cast<uint64>(MAX_uint32) / sizeof(FFinareNativeValue))
			{
				return false;
			}
			const uint64 DescriptorBytes = Count * sizeof(FFinareNativeValue);
			if (Cell.Payload1 != DescriptorBytes ||
				Cell.Payload0 > EntryByteCount ||
				DescriptorBytes > EntryByteCount - Cell.Payload0 ||
				(DescriptorBytes > 0 && ByteBuffer == nullptr))
			{
				return false;
			}
			FScriptArrayHelper ArrayHelper(Slot.ArrayProp, Addr);
			ArrayHelper.Resize(static_cast<int32>(Count));
			for (int32 Index = 0; Index < static_cast<int32>(Count); ++Index)
			{
				FFinareNativeValue ChildCell;
				FMemory::Memcpy(
					&ChildCell,
					ByteBuffer + Cell.Payload0 + Index * sizeof(FFinareNativeValue),
					sizeof(ChildCell));
				if (!TryDecodeDirectFromArena(
					ChildCell,
					ByteBuffer,
					EntryByteCount,
					*ElementSlot,
					Registry,
					ArrayHelper.GetRawPtr(Index),
					Depth + 1,
					bOutFatalError,
					OutResult))
				{
					return false;
				}
			}
			return true;
		}
		default:
			return false;
		}
	}

	inline void BuildPropertyEntry(
		UClass* TargetClass,
		UClass* ReceiverClass,
		FProperty* Property,
		const uint8* PathData,
		int32 PathLength,
		uint64 MemberId,
		FStructSchemaCache& SchemaCache,
		FCachedPropertyEntry& OutEntry)
	{
		OutEntry = {};
		if (PathData != nullptr && PathLength > 0)
		{
			OutEntry.PathBytes.Append(PathData, PathLength);
		}
		OutEntry.TargetClass = TargetClass;
		OutEntry.ReceiverClass = ReceiverClass;
		OutEntry.MemberId = MemberId;
		OutEntry.Property = Property;
		const FBoolProperty* BoolProp = nullptr;
		const EScalarKind PropKind = ClassifyScalarProperty(Property, BoolProp);
		// Keep ObjectHandle out of the raw scalar property fast-path so property
		// reads/writes continue to register handles through FFinareObjectRegistry.
		OutEntry.Scalar.Kind = PropKind == EScalarKind::ObjectHandle ? EScalarKind::None : PropKind;
		OutEntry.Scalar.BoolProp = BoolProp;
		OutEntry.Scalar.Offset = Property->GetOffset_ForInternal();
		BuildDirectFieldSlot(Property, true, SchemaCache, 0, OutEntry.DirectSlot);
		OutEntry.bReadable = Property->HasAnyPropertyFlags(CPF_BlueprintVisible | CPF_NativeAccessSpecifierPublic);
		OutEntry.bWritable = OutEntry.bReadable &&
			!Property->HasAnyPropertyFlags(CPF_BlueprintReadOnly | CPF_EditConst);
		OutEntry.bIsReplicated = Property->HasAnyPropertyFlags(CPF_Net);
		OutEntry.bRequiresAuthorityCheck = OutEntry.bIsReplicated &&
			Cast<UFinareBlueprintGeneratedClass>(Property->GetOwnerClass()) != nullptr;
	}

	inline bool IsFinareRpcFunction(UClass* TargetClass, UFunction* Function)
	{
		if (Function->HasAnyFunctionFlags(FUNC_Net))
		{
			return true;
		}
		for (UClass* Class = TargetClass; Class != nullptr; Class = Class->GetSuperClass())
		{
			if (const auto* Generated = Cast<UFinareBlueprintGeneratedClass>(Class))
			{
				if (const FFinareManagedFunctionBinding* Binding =
					Generated->ManagedFunctionBindings.Find(Function->GetFName()))
				{
					if (Binding->RpcTarget != EFinareRpcTarget::None)
					{
						return true;
					}
				}
			}
		}
		return false;
	}

	inline void BuildFunctionEntry(
		UClass* TargetClass,
		UClass* ReceiverClass,
		UFunction* Function,
		const uint8* PathData,
		int32 PathLength,
		uint64 MemberId,
		FStructSchemaCache& SchemaCache,
		FCachedFunctionEntry& OutEntry)
	{
		OutEntry = {};
		if (PathData != nullptr && PathLength > 0)
		{
			OutEntry.PathBytes.Append(PathData, PathLength);
		}
		OutEntry.TargetClass = TargetClass;
		OutEntry.ReceiverClass = ReceiverClass;
		OutEntry.Function = Function;
		OutEntry.MemberId = MemberId;
		OutEntry.bStaticFunction = Function->HasAnyFunctionFlags(FUNC_Static);
		OutEntry.bCanDirectNativeInvoke =
			Function->HasAnyFunctionFlags(FUNC_Native) &&
			!Function->HasAnyFunctionFlags(FUNC_BlueprintEvent | FUNC_Event | FUNC_Net | FUNC_Delegate | FUNC_MulticastDelegate) &&
			Function->Script.Num() == 0 &&
			Function->GetNativeFunc() != nullptr &&
			Cast<UFinareBlueprintGeneratedClass>(TargetClass) == nullptr &&
			Cast<UFinareBlueprintGeneratedClass>(ReceiverClass) == nullptr;
		OutEntry.ReturnValueOffset = Function->ReturnValueOffset;
		if (OutEntry.bCanDirectNativeInvoke && Function->HasAnyFunctionFlags(FUNC_HasOutParms))
		{
			for (TFieldIterator<FProperty> It(Function); It; ++It)
			{
				FProperty* Param = *It;
				if (Param->HasAllPropertyFlags(CPF_Parm | CPF_OutParm) &&
					!Param->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					if (OutEntry.OutParms.Num() >= 16)
					{
						OutEntry.bCanDirectNativeInvoke = false;
						OutEntry.OutParms.Reset();
						break;
					}
					OutEntry.OutParms.Add({Param, Param->GetOffset_ForInternal()});
				}
			}
		}
		OutEntry.ReturnSlot.Kind = EScalarKind::Void;
		OutEntry.DirectReturnSlot.Kind = EDirectValueKind::Void;

		if (!Function->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure | FUNC_Public) ||
			IsFinareRpcFunction(TargetClass, Function))
		{
			OutEntry.bAllScalarPodParams = false;
			OutEntry.bDirectCallFrameSupported = false;
			return;
		}

		// 1. Check inline scalar/Vector3/Rotator3/ObjectHandle-return fast path (ParmsSize <= 256).
		if (Function->ParmsSize <= 256)
		{
			OutEntry.ParmsSize = static_cast<uint16>(Function->ParmsSize);
			bool bAllScalar = true;
			for (TFieldIterator<FProperty> It(Function); It; ++It)
			{
				FProperty* Param = *It;
				if (!Param->HasAnyPropertyFlags(CPF_Parm)) continue;
				if (Param->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					const FBoolProperty* BoolProp = nullptr;
					const EScalarKind Kind = ClassifyScalarProperty(Param, BoolProp);
					if (Kind == EScalarKind::None)
					{
						bAllScalar = false;
						break;
					}
					const FObjectPropertyBase* ObjectProp =
						Kind == EScalarKind::ObjectHandle ? CastField<FObjectPropertyBase>(Param) : nullptr;
					OutEntry.ReturnSlot = {Kind, Param->GetOffset_ForInternal(), BoolProp, ObjectProp};
					continue;
				}
				if (UE::Finare::Invocation::Private::IsOutputParameter(Param))
				{
					bAllScalar = false;
					break;
				}
				const FBoolProperty* BoolProp = nullptr;
				const EScalarKind Kind = ClassifyScalarProperty(Param, BoolProp);
				if (Kind == EScalarKind::None || Kind == EScalarKind::ObjectHandle || OutEntry.InputSlots.Num() >= 8)
				{
					bAllScalar = false;
					break;
				}
				OutEntry.InputSlots.Add({Kind, Param->GetOffset_ForInternal(), BoolProp, nullptr});
			}
			OutEntry.bAllScalarPodParams = bAllScalar;
			if (!bAllScalar)
			{
				OutEntry.InputSlots.Reset();
				OutEntry.ReturnSlot = {};
				OutEntry.ReturnSlot.Kind = EScalarKind::Void;
			}
		}

		// 2. Check direct-arena CallFrame fast path (ParmsSize <= 512, supports Struct/Array/String/Name/Text/Transform/Enum).
		if (Function->ParmsSize <= DirectMaxParmsBytes)
		{
			OutEntry.DirectParmsSize = static_cast<uint16>(Function->ParmsSize);
			bool bDirectOk = true;
			for (TFieldIterator<FProperty> It(Function); It; ++It)
			{
				FProperty* Param = *It;
				if (!Param->HasAnyPropertyFlags(CPF_Parm)) continue;
				if (!Param->HasAnyPropertyFlags(CPF_ZeroConstructor))
				{
					OutEntry.InitProps.Add(Param);
				}
				if (!Param->HasAnyPropertyFlags(CPF_NoDestructor))
				{
					OutEntry.DestroyProps.Add(Param);
				}
				if (Param->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					if (!BuildDirectFieldSlot(Param, true, SchemaCache, 0, OutEntry.DirectReturnSlot))
					{
						bDirectOk = false;
						break;
					}
					continue;
				}
				if (UE::Finare::Invocation::Private::IsOutputParameter(Param) ||
					OutEntry.DirectInputSlots.Num() >= static_cast<int32>(DirectMaxInputs))
				{
					bDirectOk = false;
					break;
				}
				FDirectFieldSlot Slot;
				if (!BuildDirectFieldSlot(Param, true, SchemaCache, 0, Slot))
				{
					bDirectOk = false;
					break;
				}
				OutEntry.DirectInputSlots.Add(MoveTemp(Slot));
			}
			OutEntry.bDirectCallFrameSupported = bDirectOk;
			if (!bDirectOk)
			{
				OutEntry.DirectInputSlots.Reset();
				OutEntry.DirectReturnSlot = {};
				OutEntry.DirectReturnSlot.Kind = EDirectValueKind::Void;
				OutEntry.InitProps.Reset();
				OutEntry.DestroyProps.Reset();
			}
		}
	}

	inline void InvokeNativeOrProcessEvent(
		UObject* ProcessTarget,
		UFunction* Function,
		const FCachedFunctionEntry& Entry,
		void* StackParams)
	{
		if (Entry.bCanDirectNativeInvoke)
		{
			FFrame Stack(ProcessTarget, Function, StackParams, nullptr, Function->ChildProperties);
			FOutParmRec OutParmStorage[16];
			const int32 OutParmCount = Entry.OutParms.Num();
			if (OutParmCount > 0)
			{
				uint8* ParamsBase = static_cast<uint8*>(StackParams);
				for (int32 Index = 0; Index < OutParmCount; ++Index)
				{
					OutParmStorage[Index].Property = Entry.OutParms[Index].Property;
					OutParmStorage[Index].PropAddr = ParamsBase + Entry.OutParms[Index].Offset;
					OutParmStorage[Index].NextOutParm =
						(Index + 1 < OutParmCount) ? &OutParmStorage[Index + 1] : nullptr;
				}
				Stack.OutParms = &OutParmStorage[0];
			}
			void* ReturnAddr = Entry.ReturnValueOffset != MAX_uint16
				? static_cast<uint8*>(StackParams) + Entry.ReturnValueOffset
				: nullptr;
			Function->Invoke(ProcessTarget, Stack, ReturnAddr);
		}
		else
		{
			ProcessTarget->ProcessEvent(Function, StackParams);
		}
	}

	inline bool ExecuteCachedScalarFunction(
		UObject* Object,
		FFinareObjectRegistry& Registry,
		const FCachedFunctionEntry& Entry,
		const FFinareNativeValue* Args,
		uint32 ArgCount,
		FFinareNativeValue* Results,
		uint32 ResultCapacity,
		uint32& OutResultCount,
		bool& bOutHandled,
		FFinareInvocationResult& OutResult)
	{
		if (!Entry.bAllScalarPodParams)
		{
			bOutHandled = false;
			return false;
		}
		UFunction* Function = Entry.Function.Get();
		if (Function == nullptr || Entry.InputSlots.Num() != static_cast<int32>(ArgCount))
		{
			bOutHandled = false;
			return false;
		}
		const uint32 ExpectedResults = Entry.ReturnSlot.Kind == EScalarKind::Void ? 0u : 1u;
		if (ExpectedResults > ResultCapacity || (ExpectedResults > 0 && Results == nullptr))
		{
			bOutHandled = false;
			return false;
		}
		if (ExpectedResults > 0 && !IsDescriptorCompatible(Results[0], Entry.ReturnSlot.Kind))
		{
			bOutHandled = false;
			return false;
		}

		UObject* ProcessTarget = Object;
		if (Entry.bStaticFunction)
		{
			UClass* DeclaringClass = Function->GetOuterUClass();
			ProcessTarget = DeclaringClass != nullptr ? DeclaringClass->GetDefaultObject() : nullptr;
			if (ProcessTarget == nullptr)
			{
				bOutHandled = false;
				return false;
			}
		}

		alignas(16) uint8 StackParams[256];
		if (Entry.ParmsSize > 0)
		{
			FMemory::Memzero(StackParams, Entry.ParmsSize);
		}
		for (uint32 Index = 0; Index < ArgCount; ++Index)
		{
			if (!WriteScalarFromCell(StackParams, Entry.InputSlots[Index], Args[Index]))
			{
				bOutHandled = false;
				return false;
			}
		}

		InvokeNativeOrProcessEvent(ProcessTarget, Function, Entry, StackParams);
		if (ExpectedResults > 0)
		{
			if (Entry.ReturnSlot.Kind == EScalarKind::ObjectHandle)
			{
				UObject* ReturnedObject = Entry.ReturnSlot.ObjectProp != nullptr
					? Entry.ReturnSlot.ObjectProp->GetObjectPropertyValue_InContainer(StackParams)
					: nullptr;
				Results[0] = {};
				Results[0].Kind = EFinareNativeValueKind::Object;
				if (ReturnedObject != nullptr)
				{
					FFinareObjectHandleResult HandleResult;
					const FFinareObjectHandle ReturnedHandle = Registry.RegisterObject(ReturnedObject, HandleResult);
					if (!HandleResult.IsSuccess())
					{
						OutResult.Error = EFinareInvocationError::ObjectHandleFailure;
						OutResult.HandleError = HandleResult.Error;
						OutResult.Message = MoveTemp(HandleResult.Message);
						bOutHandled = true;
						return false;
					}
					Results[0].Payload0 = ReturnedHandle.Value;
				}
			}
			else
			{
				ReadScalarIntoCell(StackParams, Entry.ReturnSlot, Results[0]);
			}
		}
		OutResultCount = ExpectedResults;
		UE::Finare::Invocation::Private::Succeed(OutResult);
		bOutHandled = true;
		return true;
	}
}

struct FFinareInvocationBridge::FHotPathCache
{
	TMap<uint64, UE::Finare::FastPath::FCachedPropertyEntry> PropertyPathCache;
	TMap<uint64, UE::Finare::FastPath::FCachedFunctionEntry> FunctionPathCache;
	TMap<uint64, UE::Finare::FastPath::FCachedPropertyEntry> PropertyByIdCache;
	TMap<uint64, UE::Finare::FastPath::FCachedFunctionEntry> FunctionByIdCache;
	UE::Finare::FastPath::FStructSchemaCache StructSchemas;
};

FFinareInvocationBridge::~FFinareInvocationBridge() = default;

bool FFinareInvocationBridge::TryReadPropertyByPathFast(
	FFinareObjectHandle Target,
	const uint8* PathData,
	int32 PathLength,
	FFinareNativeValue& OutCell,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	if (!IsValidUtf8MemberPath(PathData, PathLength) || IsStableClassPrefix(PathData, PathLength))
	{
		return false;
	}

	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	const uint64 PathHash = HashUtf8Bytes(PathData, PathLength);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyPathCache.Find(PathHash);
	if (Entry != nullptr &&
		Entry->PathBytes.Num() == PathLength &&
		FMemory::Memcmp(Entry->PathBytes.GetData(), PathData, PathLength) == 0)
	{
		UClass* Cls = Entry->TargetClass.Get();
		if (Cls != nullptr && !Cls->HasAnyClassFlags(CLASS_NewerVersionExists) && Object->IsA(Cls))
		{
			if (!Entry->bReadable || Entry->Scalar.Kind == EScalarKind::None)
			{
				bOutHandled = false;
				return false;
			}
			ReadScalarIntoCell(Object, Entry->Scalar, OutCell);
			Succeed(OutResult);
			bOutHandled = true;
			return true;
		}
	}

	FUTF8ToTCHAR Converted(reinterpret_cast<const UTF8CHAR*>(PathData), PathLength);
	FString PropertyPath(Converted.Length(), Converted.Get());
	UClass* TargetClass = nullptr;
	FName PropertyName;
	if (!ResolveMemberIdentity(Object, PropertyPath, TargetClass, PropertyName, OutResult))
	{
		return false;
	}
	if (TargetClass->HasAnyClassFlags(CLASS_Interface | CLASS_NewerVersionExists))
	{
		return false;
	}
	FProperty* Property = FindFProperty<FProperty>(TargetClass, PropertyName);
	if (Property == nullptr)
	{
		return false;
	}

	FCachedPropertyEntry NewEntry;
	BuildPropertyEntry(TargetClass, Object->GetClass(), Property, PathData, PathLength, PathHash, HotPathCache->StructSchemas, NewEntry);
	if (NewEntry.Scalar.Kind == EScalarKind::None || !NewEntry.bReadable)
	{
		return false;
	}
	FCachedPropertyEntry& Stored = HotPathCache->PropertyPathCache.Add(PathHash, MoveTemp(NewEntry));
	ReadScalarIntoCell(Object, Stored.Scalar, OutCell);
	Succeed(OutResult);
	bOutHandled = true;
	return true;
}

bool FFinareInvocationBridge::TryWritePropertyByPathFast(
	FFinareObjectHandle Target,
	const uint8* PathData,
	int32 PathLength,
	const FFinareNativeValue& ArgCell,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	if (!IsValidUtf8MemberPath(PathData, PathLength) || IsStableClassPrefix(PathData, PathLength))
	{
		return false;
	}

	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	const uint64 PathHash = HashUtf8Bytes(PathData, PathLength);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyPathCache.Find(PathHash);
	if (Entry != nullptr &&
		Entry->PathBytes.Num() == PathLength &&
		FMemory::Memcmp(Entry->PathBytes.GetData(), PathData, PathLength) == 0)
	{
		UClass* Cls = Entry->TargetClass.Get();
		if (Cls != nullptr && !Cls->HasAnyClassFlags(CLASS_NewerVersionExists) && Object->IsA(Cls))
		{
			if (!Entry->bWritable || Entry->Scalar.Kind == EScalarKind::None)
			{
				bOutHandled = false;
				return false;
			}
			if (Entry->bRequiresAuthorityCheck)
			{
				AActor* Owner = NetworkOwner(Object);
				if (Owner == nullptr || !Owner->HasAuthority())
				{
					Fail(OutResult, EFinareInvocationError::PropertyNotWritable,
						TEXT("Replicated Script Class state can only be written by authority; send a Server RPC instead."));
					bOutHandled = true;
					return false;
				}
			}
			if (!WriteScalarFromCell(Object, Entry->Scalar, ArgCell))
			{
				bOutHandled = false;
				return false;
			}
			if (Entry->bIsReplicated)
			{
				MARK_PROPERTY_DIRTY(Object, Entry->Property);
			}
			Succeed(OutResult);
			bOutHandled = true;
			return true;
		}
	}

	FUTF8ToTCHAR Converted(reinterpret_cast<const UTF8CHAR*>(PathData), PathLength);
	FString PropertyPath(Converted.Length(), Converted.Get());
	UClass* TargetClass = nullptr;
	FName PropertyName;
	if (!ResolveMemberIdentity(Object, PropertyPath, TargetClass, PropertyName, OutResult))
	{
		return false;
	}
	if (TargetClass->HasAnyClassFlags(CLASS_Interface | CLASS_NewerVersionExists))
	{
		return false;
	}
	FProperty* Property = FindFProperty<FProperty>(TargetClass, PropertyName);
	if (Property == nullptr)
	{
		return false;
	}

	FCachedPropertyEntry NewEntry;
	BuildPropertyEntry(TargetClass, Object->GetClass(), Property, PathData, PathLength, PathHash, HotPathCache->StructSchemas, NewEntry);
	if (NewEntry.Scalar.Kind == EScalarKind::None || !NewEntry.bWritable)
	{
		return false;
	}
	FCachedPropertyEntry& Stored = HotPathCache->PropertyPathCache.Add(PathHash, MoveTemp(NewEntry));
	if (Stored.bRequiresAuthorityCheck)
	{
		AActor* Owner = NetworkOwner(Object);
		if (Owner == nullptr || !Owner->HasAuthority())
		{
			Fail(OutResult, EFinareInvocationError::PropertyNotWritable,
				TEXT("Replicated Script Class state can only be written by authority; send a Server RPC instead."));
			bOutHandled = true;
			return false;
		}
	}
	if (!WriteScalarFromCell(Object, Stored.Scalar, ArgCell))
	{
		bOutHandled = false;
		return false;
	}
	if (Stored.bIsReplicated)
	{
		MARK_PROPERTY_DIRTY(Object, Stored.Property);
	}
	Succeed(OutResult);
	bOutHandled = true;
	return true;
}

bool FFinareInvocationBridge::TryInvokeByPathFast(
	FFinareObjectHandle Target,
	const uint8* PathData,
	int32 PathLength,
	const FFinareNativeValue* Args,
	uint32 ArgCount,
	FFinareNativeValue* Results,
	uint32 ResultCapacity,
	uint32& OutResultCount,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	if (!IsValidUtf8MemberPath(PathData, PathLength) || IsStableClassPrefix(PathData, PathLength))
	{
		return false;
	}

	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	const uint64 PathHash = HashUtf8Bytes(PathData, PathLength);
	const FCachedFunctionEntry* Entry = HotPathCache->FunctionPathCache.Find(PathHash);
	if (Entry != nullptr &&
		Entry->PathBytes.Num() == PathLength &&
		FMemory::Memcmp(Entry->PathBytes.GetData(), PathData, PathLength) == 0)
	{
		UClass* Cls = Entry->TargetClass.Get();
		UFunction* Fn = Entry->Function.Get();
		if (Cls != nullptr && Fn != nullptr && !Cls->HasAnyClassFlags(CLASS_NewerVersionExists) &&
			(Entry->bStaticFunction || Object->IsA(Cls)))
		{
			return ExecuteCachedScalarFunction(
				Object, Registry, *Entry, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
		}
	}

	FUTF8ToTCHAR Converted(reinterpret_cast<const UTF8CHAR*>(PathData), PathLength);
	FString FunctionPath(Converted.Length(), Converted.Get());
	UClass* TargetClass = nullptr;
	FName FunctionName;
	if (!ResolveMemberIdentity(Object, FunctionPath, TargetClass, FunctionName, OutResult, true))
	{
		return false;
	}
	if (TargetClass->HasAnyClassFlags(CLASS_Interface | CLASS_NewerVersionExists))
	{
		return false;
	}
	UFunction* Function = TargetClass->FindFunctionByName(FunctionName);
	if (Function == nullptr)
	{
		return false;
	}

	FCachedFunctionEntry NewEntry;
	BuildFunctionEntry(TargetClass, Object->GetClass(), Function, PathData, PathLength, PathHash, HotPathCache->StructSchemas, NewEntry);
	if (!NewEntry.bAllScalarPodParams)
	{
		return false;
	}
	FCachedFunctionEntry& Stored = HotPathCache->FunctionPathCache.Add(PathHash, MoveTemp(NewEntry));
	return ExecuteCachedScalarFunction(
		Object, Registry, Stored, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
}

bool FFinareInvocationBridge::TryReadPropertyByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	FFinareNativeValue& OutCell,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	UClass* ReceiverClass = Object->GetClass();
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyByIdCache.Find(Key);
	if (Entry != nullptr && Entry->MemberId == MemberId && Entry->ReceiverClass.Get() == ReceiverClass &&
		!ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		if (!Entry->bReadable || Entry->Scalar.Kind == EScalarKind::None ||
			!IsDescriptorCompatible(OutCell, Entry->Scalar.Kind))
		{
			return false;
		}
		ReadScalarIntoCell(Object, Entry->Scalar, OutCell);
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}

	FProperty* Property = FindReflectedProperty(Object, MemberId);
	if (Property == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		return false;
	}
	FCachedPropertyEntry NewEntry;
	BuildPropertyEntry(Property->GetOwnerClass(), ReceiverClass, Property, nullptr, 0, MemberId, HotPathCache->StructSchemas, NewEntry);
	if (!NewEntry.bReadable || (NewEntry.Scalar.Kind == EScalarKind::None && NewEntry.DirectSlot.Kind == EDirectValueKind::None))
	{
		return false;
	}
	FCachedPropertyEntry& Stored = HotPathCache->PropertyByIdCache.Add(Key, MoveTemp(NewEntry));
	if (Stored.Scalar.Kind == EScalarKind::None || !IsDescriptorCompatible(OutCell, Stored.Scalar.Kind))
	{
		return false;
	}
	ReadScalarIntoCell(Object, Stored.Scalar, OutCell);
	Succeed(OutResult);
	bOutHandled = true;
	return true;
}

bool FFinareInvocationBridge::TryReadPropertyByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	FFinareNativeCallFrame& Frame,
	uint32 EntryByteCount,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	if (Frame.ResultCount != 1 || Frame.ResultCapacity < 1 || Frame.Results == nullptr)
	{
		return false;
	}
	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	UClass* ReceiverClass = Object->GetClass();
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyByIdCache.Find(Key);
	if (Entry == nullptr || Entry->MemberId != MemberId || Entry->ReceiverClass.Get() != ReceiverClass ||
		ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		FProperty* Property = FindReflectedProperty(Object, MemberId);
		if (Property == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
		{
			return false;
		}
		FCachedPropertyEntry NewEntry;
		BuildPropertyEntry(Property->GetOwnerClass(), ReceiverClass, Property, nullptr, 0, MemberId, HotPathCache->StructSchemas, NewEntry);
		if (!NewEntry.bReadable || NewEntry.DirectSlot.Kind == EDirectValueKind::None)
		{
			return false;
		}
		Entry = &HotPathCache->PropertyByIdCache.Add(Key, MoveTemp(NewEntry));
	}

	if (!Entry->bReadable || Entry->DirectSlot.Kind == EDirectValueKind::None)
	{
		return false;
	}
	if (!IsDirectDescriptorCompatible(Frame.Results[0], Entry->DirectSlot))
	{
		return false;
	}

	// Inline scalar fast path without touching ByteBuffer.
	if (Entry->Scalar.Kind != EScalarKind::None)
	{
		ReadScalarIntoCell(Object, Entry->Scalar, Frame.Results[0]);
		Frame.ByteCount = EntryByteCount;
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}

	uint32 ByteCursor = EntryByteCount;
	FFinareNativeValue EncodedCell;
	const EDirectEncodeStatus Status = TryEncodeDirectToArena(
		Object,
		Entry->DirectSlot,
		Registry,
		Frame.ByteBuffer,
		Frame.ByteCapacity,
		ByteCursor,
		EncodedCell,
		0,
		OutResult);
	if (Status == EDirectEncodeStatus::Success)
	{
		Frame.Results[0] = EncodedCell;
		Frame.ByteCount = ByteCursor;
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}
	if (Status == EDirectEncodeStatus::HandleError)
	{
		bOutHandled = true;
		return false;
	}
	// BufferTooSmall or Fallback: safe to fall back for side-effect-free property read.
	bOutHandled = false;
	return false;
}

bool FFinareInvocationBridge::TryReadScalarPropertyByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	FFinareNativeValue& OutValue) const
{
	using namespace UE::Finare::FastPath;

	UObject* Object = Registry.TryResolveObjectFast(Target);
	if (Object == nullptr)
	{
		return false;
	}
	UClass* ReceiverClass = Object->GetClass();
	if (ReceiverClass == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		return false;
	}
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyByIdCache.Find(Key);
	if (Entry == nullptr || Entry->MemberId != MemberId || Entry->ReceiverClass.Get() != ReceiverClass)
	{
		return false;
	}
	if (!Entry->bReadable ||
		Entry->bIsReplicated ||
		Entry->bRequiresAuthorityCheck ||
		Entry->Scalar.Kind == EScalarKind::None ||
		Entry->Scalar.Kind == EScalarKind::Void ||
		Entry->Scalar.Kind == EScalarKind::ObjectHandle)
	{
		return false;
	}
	if (!IsDescriptorCompatible(OutValue, Entry->Scalar.Kind))
	{
		return false;
	}
	ReadScalarIntoCell(Object, Entry->Scalar, OutValue);
	return true;
}

bool FFinareInvocationBridge::TryWriteScalarPropertyByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	const FFinareNativeValue& Value) const
{
	using namespace UE::Finare::FastPath;

	UObject* Object = Registry.TryResolveObjectFast(Target);
	if (Object == nullptr)
	{
		return false;
	}
	UClass* ReceiverClass = Object->GetClass();
	if (ReceiverClass == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		return false;
	}
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyByIdCache.Find(Key);
	if (Entry == nullptr || Entry->MemberId != MemberId || Entry->ReceiverClass.Get() != ReceiverClass)
	{
		return false;
	}
	if (!Entry->bWritable ||
		Entry->bIsReplicated ||
		Entry->bRequiresAuthorityCheck ||
		Entry->Scalar.Kind == EScalarKind::None ||
		Entry->Scalar.Kind == EScalarKind::Void ||
		Entry->Scalar.Kind == EScalarKind::ObjectHandle)
	{
		return false;
	}
	return WriteScalarFromCell(Object, Entry->Scalar, Value);
}

bool FFinareInvocationBridge::TryWritePropertyByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	const FFinareNativeValue& ArgCell,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	UClass* ReceiverClass = Object->GetClass();
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyByIdCache.Find(Key);
	if (Entry != nullptr && Entry->MemberId == MemberId && Entry->ReceiverClass.Get() == ReceiverClass &&
		!ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		if (!Entry->bWritable || Entry->Scalar.Kind == EScalarKind::None)
		{
			return false;
		}
		if (Entry->bRequiresAuthorityCheck)
		{
			AActor* Owner = NetworkOwner(Object);
			if (Owner == nullptr || !Owner->HasAuthority())
			{
				Fail(OutResult, EFinareInvocationError::PropertyNotWritable,
					TEXT("Replicated Script Class state can only be written by authority; send a Server RPC instead."));
				bOutHandled = true;
				return false;
			}
		}
		if (!WriteScalarFromCell(Object, Entry->Scalar, ArgCell))
		{
			return false;
		}
		if (Entry->bIsReplicated)
		{
			MARK_PROPERTY_DIRTY(Object, Entry->Property);
		}
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}

	FProperty* Property = FindReflectedProperty(Object, MemberId);
	if (Property == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		return false;
	}
	FCachedPropertyEntry NewEntry;
	BuildPropertyEntry(Property->GetOwnerClass(), ReceiverClass, Property, nullptr, 0, MemberId, HotPathCache->StructSchemas, NewEntry);
	if (!NewEntry.bWritable || (NewEntry.Scalar.Kind == EScalarKind::None && NewEntry.DirectSlot.Kind == EDirectValueKind::None))
	{
		return false;
	}
	FCachedPropertyEntry& Stored = HotPathCache->PropertyByIdCache.Add(Key, MoveTemp(NewEntry));
	if (Stored.Scalar.Kind == EScalarKind::None)
	{
		return false;
	}
	if (Stored.bRequiresAuthorityCheck)
	{
		AActor* Owner = NetworkOwner(Object);
		if (Owner == nullptr || !Owner->HasAuthority())
		{
			Fail(OutResult, EFinareInvocationError::PropertyNotWritable,
				TEXT("Replicated Script Class state can only be written by authority; send a Server RPC instead."));
			bOutHandled = true;
			return false;
		}
	}
	if (!WriteScalarFromCell(Object, Stored.Scalar, ArgCell))
	{
		return false;
	}
	if (Stored.bIsReplicated)
	{
		MARK_PROPERTY_DIRTY(Object, Stored.Property);
	}
	Succeed(OutResult);
	bOutHandled = true;
	return true;
}

bool FFinareInvocationBridge::TryWritePropertyByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	const FFinareNativeCallFrame& Frame,
	uint32 EntryByteCount,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	if (Frame.ArgumentCount != 1 || Frame.Arguments == nullptr)
	{
		return false;
	}
	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	UClass* ReceiverClass = Object->GetClass();
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedPropertyEntry* Entry = HotPathCache->PropertyByIdCache.Find(Key);
	if (Entry == nullptr || Entry->MemberId != MemberId || Entry->ReceiverClass.Get() != ReceiverClass ||
		ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		FProperty* Property = FindReflectedProperty(Object, MemberId);
		if (Property == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
		{
			return false;
		}
		FCachedPropertyEntry NewEntry;
		BuildPropertyEntry(Property->GetOwnerClass(), ReceiverClass, Property, nullptr, 0, MemberId, HotPathCache->StructSchemas, NewEntry);
		if (!NewEntry.bWritable || NewEntry.DirectSlot.Kind == EDirectValueKind::None)
		{
			return false;
		}
		Entry = &HotPathCache->PropertyByIdCache.Add(Key, MoveTemp(NewEntry));
	}

	if (!Entry->bWritable || Entry->DirectSlot.Kind == EDirectValueKind::None)
	{
		return false;
	}
	if (Entry->bRequiresAuthorityCheck)
	{
		AActor* Owner = NetworkOwner(Object);
		if (Owner == nullptr || !Owner->HasAuthority())
		{
			Fail(OutResult, EFinareInvocationError::PropertyNotWritable,
				TEXT("Replicated Script Class state can only be written by authority; send a Server RPC instead."));
			bOutHandled = true;
			return false;
		}
	}

	// Fast inline scalar path.
	if (Entry->Scalar.Kind != EScalarKind::None)
	{
		if (!WriteScalarFromCell(Object, Entry->Scalar, Frame.Arguments[0]))
		{
			return false;
		}
		if (Entry->bIsReplicated)
		{
			MARK_PROPERTY_DIRTY(Object, Entry->Property);
		}
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}

	bool bFatalError = false;
	if (Entry->DirectSlot.Kind == EDirectValueKind::Struct)
	{
		const FCachedStructSchema* Schema = Entry->DirectSlot.StructSchema.Get();
		const UScriptStruct* Struct = Schema != nullptr ? Schema->Struct.Get() : nullptr;
		if (Struct == nullptr || !Schema->bSupported)
		{
			return false;
		}
		void* DestAddr = reinterpret_cast<uint8*>(Object) + Entry->DirectSlot.Offset;
		FDirectFieldSlot ZeroOffsetSlot = Entry->DirectSlot;
		ZeroOffsetSlot.Offset = 0;

		if (Schema->StructSize > 0 && Schema->StructSize <= DirectMaxParmsBytes)
		{
			alignas(16) uint8 TempBuf[DirectMaxParmsBytes];
			Struct->InitializeStruct(TempBuf);
			struct FStructTempGuard
			{
				const UScriptStruct* S;
				uint8* Mem;
				~FStructTempGuard() { S->DestroyStruct(Mem); }
			} Guard{Struct, TempBuf};
			Struct->CopyScriptStruct(TempBuf, DestAddr);
			if (!TryDecodeDirectFromArena(
				Frame.Arguments[0], Frame.ByteBuffer, EntryByteCount, ZeroOffsetSlot, Registry, TempBuf, 0, bFatalError, OutResult))
			{
				bOutHandled = bFatalError;
				return false;
			}
			Struct->CopyScriptStruct(DestAddr, TempBuf);
		}
		else
		{
			FStructOnScope Candidate(Struct);
			Struct->CopyScriptStruct(Candidate.GetStructMemory(), DestAddr);
			if (!TryDecodeDirectFromArena(
				Frame.Arguments[0], Frame.ByteBuffer, EntryByteCount, ZeroOffsetSlot, Registry, Candidate.GetStructMemory(), 0, bFatalError, OutResult))
			{
				bOutHandled = bFatalError;
				return false;
			}
			Struct->CopyScriptStruct(DestAddr, Candidate.GetStructMemory());
		}
	}
	else if (Entry->DirectSlot.Kind == EDirectValueKind::Array)
	{
		const FArrayProperty* ArrayProp = Entry->DirectSlot.ArrayProp;
		if (ArrayProp == nullptr)
		{
			return false;
		}
		alignas(16) uint8 TempArray[sizeof(FScriptArray)];
		ArrayProp->InitializeValue(TempArray);
		struct FArrayTempGuard
		{
			const FArrayProperty* Prop;
			uint8* Mem;
			~FArrayTempGuard() { Prop->DestroyValue(Mem); }
		} Guard{ArrayProp, TempArray};
		FDirectFieldSlot ZeroOffsetSlot = Entry->DirectSlot;
		ZeroOffsetSlot.Offset = 0;
		if (!TryDecodeDirectFromArena(
			Frame.Arguments[0], Frame.ByteBuffer, EntryByteCount, ZeroOffsetSlot, Registry, TempArray, 0, bFatalError, OutResult))
		{
			bOutHandled = bFatalError;
			return false;
		}
		void* DestAddr = reinterpret_cast<uint8*>(Object) + Entry->DirectSlot.Offset;
		ArrayProp->CopyCompleteValue(DestAddr, TempArray);
	}
	else
	{
		if (!TryDecodeDirectFromArena(
			Frame.Arguments[0], Frame.ByteBuffer, EntryByteCount, Entry->DirectSlot, Registry, Object, 0, bFatalError, OutResult))
		{
			bOutHandled = bFatalError;
			return false;
		}
	}

	if (Entry->bIsReplicated)
	{
		MARK_PROPERTY_DIRTY(Object, Entry->Property);
	}
	Succeed(OutResult);
	bOutHandled = true;
	return true;
}

bool FFinareInvocationBridge::TryInvokeByIdFastResolved(
	UObject* Object,
	uint64 MemberId,
	const FFinareNativeValue* Args,
	uint32 ArgCount,
	FFinareNativeValue* Results,
	uint32 ResultCapacity,
	uint32& OutResultCount,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	UClass* ReceiverClass = Object->GetClass();
	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedFunctionEntry* Entry = HotPathCache->FunctionByIdCache.Find(Key);
	if (Entry != nullptr && Entry->MemberId == MemberId && Entry->ReceiverClass.Get() == ReceiverClass &&
		!ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		UClass* Cls = Entry->TargetClass.Get();
		UFunction* Fn = Entry->Function.Get();
		if (Cls != nullptr && Fn != nullptr && (Entry->bStaticFunction || Object->IsA(Cls)))
		{
			return ExecuteCachedScalarFunction(
				Object, Registry, *Entry, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
		}
	}

	UFunction* Function = FindReflectedFunction(Object, MemberId);
	if (Function == nullptr || ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists))
	{
		return false;
	}
	UClass* OwnerClass = Function->GetOuterUClass();
	if (OwnerClass == nullptr || OwnerClass->HasAnyClassFlags(CLASS_Interface | CLASS_NewerVersionExists))
	{
		return false;
	}
	FCachedFunctionEntry NewEntry;
	BuildFunctionEntry(OwnerClass, ReceiverClass, Function, nullptr, 0, MemberId, HotPathCache->StructSchemas, NewEntry);
	if (!NewEntry.bAllScalarPodParams && !NewEntry.bDirectCallFrameSupported)
	{
		return false;
	}
	FCachedFunctionEntry& Stored = HotPathCache->FunctionByIdCache.Add(Key, MoveTemp(NewEntry));
	return ExecuteCachedScalarFunction(
		Object, Registry, Stored, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
}

bool FFinareInvocationBridge::TryInvokeByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	const FFinareNativeValue* Args,
	uint32 ArgCount,
	FFinareNativeValue* Results,
	uint32 ResultCapacity,
	uint32& OutResultCount,
	bool& bOutHandled,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}
	return TryInvokeByIdFastResolved(
		Object, MemberId, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
}

bool FFinareInvocationBridge::TryInvokeCallFrameByIdFast(
	FFinareObjectHandle Target,
	uint64 MemberId,
	FFinareNativeCallFrame& Frame,
	uint32 EntryByteCount,
	bool& bOutHandled,
	bool& bOutBufferTooSmall,
	FFinareValue& OutOverflowReturnValue,
	FFinareInvocationResult& OutResult)
{
	using namespace UE::Finare::FastPath;
	using namespace UE::Finare::Invocation::Private;

	bOutHandled = false;
	bOutBufferTooSmall = false;

	UObject* Object = ResolveTarget(Registry, Target, OutResult);
	if (Object == nullptr)
	{
		bOutHandled = true;
		return false;
	}

	UClass* ReceiverClass = Object->GetClass();
	if (ReceiverClass->HasAnyClassFlags(CLASS_NewerVersionExists) ||
		Cast<UFinareBlueprintGeneratedClass>(ReceiverClass) != nullptr)
	{
		return false;
	}

	const uint64 Key = MakeClassMemberKey(ReceiverClass, MemberId);
	const FCachedFunctionEntry* Entry = HotPathCache->FunctionByIdCache.Find(Key);
	if (Entry == nullptr || Entry->MemberId != MemberId || Entry->ReceiverClass.Get() != ReceiverClass ||
		Entry->TargetClass.Get() == nullptr || Entry->Function.Get() == nullptr)
	{
		UFunction* Function = FindReflectedFunction(Object, MemberId);
		if (Function == nullptr)
		{
			return false;
		}
		UClass* OwnerClass = Function->GetOuterUClass();
		if (OwnerClass == nullptr ||
			OwnerClass->HasAnyClassFlags(CLASS_Interface | CLASS_NewerVersionExists) ||
			Cast<UFinareBlueprintGeneratedClass>(OwnerClass) != nullptr)
		{
			return false;
		}
		FCachedFunctionEntry NewEntry;
		BuildFunctionEntry(OwnerClass, ReceiverClass, Function, nullptr, 0, MemberId, HotPathCache->StructSchemas, NewEntry);
		if (!NewEntry.bAllScalarPodParams && !NewEntry.bDirectCallFrameSupported)
		{
			return false;
		}
		Entry = &HotPathCache->FunctionByIdCache.Add(Key, MoveTemp(NewEntry));
	}

	UClass* TargetClass = Entry->TargetClass.Get();
	UFunction* Function = Entry->Function.Get();
	if (TargetClass == nullptr || Function == nullptr ||
		Cast<UFinareBlueprintGeneratedClass>(TargetClass) != nullptr ||
		(!Entry->bStaticFunction && !Object->IsA(TargetClass)) ||
		!Entry->bDirectCallFrameSupported)
	{
		return false;
	}

	if (Entry->DirectInputSlots.Num() != static_cast<int32>(Frame.ArgumentCount))
	{
		return false;
	}
	const uint32 ExpectedResults = Entry->DirectReturnSlot.Kind == EDirectValueKind::Void ? 0u : 1u;
	if (Frame.ResultCount != ExpectedResults ||
		Frame.ResultCapacity < ExpectedResults ||
		(ExpectedResults > 0 && Frame.Results == nullptr))
	{
		return false;
	}
	if (ExpectedResults > 0 && !IsDirectDescriptorCompatible(Frame.Results[0], Entry->DirectReturnSlot))
	{
		return false;
	}

	UObject* ProcessTarget = Object;
	if (Entry->bStaticFunction)
	{
		ProcessTarget = TargetClass->GetDefaultObject();
		if (ProcessTarget == nullptr)
		{
			return false;
		}
	}

	alignas(16) uint8 StackParams[DirectMaxParmsBytes];
	if (Entry->DirectParmsSize > 0)
	{
		FMemory::Memzero(StackParams, Entry->DirectParmsSize);
	}
	for (const FProperty* Prop : Entry->InitProps)
	{
		Prop->InitializeValue_InContainer(StackParams);
	}
	struct FParamGuard
	{
		const TArray<const FProperty*, TInlineAllocator<8>>& Props;
		uint8* Mem;
		~FParamGuard()
		{
			for (const FProperty* Prop : Props)
			{
				Prop->DestroyValue_InContainer(Mem);
			}
		}
	} Guard{Entry->DestroyProps, StackParams};

	for (uint32 Index = 0; Index < Frame.ArgumentCount; ++Index)
	{
		bool bFatalError = false;
		if (!TryDecodeDirectFromArena(
			Frame.Arguments[Index],
			Frame.ByteBuffer,
			EntryByteCount,
			Entry->DirectInputSlots[Index],
			Registry,
			StackParams,
			0,
			bFatalError,
			OutResult))
		{
			bOutHandled = bFatalError;
			return false;
		}
	}

	InvokeNativeOrProcessEvent(ProcessTarget, Function, *Entry, StackParams);

	if (ExpectedResults == 0)
	{
		Frame.ResultCount = 0;
		Frame.ByteCount = EntryByteCount;
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}

	uint32 ByteCursor = EntryByteCount;
	FFinareNativeValue EncodedReturn;
	const EDirectEncodeStatus Status = TryEncodeDirectToArena(
		StackParams,
		Entry->DirectReturnSlot,
		Registry,
		Frame.ByteBuffer,
		Frame.ByteCapacity,
		ByteCursor,
		EncodedReturn,
		0,
		OutResult);
	if (Status == EDirectEncodeStatus::Success)
	{
		Frame.Results[0] = EncodedReturn;
		Frame.ResultCount = 1;
		Frame.ByteCount = ByteCursor;
		Succeed(OutResult);
		bOutHandled = true;
		return true;
	}
	if (Status == EDirectEncodeStatus::HandleError)
	{
		bOutHandled = true;
		return false;
	}

	// CRITICAL single-execution invariant: ProcessEvent already ran. Read the
	// return value once into OutOverflowReturnValue so DispatchInvokeById can store it
	// in Pending and reply BufferTooSmall without re-running ProcessEvent.
	if (!ReadValue(Registry, Entry->DirectReturnSlot.Property, StackParams, OutOverflowReturnValue, OutResult, true))
	{
		bOutHandled = true;
		return false;
	}
	NormalizeFrameValue(OutOverflowReturnValue);
	bOutBufferTooSmall = true;
	bOutHandled = true;
	return true;
}
