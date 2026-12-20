#include "Blueprint/FinareBlueprintInternal.h"
#include "Engine/Engine.h"
#include "GameFramework/Actor.h"
#include "FinareAsset.h"
#include "FinareComponent.h"
#include "FinareNativeTransport.h"
#include "FinarePropertyValueCodec.h"
#include "FinareWorldSubsystem.h"
#include "FinareWorldContext.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"

namespace UE::Finare::Blueprint::Private
{
	bool PackValueV2(
		const FProperty& Property,
		const void* Container,
		UFinareWorldSubsystem& Host,
		TArray<uint8, TInlineAllocator<512>>& Arena,
		const FFinareManagedValueTypeBinding* TypeBinding,
		TConstArrayView<FName> StructPrefix,
		FFinareNativeValueV3& OutValue,
		FString& OutError,
		bool bDirectValue)
	{
		const void* Value = bDirectValue ? Container : Property.ContainerPtrToValuePtr<void>(Container);
		if (StructPrefix.Num() > 16)
		{
			OutError = TEXT("Managed function value nesting exceeds 16 levels.");
			return false;
		}
		const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(&Property);
		const FSetProperty* SetProperty = CastField<FSetProperty>(&Property);
		const FMapProperty* MapProperty = CastField<FMapProperty>(&Property);
		if (ArrayProperty || SetProperty || MapProperty)
		{
			const int32 Count = ArrayProperty
				                    ? FScriptArrayHelper(ArrayProperty, Value).Num()
				                    : SetProperty
				                    ? FScriptSetHelper(SetProperty, Value).Num()
				                    : FScriptMapHelper(MapProperty, Value).Num();
			const int32 CellsPerEntry = MapProperty ? 2 : 1;
			const int64 DescriptorBytes = static_cast<int64>(Count) * CellsPerEntry * sizeof(FFinareNativeValueV3);
			if (DescriptorBytes > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = TEXT("Container arguments exceed the bounded managed function arena.");
				return false;
			}
			const int32 Offset = Arena.AddZeroed(static_cast<int32>(DescriptorBytes));
			int32 CellIndex = 0;
			auto PackCell = [&](const FProperty& ChildProperty, const void* ChildValue, const TCHAR* Segment)
			{
				TArray<FName, TInlineAllocator<8>> Prefix;
				Prefix.Append(StructPrefix.GetData(), StructPrefix.Num());
				Prefix.Add(FName(Segment));
				FFinareNativeValueV3 Cell;
				if (!PackValueV2(ChildProperty, ChildValue, Host, Arena, TypeBinding, Prefix, Cell, OutError, true))
				{
					return false;
				}
				FMemory::Memcpy(Arena.GetData() + Offset + CellIndex++ * sizeof(Cell), &Cell, sizeof(Cell));
				return true;
			};
			if (ArrayProperty)
			{
				FScriptArrayHelper Array(ArrayProperty, Value);
				for (int32 Index = 0; Index < Array.Num(); ++Index)
				{
					if (!PackCell(*ArrayProperty->Inner, Array.GetRawPtr(Index), TEXT("$element")))
					{
						return false;
					}
				}
			}
			else if (SetProperty)
			{
				FScriptSetHelper Set(SetProperty, Value);
				for (int32 Index = 0; Index < Set.GetMaxIndex(); ++Index)
				{
					if (Set.IsValidIndex(Index) && !PackCell(*SetProperty->ElementProp, Set.GetElementPtr(Index),
					                                         TEXT("$element")))
					{
						return false;
					}
				}
			}
			else
			{
				FScriptMapHelper Map(MapProperty, Value);
				for (int32 Index = 0; Index < Map.GetMaxIndex(); ++Index)
				{
					if (Map.IsValidIndex(Index) &&
						(!PackCell(*MapProperty->KeyProp, Map.GetKeyPtr(Index), TEXT("$key")) ||
							!PackCell(*MapProperty->ValueProp, Map.GetValuePtr(Index), TEXT("$value"))))
					{
						return false;
					}
				}
			}
			OutValue.Kind = ArrayProperty
				                ? EFinareNativeValueKindV3::Array
				                : SetProperty
				                ? EFinareNativeValueKindV3::Set
				                : EFinareNativeValueKindV3::Map;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(
				UE::Finare::PropertyValueCodec::ContainerValueNativeName(Property));
			OutValue.Payload0 = Offset;
			OutValue.Payload1 = DescriptorBytes;
			OutValue.Payload2 = Count;
			OutValue.Payload3 = sizeof(FFinareNativeValueV3);
			return OutValue.TypeId != 0;
		}
		if (const FSoftObjectProperty* Typed = CastField<FSoftObjectProperty>(&Property))
		{
			const FString Path = Typed->GetPropertyValue(Value).ToSoftObjectPath().ToString();
			const FTCHARToUTF8 Utf8(*Path);
			if (Utf8.Length() > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = TEXT("Soft Reference path exceeds the managed function arena.");
				return false;
			}
			const int32 Offset = Arena.AddUninitialized(Utf8.Length());
			if (Utf8.Length() > 0)
			{
				FMemory::Memcpy(Arena.GetData() + Offset, Utf8.Get(), Utf8.Length());
			}
			OutValue.Kind = EFinareNativeValueKindV3::String;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.Payload0 = Offset;
			OutValue.Payload1 = Utf8.Length();
			return true;
		}
		const UEnum* Enum = nullptr;
		int64 EnumValue = 0;
		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(&Property))
		{
			Enum = EnumProperty->GetEnum();
			EnumValue = EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(Value);
		}
		else if (const FByteProperty* ByteEnumProperty = CastField<FByteProperty>(&Property);
			ByteEnumProperty != nullptr && ByteEnumProperty->Enum != nullptr)
		{
			Enum = ByteEnumProperty->Enum;
			EnumValue = ByteEnumProperty->GetPropertyValue(Value);
		}
		if (Enum != nullptr)
		{
			const FString TypePath = Enum->GetPathName();
			if (StructPrefix.IsEmpty() && TypeBinding != nullptr &&
				!TypeBinding->UnrealTypePath.IsEmpty() &&
				TypeBinding->UnrealTypePath != TypePath)
			{
				OutError = FString::Printf(
					TEXT("Blueprint enum parameter '%s' resolved '%s', expected '%s'."),
					*Property.GetName(),
					*TypePath,
					*TypeBinding->UnrealTypePath);
				return false;
			}
			OutValue.Kind = EFinareNativeValueKindV3::Enum;
			OutValue.TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(TypePath);
			OutValue.Payload0 = static_cast<uint64>(EnumValue);
			return OutValue.TypeId != 0;
		}
		if (const FBoolProperty* Typed = CastField<FBoolProperty>(&Property))
		{
			OutValue.Kind = EFinareNativeValueKindV3::Boolean;
			OutValue.Payload0 = Typed->GetPropertyValue(Value) ? 1 : 0;
			return true;
		}
		if (const FByteProperty* Typed = CastField<FByteProperty>(&Property))
		{
			OutValue.Kind = EFinareNativeValueKindV3::UInt8;
			OutValue.Payload0 = Typed->GetPropertyValue(Value);
			return true;
		}
		if (const FIntProperty* Typed = CastField<FIntProperty>(&Property))
		{
			OutValue.Kind = EFinareNativeValueKindV3::Int32;
			OutValue.Payload0 = static_cast<uint64>(static_cast<int64>(
				Typed->GetPropertyValue(Value)));
			return true;
		}
		if (const FInt64Property* Typed = CastField<FInt64Property>(&Property))
		{
			OutValue.Kind = EFinareNativeValueKindV3::Int64;
			OutValue.Payload0 = static_cast<uint64>(Typed->GetPropertyValue(Value));
			return true;
		}
		if (const FFloatProperty* Typed = CastField<FFloatProperty>(&Property))
		{
			OutValue.Kind = EFinareNativeValueKindV3::Float32;
			const float Scalar = Typed->GetPropertyValue(Value);
			uint32 Bits = 0;
			FMemory::Memcpy(&Bits, &Scalar, sizeof(Bits));
			OutValue.Payload0 = Bits;
			return true;
		}
		if (const FDoubleProperty* Typed = CastField<FDoubleProperty>(&Property))
		{
			OutValue.Kind = EFinareNativeValueKindV3::Float64;
			OutValue.Payload0 = DoubleBits(Typed->GetPropertyValue(Value));
			return true;
		}
		if (const FStrProperty* Typed = CastField<FStrProperty>(&Property))
		{
			const FString& String = Typed->GetPropertyValue(Value);
			const FTCHARToUTF8 Utf8(*String);
			if (Utf8.Length() > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = FString::Printf(
					TEXT("Blueprint string parameter '%s' exceeds the %d-byte managed call arena."),
					*Property.GetName(),
					MaximumManagedFunctionArenaBytes);
				return false;
			}
			const int32 Offset = Arena.Num();
			if (Utf8.Length() > 0)
			{
				const int32 AddedOffset = Arena.AddUninitialized(Utf8.Length());
				FMemory::Memcpy(Arena.GetData() + AddedOffset, Utf8.Get(), Utf8.Length());
			}
			OutValue.Kind = EFinareNativeValueKindV3::String;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.Payload0 = static_cast<uint64>(Offset);
			OutValue.Payload1 = static_cast<uint64>(Utf8.Length());
			return true;
		}
		if (const FNameProperty* Typed = CastField<FNameProperty>(&Property))
		{
			const FString String = Typed->GetPropertyValue(Value).ToString();
			const FTCHARToUTF8 Utf8(*String);
			if (Utf8.Length() > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = FString::Printf(
					TEXT("Blueprint name parameter '%s' exceeds the %d-byte managed call arena."),
					*Property.GetName(),
					MaximumManagedFunctionArenaBytes);
				return false;
			}
			const int32 Offset = Arena.Num();
			if (Utf8.Length() > 0)
			{
				const int32 AddedOffset = Arena.AddUninitialized(Utf8.Length());
				FMemory::Memcpy(Arena.GetData() + AddedOffset, Utf8.Get(), Utf8.Length());
			}
			OutValue.Kind = EFinareNativeValueKindV3::Name;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.Payload0 = static_cast<uint64>(Offset);
			OutValue.Payload1 = static_cast<uint64>(Utf8.Length());
			return true;
		}
		if (const FTextProperty* Typed = CastField<FTextProperty>(&Property))
		{
			const FString String = Typed->GetPropertyValue(Value).ToString();
			const FTCHARToUTF8 Utf8(*String);
			if (Utf8.Length() > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = FString::Printf(
					TEXT("Blueprint text parameter '%s' exceeds the %d-byte managed call arena."),
					*Property.GetName(),
					MaximumManagedFunctionArenaBytes);
				return false;
			}
			const int32 Offset = Arena.Num();
			if (Utf8.Length() > 0)
			{
				const int32 AddedOffset = Arena.AddUninitialized(Utf8.Length());
				FMemory::Memcpy(Arena.GetData() + AddedOffset, Utf8.Get(), Utf8.Length());
			}
			OutValue.Kind = EFinareNativeValueKindV3::Text;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.Payload0 = static_cast<uint64>(Offset);
			OutValue.Payload1 = static_cast<uint64>(Utf8.Length());
			return true;
		}
		if (const FObjectPropertyBase* Typed = CastField<FObjectPropertyBase>(&Property))
		{
			UObject* Object = Typed->GetObjectPropertyValue(Value);
			OutValue.Kind = CastField<FClassProperty>(&Property) != nullptr
				                ? EFinareNativeValueKindV3::Class
				                : EFinareNativeValueKindV3::Object;
			if (Object == nullptr)
			{
				OutValue.Flags = EFinareNativeValueFlagsV3::Null;
				return true;
			}
			FFinareObjectHandleResult HandleResult;
			const FFinareObjectHandle Handle = Host.RegisterObject(Object, HandleResult);
			if (!HandleResult.IsSuccess())
			{
				OutError = HandleResult.Message;
				return false;
			}
			OutValue.Payload0 = Handle.Value;
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property);
			Typed != nullptr && Typed->Struct->IsChildOf(TBaseStructure<FVector>::Get()))
		{
			const FVector& Vector = *static_cast<const FVector*>(Value);
			OutValue.Kind = EFinareNativeValueKindV3::Vector3;
			OutValue.Payload0 = DoubleBits(Vector.X);
			OutValue.Payload1 = DoubleBits(Vector.Y);
			OutValue.Payload2 = DoubleBits(Vector.Z);
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FRotator>::Get())
		{
			const FRotator& Rotator = *static_cast<const FRotator*>(Value);
			OutValue.Kind = EFinareNativeValueKindV3::Rotator3;
			OutValue.Payload0 = DoubleBits(Rotator.Pitch);
			OutValue.Payload1 = DoubleBits(Rotator.Yaw);
			OutValue.Payload2 = DoubleBits(Rotator.Roll);
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FTransform>::Get())
		{
			constexpr int32 TransformByteSize = 10 * sizeof(double);
			if (TransformByteSize > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = FString::Printf(
					TEXT("Blueprint transform parameter '%s' exceeds the %d-byte managed call arena."),
					*Property.GetName(),
					MaximumManagedFunctionArenaBytes);
				return false;
			}
			const FTransform& Transform = *static_cast<const FTransform*>(Value);
			const FQuat Rotation = Transform.GetRotation();
			const FVector Translation = Transform.GetTranslation();
			const FVector Scale = Transform.GetScale3D();
			const double Components[10] = {
				Rotation.X, Rotation.Y, Rotation.Z, Rotation.W,
				Translation.X, Translation.Y, Translation.Z,
				Scale.X, Scale.Y, Scale.Z,
			};
			const int32 Offset = Arena.AddUninitialized(TransformByteSize);
			FMemory::Memcpy(Arena.GetData() + Offset, Components, TransformByteSize);
			OutValue.Kind = EFinareNativeValueKindV3::Transform;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.Payload0 = static_cast<uint64>(Offset);
			OutValue.Payload1 = TransformByteSize;
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property))
		{
			if (TypeBinding == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Blueprint struct parameter '%s' has no persistent managed field contract."),
					*Property.GetName());
				return false;
			}
			const FString TypePath = Typed->Struct->GetPathName();
			if (StructPrefix.IsEmpty() && !TypeBinding->UnrealTypePath.IsEmpty() &&
				TypeBinding->UnrealTypePath != TypePath)
			{
				OutError = FString::Printf(
					TEXT("Blueprint struct parameter '%s' resolved '%s', expected '%s'."),
					*Property.GetName(),
					*TypePath,
					*TypeBinding->UnrealTypePath);
				return false;
			}
			TArray<FName, TInlineAllocator<32>> FieldNames;
			CollectDirectStructFields(*TypeBinding, StructPrefix, FieldNames);
			const int64 DescriptorBytes =
				static_cast<int64>(FieldNames.Num()) * sizeof(FFinareNativeValueV3);
			if (DescriptorBytes > MaximumManagedFunctionArenaBytes - Arena.Num())
			{
				OutError = FString::Printf(
					TEXT("Blueprint struct parameter '%s' exceeds the %d-byte managed call arena."),
					*Property.GetName(),
					MaximumManagedFunctionArenaBytes);
				return false;
			}
			const int32 DescriptorOffset = Arena.AddZeroed(static_cast<int32>(DescriptorBytes));
			for (int32 Index = 0; Index < FieldNames.Num(); ++Index)
			{
				const FProperty* Field = FindFProperty<FProperty>(Typed->Struct, FieldNames[Index]);
				if (Field == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Blueprint struct '%s' no longer contains managed field '%s'."),
						*TypePath,
						*FieldNames[Index].ToString());
					return false;
				}
				TArray<FName, TInlineAllocator<8>> ChildPrefix;
				ChildPrefix.Append(StructPrefix.GetData(), StructPrefix.Num());
				ChildPrefix.Add(FieldNames[Index]);
				FFinareNativeValueV3 Cell;
				if (!PackValueV2(
					*Field,
					Value,
					Host,
					Arena,
					TypeBinding,
					ChildPrefix,
					Cell,
					OutError))
				{
					return false;
				}
				FMemory::Memcpy(
					Arena.GetData() + DescriptorOffset +
					Index * sizeof(FFinareNativeValueV3),
					&Cell,
					sizeof(Cell));
			}
			OutValue.Kind = EFinareNativeValueKindV3::Struct;
			OutValue.Flags = EFinareNativeValueFlagsV3::ArenaBacked;
			OutValue.TypeId = UE::Finare::PropertyValueCodec::TypeIdFromPath(TypePath);
			OutValue.Payload0 = DescriptorOffset;
			OutValue.Payload1 = DescriptorBytes;
			OutValue.Payload2 = FieldNames.Num();
			OutValue.Payload3 = sizeof(FFinareNativeValueV3);
			return OutValue.TypeId != 0;
		}
		OutError = FString::Printf(
			TEXT("Blueprint parameter '%s' uses unsupported managed-call property '%s'."),
			*Property.GetName(),
			*Property.GetClass()->GetName());
		return false;
	}

	bool UnpackReturnValueV2(
		const FProperty& Property,
		const FFinareNativeValueV3& Value,
		TConstArrayView<uint8> Arena,
		uint32 ByteCount,
		UFinareWorldSubsystem& Host,
		const FFinareManagedValueTypeBinding* TypeBinding,
		TConstArrayView<FName> StructPrefix,
		void* Result,
		FString& OutError)
	{
		if (ByteCount > static_cast<uint32>(Arena.Num()) || StructPrefix.Num() > 16)
		{
			OutError = TEXT("Managed function result has invalid arena bounds or nesting.");
			return false;
		}
		const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(&Property);
		const FSetProperty* SetProperty = CastField<FSetProperty>(&Property);
		const FMapProperty* MapProperty = CastField<FMapProperty>(&Property);
		if (ArrayProperty || SetProperty || MapProperty)
		{
			const EFinareNativeValueKindV3 Kind = ArrayProperty
				                                      ? EFinareNativeValueKindV3::Array
				                                      : SetProperty
				                                      ? EFinareNativeValueKindV3::Set
				                                      : EFinareNativeValueKindV3::Map;
			const uint64 CellsPerEntry = MapProperty ? 2 : 1;
			if (Value.Kind != Kind || Value.Flags != EFinareNativeValueFlagsV3::ArenaBacked ||
				Value.TypeId != UE::Finare::PropertyValueCodec::TypeIdFromPath(
					UE::Finare::PropertyValueCodec::ContainerValueNativeName(Property)) ||
				Value.Payload2 > MaximumManagedFunctionArenaBytes / (CellsPerEntry * sizeof(FFinareNativeValueV3)) ||
				Value.Payload3 != sizeof(FFinareNativeValueV3) ||
				Value.Payload1 != Value.Payload2 * CellsPerEntry * sizeof(FFinareNativeValueV3) ||
				Value.Payload0 > ByteCount || Value.Payload1 > ByteCount - Value.Payload0)
			{
				OutError = TEXT("Managed container result has invalid kind, type identity, count, or bounds.");
				return false;
			}
			const int32 Count = static_cast<int32>(Value.Payload2);
			int32 CellIndex = 0;
			auto UnpackCell = [&](const FProperty& ChildProperty, void* ChildValue, const TCHAR* Segment)
			{
				TArray<FName, TInlineAllocator<8>> Prefix;
				Prefix.Append(StructPrefix.GetData(), StructPrefix.Num());
				Prefix.Add(FName(Segment));
				FFinareNativeValueV3 Cell;
				FMemory::Memcpy(&Cell, Arena.GetData() + Value.Payload0 + CellIndex++ * sizeof(Cell), sizeof(Cell));
				return UnpackReturnValueV2(ChildProperty, Cell, Arena, ByteCount, Host, TypeBinding, Prefix, ChildValue,
				                           OutError);
			};
			if (ArrayProperty)
			{
				FScriptArrayHelper Array(ArrayProperty, Result);
				Array.EmptyAndAddValues(Count);
				for (int32 Index = 0; Index < Count; ++Index)
				{
					if (!UnpackCell(*ArrayProperty->Inner, Array.GetRawPtr(Index), TEXT("$element")))
					{
						return false;
					}
				}
			}
			else if (SetProperty)
			{
				FScriptSetHelper Set(SetProperty, Result);
				Set.EmptyElements(Count);
				for (int32 Index = 0; Index < Count; ++Index)
				{
					const int32 Added = Set.AddDefaultValue_Invalid_NeedsRehash();
					if (!UnpackCell(*SetProperty->ElementProp, Set.GetElementPtr(Added), TEXT("$element")))
					{
						return false;
					}
				}
				Set.Rehash();
			}
			else
			{
				FScriptMapHelper Map(MapProperty, Result);
				Map.EmptyValues(Count);
				for (int32 Index = 0; Index < Count; ++Index)
				{
					const int32 Added = Map.AddDefaultValue_Invalid_NeedsRehash();
					if (!UnpackCell(*MapProperty->KeyProp, Map.GetKeyPtr(Added), TEXT("$key")) ||
						!UnpackCell(*MapProperty->ValueProp, Map.GetValuePtr(Added), TEXT("$value")))
					{
						return false;
					}
				}
				Map.Rehash();
			}
			return true;
		}
		if (const FSoftObjectProperty* Typed = CastField<FSoftObjectProperty>(&Property))
		{
			if (Value.Kind != EFinareNativeValueKindV3::String ||
				Value.Flags != EFinareNativeValueFlagsV3::ArenaBacked || Value.TypeId != 0 ||
				Value.Payload0 > ByteCount || Value.Payload1 > ByteCount - Value.Payload0)
			{
				OutError = TEXT("Managed Soft Reference result has an invalid path cell.");
				return false;
			}
			const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Arena.GetData() + Value.Payload0),
			                             static_cast<int32>(Value.Payload1));
			const FSoftObjectPath Path(FString(Converted.Length(), Converted.Get()));
			if (!Path.IsNull() && !Path.IsValid())
			{
				OutError = TEXT("Managed Soft Reference result is not a valid Unreal asset path.");
				return false;
			}
			Typed->SetPropertyValue(Result, FSoftObjectPtr(Path));
			return true;
		}
		const UEnum* Enum = nullptr;
		FNumericProperty* EnumStorage = nullptr;
		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(&Property))
		{
			Enum = EnumProperty->GetEnum();
			EnumStorage = EnumProperty->GetUnderlyingProperty();
		}
		else if (FByteProperty* ByteEnumProperty = const_cast<FByteProperty*>(
				CastField<FByteProperty>(&Property));
			ByteEnumProperty != nullptr && ByteEnumProperty->Enum != nullptr)
		{
			Enum = ByteEnumProperty->Enum;
			EnumStorage = ByteEnumProperty;
		}
		if (Enum != nullptr)
		{
			const FString TypePath = Enum->GetPathName();
			if (Value.Kind != EFinareNativeValueKindV3::Enum ||
				Value.Flags != EFinareNativeValueFlagsV3::None ||
				Value.TypeId != UE::Finare::PropertyValueCodec::TypeIdFromPath(TypePath) ||
				(StructPrefix.IsEmpty() && TypeBinding != nullptr &&
					!TypeBinding->UnrealTypePath.IsEmpty() &&
					TypeBinding->UnrealTypePath != TypePath))
			{
				OutError = FString::Printf(
					TEXT("Managed enum result does not match Blueprint enum '%s'."),
					*TypePath);
				return false;
			}
			EnumStorage->SetIntPropertyValue(Result, static_cast<int64>(Value.Payload0));
			return true;
		}
		if (const FBoolProperty* Typed = CastField<FBoolProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Boolean &&
			Value.Payload0 <= 1)
		{
			Typed->SetPropertyValue(Result, Value.Payload0 != 0);
			return true;
		}
		if (const FByteProperty* Typed = CastField<FByteProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::UInt8 &&
			Value.Payload0 <= MAX_uint8)
		{
			Typed->SetPropertyValue(Result, static_cast<uint8>(Value.Payload0));
			return true;
		}
		if (const FIntProperty* Typed = CastField<FIntProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Int32)
		{
			Typed->SetPropertyValue(Result, static_cast<int32>(Value.Payload0));
			return true;
		}
		if (const FInt64Property* Typed = CastField<FInt64Property>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Int64)
		{
			Typed->SetPropertyValue(Result, static_cast<int64>(Value.Payload0));
			return true;
		}
		if (const FFloatProperty* Typed = CastField<FFloatProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Float32)
		{
			const uint32 Bits = static_cast<uint32>(Value.Payload0);
			float Scalar = 0.0f;
			FMemory::Memcpy(&Scalar, &Bits, sizeof(Scalar));
			Typed->SetPropertyValue(Result, Scalar);
			return true;
		}
		if (const FDoubleProperty* Typed = CastField<FDoubleProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Float64)
		{
			Typed->SetPropertyValue(Result, BitsDouble(Value.Payload0));
			return true;
		}
		if (const FStrProperty* Typed = CastField<FStrProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::String &&
			Value.Flags == EFinareNativeValueFlagsV3::ArenaBacked &&
			Value.Payload0 <= ByteCount && Value.Payload1 <= ByteCount - Value.Payload0)
		{
			const int32 Offset = static_cast<int32>(Value.Payload0);
			const int32 Length = static_cast<int32>(Value.Payload1);
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const ANSICHAR*>(Arena.GetData() + Offset),
				Length);
			Typed->SetPropertyValue(Result, FString(Converted.Length(), Converted.Get()));
			return true;
		}
		if (const FNameProperty* Typed = CastField<FNameProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Name &&
			Value.Flags == EFinareNativeValueFlagsV3::ArenaBacked &&
			Value.Payload0 <= ByteCount && Value.Payload1 <= ByteCount - Value.Payload0)
		{
			const int32 Offset = static_cast<int32>(Value.Payload0);
			const int32 Length = static_cast<int32>(Value.Payload1);
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const ANSICHAR*>(Arena.GetData() + Offset),
				Length);
			Typed->SetPropertyValue(
				Result,
				FName(FString(Converted.Length(), Converted.Get())));
			return true;
		}
		if (const FTextProperty* Typed = CastField<FTextProperty>(&Property);
			Typed != nullptr && Value.Kind == EFinareNativeValueKindV3::Text &&
			Value.Flags == EFinareNativeValueFlagsV3::ArenaBacked &&
			Value.Payload0 <= ByteCount && Value.Payload1 <= ByteCount - Value.Payload0)
		{
			const int32 Offset = static_cast<int32>(Value.Payload0);
			const int32 Length = static_cast<int32>(Value.Payload1);
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const ANSICHAR*>(Arena.GetData() + Offset),
				Length);
			Typed->SetPropertyValue(
				Result,
				FText::FromString(FString(Converted.Length(), Converted.Get())));
			return true;
		}
		if (const FObjectPropertyBase* Typed = CastField<FObjectPropertyBase>(&Property);
			Typed != nullptr && Value.Kind ==
			(CastField<FClassProperty>(&Property) != nullptr
				 ? EFinareNativeValueKindV3::Class
				 : EFinareNativeValueKindV3::Object))
		{
			if (Value.Payload0 == 0)
			{
				Typed->SetObjectPropertyValue(Result, nullptr);
				return true;
			}
			FFinareObjectHandleResult HandleResult;
			UObject* Object = Host.ResolveObject({Value.Payload0}, HandleResult);
			if (!HandleResult.IsSuccess() ||
				(Object != nullptr && !Object->IsA(Typed->PropertyClass)))
			{
				OutError = HandleResult.IsSuccess()
					           ? FString::Printf(
						           TEXT("Returned object '%s' is not a '%s'."),
						           *GetPathNameSafe(Object),
						           *GetPathNameSafe(Typed->PropertyClass))
					           : HandleResult.Message;
				return false;
			}
			Typed->SetObjectPropertyValue(Result, Object);
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FRotator>::Get() &&
			Value.Kind == EFinareNativeValueKindV3::Rotator3)
		{
			*static_cast<FRotator*>(Result) = FRotator(
				BitsDouble(Value.Payload0),
				BitsDouble(Value.Payload1),
				BitsDouble(Value.Payload2));
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property);
			Typed != nullptr && Typed->Struct == TBaseStructure<FTransform>::Get() &&
			Value.Kind == EFinareNativeValueKindV3::Transform &&
			Value.Flags == EFinareNativeValueFlagsV3::ArenaBacked &&
			Value.Payload1 == 10 * sizeof(double) && Value.Payload0 <= ByteCount &&
			Value.Payload1 <= ByteCount - Value.Payload0)
		{
			double Components[10] = {};
			FMemory::Memcpy(
				Components,
				Arena.GetData() + static_cast<int32>(Value.Payload0),
				sizeof(Components));
			*static_cast<FTransform*>(Result) = FTransform(
				FQuat(Components[0], Components[1], Components[2], Components[3]),
				FVector(Components[4], Components[5], Components[6]),
				FVector(Components[7], Components[8], Components[9]));
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property);
			Typed != nullptr && Typed->Struct->IsChildOf(TBaseStructure<FVector>::Get()) &&
			Value.Kind == EFinareNativeValueKindV3::Vector3)
		{
			*static_cast<FVector*>(Result) = FVector(
				BitsDouble(Value.Payload0),
				BitsDouble(Value.Payload1),
				BitsDouble(Value.Payload2));
			return true;
		}
		if (const FStructProperty* Typed = CastField<FStructProperty>(&Property))
		{
			if (TypeBinding == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Blueprint struct result '%s' has no persistent managed field contract."),
					*Property.GetName());
				return false;
			}
			const FString TypePath = Typed->Struct->GetPathName();
			TArray<FName, TInlineAllocator<32>> FieldNames;
			CollectDirectStructFields(*TypeBinding, StructPrefix, FieldNames);
			const uint64 DescriptorBytes =
				static_cast<uint64>(FieldNames.Num()) * sizeof(FFinareNativeValueV3);
			if (Value.Kind != EFinareNativeValueKindV3::Struct ||
				Value.Flags != EFinareNativeValueFlagsV3::ArenaBacked ||
				Value.TypeId != UE::Finare::PropertyValueCodec::TypeIdFromPath(TypePath) ||
				Value.Payload1 != DescriptorBytes ||
				Value.Payload2 != static_cast<uint64>(FieldNames.Num()) ||
				Value.Payload3 != sizeof(FFinareNativeValueV3) ||
				Value.Payload0 > ByteCount || Value.Payload1 > ByteCount - Value.Payload0 ||
				(StructPrefix.IsEmpty() && !TypeBinding->UnrealTypePath.IsEmpty() &&
					TypeBinding->UnrealTypePath != TypePath))
			{
				OutError = FString::Printf(
					TEXT("Managed struct result does not match Blueprint struct '%s'."),
					*TypePath);
				return false;
			}
			const int32 DescriptorOffset = static_cast<int32>(Value.Payload0);
			for (int32 Index = 0; Index < FieldNames.Num(); ++Index)
			{
				const FProperty* Field = FindFProperty<FProperty>(Typed->Struct, FieldNames[Index]);
				if (Field == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Blueprint struct '%s' no longer contains managed field '%s'."),
						*TypePath,
						*FieldNames[Index].ToString());
					return false;
				}
				FFinareNativeValueV3 Cell;
				FMemory::Memcpy(
					&Cell,
					Arena.GetData() + DescriptorOffset +
					Index * sizeof(FFinareNativeValueV3),
					sizeof(Cell));
				TArray<FName, TInlineAllocator<8>> ChildPrefix;
				ChildPrefix.Append(StructPrefix.GetData(), StructPrefix.Num());
				ChildPrefix.Add(FieldNames[Index]);
				void* FieldValue = Field->ContainerPtrToValuePtr<void>(Result);
				if (!UnpackReturnValueV2(
					*Field,
					Cell,
					Arena,
					ByteCount,
					Host,
					TypeBinding,
					ChildPrefix,
					FieldValue,
					OutError))
				{
					return false;
				}
			}
			return true;
		}
		OutError = FString::Printf(
			TEXT("Managed return kind %u does not match Blueprint property '%s'."),
			static_cast<uint32>(Value.Kind),
			*Property.GetName());
		return false;
	}
}

