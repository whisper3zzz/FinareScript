#include "Declaration/FinareDeclarationInternal.h"
#include "FinareClassBinding.h"
#include "FinareSoftObjectPath.h"
#include "Containers/StringConv.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Math/Quat.h"
#include "Math/Rotator.h"
#include "Math/Transform.h"
#include "Math/Vector.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StructUtils/PropertyBagMapRef.h"
#include "FinareCompiledChunk.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/TextProperty.h"

namespace UE::Finare::Declaration::Private
{
	bool ResolveBinaryPropertyType(
		uint8 TypeKind,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		EPropertyBagPropertyType& OutType,
		const UObject*& OutTypeObject)
	{
		switch (TypeKind)
		{
		case 0:
			return ResolvePropertyType(TEXT("boolean"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 1:
			return ResolvePropertyType(TEXT("integer"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 2:
			return ResolvePropertyType(TEXT("floatingPoint"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 3:
			return ResolvePropertyType(TEXT("string"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 4:
			return ResolvePropertyType(TEXT("enum"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 5:
			return ResolvePropertyType(TEXT("name"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 6:
			return ResolvePropertyType(TEXT("text"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 7:
			return ResolvePropertyType(TEXT("object"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 8:
			return ResolvePropertyType(TEXT("class"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 9:
			return ResolvePropertyType(TEXT("struct"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 10:
			return ResolvePropertyType(TEXT("softObject"), MetadataName, UnrealType, OutType, OutTypeObject);
		case 11:
			return ResolvePropertyType(TEXT("softClass"), MetadataName, UnrealType, OutType, OutTypeObject);
		default:
			return false;
		}
	}

	bool SetPropertyFromBinary(
		FProperty* Property,
		EPropertyBagPropertyType ExpectedType,
		const UObject* TypeObject,
		const FString& MetadataName,
		const FBinaryDefault& Default,
		void* Destination,
		FString& OutError)
	{
		if (Property == nullptr || Destination == nullptr)
		{
			return false;
		}
		switch (ExpectedType)
		{
		case EPropertyBagPropertyType::Bool:
			if (Default.Kind == EBinaryDefaultKind::Boolean)
			{
				CastFieldChecked<FBoolProperty>(Property)->SetPropertyValue(Destination, Default.bBoolean);
				return true;
			}
			break;
		case EPropertyBagPropertyType::Byte:
			if (Default.Kind == EBinaryDefaultKind::UnsignedInteger && Default.UnsignedInteger <= MAX_uint8)
			{
				CastFieldChecked<FByteProperty>(Property)->SetPropertyValue(
					Destination, static_cast<uint8>(Default.UnsignedInteger));
				return true;
			}
			break;
		case EPropertyBagPropertyType::Int32:
			if (Default.Kind == EBinaryDefaultKind::SignedInteger && Default.SignedInteger >= MIN_int32 && Default.
				SignedInteger <= MAX_int32)
			{
				CastFieldChecked<FIntProperty>(Property)->SetPropertyValue(
					Destination, static_cast<int32>(Default.SignedInteger));
				return true;
			}
			break;
		case EPropertyBagPropertyType::Int64:
			if (Default.Kind == EBinaryDefaultKind::SignedInteger)
			{
				CastFieldChecked<FInt64Property>(Property)->SetPropertyValue(Destination, Default.SignedInteger);
				return true;
			}
			break;
		case EPropertyBagPropertyType::Float:
			if (Default.Kind == EBinaryDefaultKind::FloatingPoint && FMath::IsFinite(
				static_cast<float>(Default.FloatingPoint)))
			{
				CastFieldChecked<FFloatProperty>(Property)->SetPropertyValue(
					Destination, static_cast<float>(Default.FloatingPoint));
				return true;
			}
			break;
		case EPropertyBagPropertyType::Double:
			if (Default.Kind == EBinaryDefaultKind::FloatingPoint)
			{
				CastFieldChecked<FDoubleProperty>(Property)->SetPropertyValue(Destination, Default.FloatingPoint);
				return true;
			}
			break;
		case EPropertyBagPropertyType::String:
			if (Default.Kind == EBinaryDefaultKind::String)
			{
				CastFieldChecked<FStrProperty>(Property)->SetPropertyValue(Destination, Default.Text);
				return true;
			}
			break;
		case EPropertyBagPropertyType::Name:
			if (Default.Kind == EBinaryDefaultKind::Name)
			{
				CastFieldChecked<FNameProperty>(Property)->SetPropertyValue(Destination, FName(*Default.Text));
				return true;
			}
			break;
		case EPropertyBagPropertyType::Text:
			if (Default.Kind == EBinaryDefaultKind::Text)
			{
				CastFieldChecked<FTextProperty>(Property)->SetPropertyValue(
					Destination, FText::FromString(Default.Text));
				return true;
			}
			break;
		case EPropertyBagPropertyType::SoftObject:
		case EPropertyBagPropertyType::SoftClass:
			if (Default.Kind == (ExpectedType == EPropertyBagPropertyType::SoftObject
				                     ? EBinaryDefaultKind::SoftObject
				                     : EBinaryDefaultKind::SoftClass) &&
				FinareSoftObjectPath::IsValid(Default.Text))
			{
				CastFieldChecked<FSoftObjectProperty>(Property)->SetPropertyValue(
					Destination, FSoftObjectPtr(FSoftObjectPath(Default.Text)));
				return true;
			}
			break;
		case EPropertyBagPropertyType::Enum:
			{
				int64 Parsed = 0;
				const UEnum* Enum = Cast<UEnum>(TypeObject);
				if (Default.Kind == EBinaryDefaultKind::Enum && IsJsonIntegerToken(Default.Text) &&
					LexTryParseString(Parsed, *Default.Text) && IsLegalPropertyBagEnumValue(Enum, Parsed))
				{
					if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
					{
						EnumProperty->GetUnderlyingProperty()->SetIntPropertyValue(Destination, Parsed);
					}
					else if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
					{
						ByteProperty->SetPropertyValue(Destination, static_cast<uint8>(Parsed));
					}
					else
					{
						break;
					}
					return true;
				}
				break;
			}
		case EPropertyBagPropertyType::Struct:
			if (Default.Kind == EBinaryDefaultKind::Vector && TypeObject == TBaseStructure<FVector>::Get())
			{
				CastFieldChecked<FStructProperty>(Property)->CopyCompleteValue(Destination, &Default.Vector);
				return true;
			}
			if (Default.Kind == EBinaryDefaultKind::Rotator && TypeObject == TBaseStructure<FRotator>::Get())
			{
				CastFieldChecked<FStructProperty>(Property)->CopyCompleteValue(Destination, &Default.Rotator);
				return true;
			}
			if (Default.Kind == EBinaryDefaultKind::Transform && TypeObject == TBaseStructure<FTransform>::Get())
			{
				CastFieldChecked<FStructProperty>(Property)->CopyCompleteValue(Destination, &Default.Transform);
				return true;
			}
			break;
		case EPropertyBagPropertyType::Object:
		case EPropertyBagPropertyType::Class:
			if (Default.Kind == EBinaryDefaultKind::Null)
			{
				CastFieldChecked<FObjectPropertyBase>(Property)->SetObjectPropertyValue(Destination, nullptr);
				return true;
			}
			break;
		default:
			break;
		}
		OutError = FString::Printf(TEXT("Collection leaf '%s' has an invalid binary default."), *MetadataName);
		return false;
	}

	bool SetCollectionBinaryDefault(
		FInstancedPropertyBag& Bag,
		const FPropertyBagPropertyDesc& Desc,
		const FStateUnrealType& UnrealType,
		const FBinaryDefault& Default,
		FString& OutError)
	{
		if (Default.Children.Num() > 1'000'000 ||
			UnrealType.TypeArguments.Num() != (
				Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Map ? 2 : 1))
		{
			return false;
		}
		const int32 ValueArgumentIndex = Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Map
			                                 ? 1
			                                 : 0;
		if (Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Array)
		{
			const FArrayProperty* Array = CastField<FArrayProperty>(Desc.CachedProperty);
			FScriptArrayHelper Helper(
				Array,
				Desc.CachedProperty->ContainerPtrToValuePtr<void>(Bag.GetMutableValue().GetMemory()));
			for (const FBinaryDefault& Child : Default.Children)
			{
				const int32 Index = Helper.AddValue();
				if (!SetPropertyFromBinary(Array->Inner, Desc.ValueType, Desc.ValueTypeObject,
				                           UnrealType.ArgumentMetadataNames[ValueArgumentIndex], Child,
				                           Helper.GetRawPtr(Index), OutError))
				{
					Helper.RemoveValues(Index);
					return false;
				}
			}
			return true;
		}
		if (Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Set)
		{
			const FSetProperty* Set = CastField<FSetProperty>(Desc.CachedProperty);
			FScriptSetHelper Helper(
				Set,
				Desc.CachedProperty->ContainerPtrToValuePtr<void>(Bag.GetMutableValue().GetMemory()));
			for (const FBinaryDefault& Child : Default.Children)
			{
				FScopedPropertyValue Candidate(Set->ElementProp);
				if (!SetPropertyFromBinary(Set->ElementProp, Desc.ValueType, Desc.ValueTypeObject,
				                           UnrealType.ArgumentMetadataNames[0], Child, Candidate.Value, OutError))
				{
					return false;
				}
				if (Helper.FindElementIndex(Candidate.Value) != INDEX_NONE)
				{
					OutError = FString::Printf(
						TEXT("Collection state '%s' contains a duplicate set value."), *Desc.Name.ToString());
					return false;
				}
				const int32 Index = Helper.AddDefaultValue_Invalid_NeedsRehash();
				Set->ElementProp->CopyCompleteValue(Helper.GetElementPtr(Index), Candidate.Value);
			}
			Helper.Rehash();
			return true;
		}
		if (Default.Children.Num() % 2 != 0)
		{
			return false;
		}
		const FMapProperty* Map = CastField<FMapProperty>(Desc.CachedProperty);
		FScriptMapHelper Helper(
			Map,
			Desc.CachedProperty->ContainerPtrToValuePtr<void>(Bag.GetMutableValue().GetMemory()));
		for (int32 Index = 0; Index < Default.Children.Num(); Index += 2)
		{
			FScopedPropertyValue KeyValue(Map->KeyProp);
			FScopedPropertyValue MappedValue(Map->ValueProp);
			if (!SetPropertyFromBinary(Map->KeyProp, Desc.KeyType, Desc.KeyTypeObject,
			                           UnrealType.ArgumentMetadataNames[0], Default.Children[Index], KeyValue.Value,
			                           OutError) ||
				!SetPropertyFromBinary(Map->ValueProp, Desc.ValueType, Desc.ValueTypeObject,
				                       UnrealType.ArgumentMetadataNames[1], Default.Children[Index + 1],
				                       MappedValue.Value, OutError))
			{
				return false;
			}
			bool bDuplicate = false;
			for (int32 PairIndex = 0; PairIndex < Helper.GetMaxIndex(); ++PairIndex)
			{
				if (Helper.IsValidIndex(PairIndex) && Map->KeyProp->Identical(
					Helper.GetKeyPtr(PairIndex), KeyValue.Value))
				{
					bDuplicate = true;
					break;
				}
			}
			if (bDuplicate)
			{
				OutError = FString::Printf(
					TEXT("Collection state '%s' contains a duplicate map key."), *Desc.Name.ToString());
				return false;
			}
			const int32 PairIndex = Helper.AddDefaultValue_Invalid_NeedsRehash();
			Map->KeyProp->CopyCompleteValue(Helper.GetKeyPtr(PairIndex), KeyValue.Value);
			Map->ValueProp->CopyCompleteValue(Helper.GetValuePtr(PairIndex), MappedValue.Value);
		}
		Helper.Rehash();
		return true;
	}

	bool SetBinaryDefaultValue(
		FInstancedPropertyBag& Bag,
		const FPropertyBagPropertyDesc& Desc,
		const FBinaryDefault& Default,
		const FStateUnrealType* UnrealType,
		FString& OutError)
	{
		if (!Desc.ContainerTypes.IsEmpty())
		{
			const EBinaryDefaultKind ExpectedKind =
				Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Array
					? EBinaryDefaultKind::Array
					: Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Set
					? EBinaryDefaultKind::Set
					: EBinaryDefaultKind::Map;
			if (UnrealType == nullptr || Default.Kind != ExpectedKind)
			{
				OutError = FString::Printf(
					TEXT("State '%s' has a binary default incompatible with its collection type."),
					*Desc.Name.ToString());
				return false;
			}
			return SetCollectionBinaryDefault(Bag, Desc, *UnrealType, Default, OutError);
		}
		if (Default.Kind == EBinaryDefaultKind::Null)
		{
			return Desc.ValueType == EPropertyBagPropertyType::String ||
				Desc.ValueType == EPropertyBagPropertyType::Object ||
				Desc.ValueType == EPropertyBagPropertyType::Class;
		}

		EPropertyBagResult Result = EPropertyBagResult::TypeMismatch;
		switch (Desc.ValueType)
		{
		case EPropertyBagPropertyType::Bool:
			if (Default.Kind == EBinaryDefaultKind::Boolean)
			{
				Result = Bag.SetValueBool(Desc.Name, Default.bBoolean);
			}
			break;
		case EPropertyBagPropertyType::Byte:
			if (Default.Kind == EBinaryDefaultKind::UnsignedInteger && Default.UnsignedInteger <= MAX_uint8)
			{
				Result = Bag.SetValueByte(Desc.Name, static_cast<uint8>(Default.UnsignedInteger));
			}
			break;
		case EPropertyBagPropertyType::Int32:
			if (Default.Kind == EBinaryDefaultKind::SignedInteger &&
				Default.SignedInteger >= MIN_int32 && Default.SignedInteger <= MAX_int32)
			{
				Result = Bag.SetValueInt32(Desc.Name, static_cast<int32>(Default.SignedInteger));
			}
			else if (Default.Kind == EBinaryDefaultKind::UnsignedInteger &&
				Default.UnsignedInteger <= MAX_int32)
			{
				Result = Bag.SetValueInt32(Desc.Name, static_cast<int32>(Default.UnsignedInteger));
			}
			break;
		case EPropertyBagPropertyType::Int64:
			if (Default.Kind == EBinaryDefaultKind::SignedInteger)
			{
				Result = Bag.SetValueInt64(Desc.Name, Default.SignedInteger);
			}
			else if (Default.Kind == EBinaryDefaultKind::UnsignedInteger &&
				Default.UnsignedInteger <= MAX_int64)
			{
				Result = Bag.SetValueInt64(Desc.Name, static_cast<int64>(Default.UnsignedInteger));
			}
			break;
		case EPropertyBagPropertyType::Float:
			if (Default.Kind == EBinaryDefaultKind::FloatingPoint)
			{
				Result = Bag.SetValueFloat(Desc.Name, static_cast<float>(Default.FloatingPoint));
			}
			break;
		case EPropertyBagPropertyType::Double:
			if (Default.Kind == EBinaryDefaultKind::FloatingPoint)
			{
				Result = Bag.SetValueDouble(Desc.Name, Default.FloatingPoint);
			}
			break;
		case EPropertyBagPropertyType::String:
			if (Default.Kind == EBinaryDefaultKind::String ||
				Default.Kind == EBinaryDefaultKind::Enum)
			{
				Result = Bag.SetValueString(Desc.Name, Default.Text);
			}
			break;
		case EPropertyBagPropertyType::Enum:
			if (Default.Kind == EBinaryDefaultKind::Enum)
			{
				int64 EnumValue = 0;
				const UEnum* Enum = Cast<UEnum>(Desc.ValueTypeObject);
				if (LexTryParseString(EnumValue, *Default.Text) &&
					IsLegalPropertyBagEnumValue(Enum, EnumValue))
				{
					Result = Bag.SetValueEnum(
						Desc.Name,
						EnumValue,
						const_cast<UEnum*>(Enum));
				}
			}
			break;
		case EPropertyBagPropertyType::Name:
			if (Default.Kind == EBinaryDefaultKind::Name)
			{
				Result = Bag.SetValueName(Desc.Name, FName(*Default.Text));
			}
			break;
		case EPropertyBagPropertyType::Text:
			if (Default.Kind == EBinaryDefaultKind::Text)
			{
				Result = Bag.SetValueText(Desc.Name, FText::FromString(Default.Text));
			}
			break;
		case EPropertyBagPropertyType::SoftObject:
		case EPropertyBagPropertyType::SoftClass:
			if (Default.Kind == (Desc.ValueType == EPropertyBagPropertyType::SoftObject
				                     ? EBinaryDefaultKind::SoftObject
				                     : EBinaryDefaultKind::SoftClass))
			{
				if (!FinareSoftObjectPath::IsValid(Default.Text))
				{
					break;
				}
				const FSoftObjectPath Path(Default.Text);
				if (Default.Text.IsEmpty() || (Path.IsValid() && Path.ToString() == Default.Text))
				{
					Result = Bag.SetValueSoftPath(Desc.Name, Path);
				}
			}
			break;
		case EPropertyBagPropertyType::Struct:
			if (Default.Kind == EBinaryDefaultKind::Vector &&
				Desc.ValueTypeObject == TBaseStructure<FVector>::Get())
			{
				Result = Bag.SetValueStruct(Desc.Name, Default.Vector);
			}
			else if (Default.Kind == EBinaryDefaultKind::Rotator &&
				Desc.ValueTypeObject == TBaseStructure<FRotator>::Get())
			{
				Result = Bag.SetValueStruct(Desc.Name, Default.Rotator);
			}
			else if (Default.Kind == EBinaryDefaultKind::Transform &&
				Desc.ValueTypeObject == TBaseStructure<FTransform>::Get())
			{
				Result = Bag.SetValueStruct(Desc.Name, Default.Transform);
			}
			break;
		default:
			break;
		}

		if (Result != EPropertyBagResult::Success)
		{
			OutError = FString::Printf(
				TEXT("State '%s' has a binary default incompatible with its declared type."),
				*Desc.Name.ToString());
			return false;
		}
		return true;
	}
}

