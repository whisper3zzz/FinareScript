// Included by FinareInvocationBridge.cpp to keep World-scoped ABI v2.0 fast-path
// caches self-contained with zero ABI changes and zero header bloat.

namespace UE::Finare::FastPath
{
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
	};

	struct FScalarSlot
	{
		EScalarKind Kind = EScalarKind::None;
		int32 Offset = 0;
		const FBoolProperty* BoolProp = nullptr;
		const FObjectPropertyBase* ObjectProp = nullptr;
	};

	struct FCachedPropertyEntry
	{
		TArray<uint8, TInlineAllocator<96>> PathBytes;
		TWeakObjectPtr<UClass> TargetClass;
		TWeakObjectPtr<UClass> ReceiverClass;
		uint64 MemberId = 0;
		FProperty* Property = nullptr;
		FScalarSlot Scalar;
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
		uint16 ParmsSize = 0;
		TArray<FScalarSlot, TInlineAllocator<8>> InputSlots;
		FScalarSlot ReturnSlot;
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

	inline EFinareNativeValueKindV3 ToWireKind(EScalarKind Kind)
	{
		switch (Kind)
		{
		case EScalarKind::Void: return EFinareNativeValueKindV3::Void;
		case EScalarKind::Boolean: return EFinareNativeValueKindV3::Boolean;
		case EScalarKind::Int8: return EFinareNativeValueKindV3::Int8;
		case EScalarKind::UInt8: return EFinareNativeValueKindV3::UInt8;
		case EScalarKind::Int16: return EFinareNativeValueKindV3::Int16;
		case EScalarKind::UInt16: return EFinareNativeValueKindV3::UInt16;
		case EScalarKind::Int32: return EFinareNativeValueKindV3::Int32;
		case EScalarKind::UInt32: return EFinareNativeValueKindV3::UInt32;
		case EScalarKind::Int64: return EFinareNativeValueKindV3::Int64;
		case EScalarKind::UInt64: return EFinareNativeValueKindV3::UInt64;
		case EScalarKind::Float32: return EFinareNativeValueKindV3::Float32;
		case EScalarKind::Float64: return EFinareNativeValueKindV3::Float64;
		case EScalarKind::ObjectHandle: return EFinareNativeValueKindV3::Object;
		default: return EFinareNativeValueKindV3::Void;
		}
	}

	inline bool IsDescriptorCompatible(const FFinareNativeValueV3& Descriptor, EScalarKind Kind)
	{
		if (Descriptor.Flags != EFinareNativeValueFlagsV3::None ||
			Descriptor.Reserved16 != 0 ||
			Descriptor.Auxiliary != 0 ||
			Descriptor.Payload0 != 0 || Descriptor.Payload1 != 0 ||
			Descriptor.Payload2 != 0 || Descriptor.Payload3 != 0)
		{
			return false;
		}
		if (Descriptor.Kind == EFinareNativeValueKindV3::Void)
		{
			return Descriptor.TypeId == 0;
		}
		return Descriptor.Kind == ToWireKind(Kind) && Descriptor.TypeId == 0;
	}

	inline void ReadScalarIntoCell(const void* Container, const FScalarSlot& Slot, FFinareNativeValueV3& OutCell)
	{
		OutCell = {};
		const uint8* Addr = static_cast<const uint8*>(Container) + Slot.Offset;
		switch (Slot.Kind)
		{
		case EScalarKind::Boolean:
			OutCell.Kind = EFinareNativeValueKindV3::Boolean;
			OutCell.Payload0 = Slot.BoolProp->GetPropertyValue_InContainer(Container) ? 1ull : 0ull;
			break;
		case EScalarKind::Int8:
			OutCell.Kind = EFinareNativeValueKindV3::Int8;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int8*>(Addr)));
			break;
		case EScalarKind::UInt8:
			OutCell.Kind = EFinareNativeValueKindV3::UInt8;
			OutCell.Payload0 = *Addr;
			break;
		case EScalarKind::Int16:
			OutCell.Kind = EFinareNativeValueKindV3::Int16;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int16*>(Addr)));
			break;
		case EScalarKind::UInt16:
			OutCell.Kind = EFinareNativeValueKindV3::UInt16;
			OutCell.Payload0 = *reinterpret_cast<const uint16*>(Addr);
			break;
		case EScalarKind::Int32:
			OutCell.Kind = EFinareNativeValueKindV3::Int32;
			OutCell.Payload0 = static_cast<uint64>(static_cast<int64>(*reinterpret_cast<const int32*>(Addr)));
			break;
		case EScalarKind::UInt32:
			OutCell.Kind = EFinareNativeValueKindV3::UInt32;
			OutCell.Payload0 = *reinterpret_cast<const uint32*>(Addr);
			break;
		case EScalarKind::Int64:
			OutCell.Kind = EFinareNativeValueKindV3::Int64;
			OutCell.Payload0 = static_cast<uint64>(*reinterpret_cast<const int64*>(Addr));
			break;
		case EScalarKind::UInt64:
			OutCell.Kind = EFinareNativeValueKindV3::UInt64;
			OutCell.Payload0 = *reinterpret_cast<const uint64*>(Addr);
			break;
		case EScalarKind::Float32:
		{
			OutCell.Kind = EFinareNativeValueKindV3::Float32;
			const float Val = *reinterpret_cast<const float*>(Addr);
			uint32 Bits = 0;
			FMemory::Memcpy(&Bits, &Val, sizeof(Bits));
			OutCell.Payload0 = Bits;
			break;
		}
		case EScalarKind::Float64:
		{
			OutCell.Kind = EFinareNativeValueKindV3::Float64;
			const double Val = *reinterpret_cast<const double*>(Addr);
			uint64 Bits = 0;
			FMemory::Memcpy(&Bits, &Val, sizeof(Bits));
			OutCell.Payload0 = Bits;
			break;
		}
		case EScalarKind::ObjectHandle:
		{
			OutCell.Kind = EFinareNativeValueKindV3::Object;
			OutCell.Payload0 = 0;
			break;
		}
		default:
			break;
		}
	}

	inline bool WriteScalarFromCell(void* Container, const FScalarSlot& Slot, const FFinareNativeValueV3& Cell)
	{
		if (Cell.Flags != EFinareNativeValueFlagsV3::None ||
			Cell.Reserved16 != 0 ||
			Cell.Auxiliary != 0 ||
			Cell.TypeId != 0 ||
			Cell.Payload1 != 0 || Cell.Payload2 != 0 || Cell.Payload3 != 0)
		{
			return false;
		}
		if (Cell.Kind != ToWireKind(Slot.Kind))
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
			const uint32 Bits = static_cast<uint32>(Cell.Payload0);
			float Val = 0.0f;
			FMemory::Memcpy(&Val, &Bits, sizeof(Val));
			*reinterpret_cast<float*>(Addr) = Val;
			return true;
		}
		case EScalarKind::Float64:
		{
			double Val = 0.0;
			FMemory::Memcpy(&Val, &Cell.Payload0, sizeof(Val));
			*reinterpret_cast<double*>(Addr) = Val;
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
		OutEntry.ReturnSlot.Kind = EScalarKind::Void;

		if (!Function->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure | FUNC_Public) ||
			Function->ParmsSize > 256 ||
			IsFinareRpcFunction(TargetClass, Function))
		{
			OutEntry.bAllScalarPodParams = false;
			return;
		}

		OutEntry.ParmsSize = static_cast<uint16>(Function->ParmsSize);
		bool bAllScalar = true;
		for (TFieldIterator<FProperty> It(Function); It; ++It)
		{
			FProperty* Param = *It;
			if (!Param->HasAnyPropertyFlags(CPF_Parm))
			{
				continue;
			}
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
	}

	inline bool ExecuteCachedScalarFunction(
		UObject* Object,
		FFinareObjectRegistry& Registry,
		const FCachedFunctionEntry& Entry,
		const FFinareNativeValueV3* Args,
		uint32 ArgCount,
		FFinareNativeValueV3* Results,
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

		ProcessTarget->ProcessEvent(Function, StackParams);
		if (ExpectedResults > 0)
		{
			if (Entry.ReturnSlot.Kind == EScalarKind::ObjectHandle)
			{
				UObject* ReturnedObject = Entry.ReturnSlot.ObjectProp != nullptr
					? Entry.ReturnSlot.ObjectProp->GetObjectPropertyValue_InContainer(StackParams)
					: nullptr;
				Results[0] = {};
				Results[0].Kind = EFinareNativeValueKindV3::Object;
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
};

FFinareInvocationBridge::~FFinareInvocationBridge() = default;

bool FFinareInvocationBridge::TryReadPropertyByPathFastV2(
	FFinareObjectHandle Target,
	const uint8* PathData,
	int32 PathLength,
	FFinareNativeValueV3& OutCell,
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

	// Cache miss: resolve once and cache if non-interface, non-stale class.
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
	BuildPropertyEntry(TargetClass, Object->GetClass(), Property, PathData, PathLength, PathHash, NewEntry);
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

bool FFinareInvocationBridge::TryWritePropertyByPathFastV2(
	FFinareObjectHandle Target,
	const uint8* PathData,
	int32 PathLength,
	const FFinareNativeValueV3& ArgCell,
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
	BuildPropertyEntry(TargetClass, Object->GetClass(), Property, PathData, PathLength, PathHash, NewEntry);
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

bool FFinareInvocationBridge::TryInvokeByPathFastV2(
	FFinareObjectHandle Target,
	const uint8* PathData,
	int32 PathLength,
	const FFinareNativeValueV3* Args,
	uint32 ArgCount,
	FFinareNativeValueV3* Results,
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
	BuildFunctionEntry(TargetClass, Object->GetClass(), Function, PathData, PathLength, PathHash, NewEntry);
	if (!NewEntry.bAllScalarPodParams)
	{
		return false;
	}
	FCachedFunctionEntry& Stored = HotPathCache->FunctionPathCache.Add(PathHash, MoveTemp(NewEntry));
	return ExecuteCachedScalarFunction(
		Object, Registry, Stored, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
}

bool FFinareInvocationBridge::TryReadPropertyByIdFastV2(
	FFinareObjectHandle Target,
	uint64 MemberId,
	FFinareNativeValueV3& OutCell,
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
	BuildPropertyEntry(Property->GetOwnerClass(), ReceiverClass, Property, nullptr, 0, MemberId, NewEntry);
	if (!NewEntry.bReadable || NewEntry.Scalar.Kind == EScalarKind::None)
	{
		return false;
	}
	FCachedPropertyEntry& Stored = HotPathCache->PropertyByIdCache.Add(Key, MoveTemp(NewEntry));
	if (!IsDescriptorCompatible(OutCell, Stored.Scalar.Kind))
	{
		return false;
	}
	ReadScalarIntoCell(Object, Stored.Scalar, OutCell);
	Succeed(OutResult);
	bOutHandled = true;
	return true;
}

bool FFinareInvocationBridge::TryWritePropertyByIdFastV2(
	FFinareObjectHandle Target,
	uint64 MemberId,
	const FFinareNativeValueV3& ArgCell,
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
	BuildPropertyEntry(Property->GetOwnerClass(), ReceiverClass, Property, nullptr, 0, MemberId, NewEntry);
	if (!NewEntry.bWritable || NewEntry.Scalar.Kind == EScalarKind::None)
	{
		return false;
	}
	FCachedPropertyEntry& Stored = HotPathCache->PropertyByIdCache.Add(Key, MoveTemp(NewEntry));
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

bool FFinareInvocationBridge::TryInvokeByIdFastV2(
	FFinareObjectHandle Target,
	uint64 MemberId,
	const FFinareNativeValueV3* Args,
	uint32 ArgCount,
	FFinareNativeValueV3* Results,
	uint32 ResultCapacity,
	uint32& OutResultCount,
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
	BuildFunctionEntry(OwnerClass, ReceiverClass, Function, nullptr, 0, MemberId, NewEntry);
	if (!NewEntry.bAllScalarPodParams)
	{
		return false;
	}
	FCachedFunctionEntry& Stored = HotPathCache->FunctionByIdCache.Add(Key, MoveTemp(NewEntry));
	return ExecuteCachedScalarFunction(
		Object, Registry, Stored, Args, ArgCount, Results, ResultCapacity, OutResultCount, bOutHandled, OutResult);
}
