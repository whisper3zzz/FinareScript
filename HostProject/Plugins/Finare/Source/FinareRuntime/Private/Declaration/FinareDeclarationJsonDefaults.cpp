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
	bool SetPropertyFromJson(
		FProperty* Property,
		EPropertyBagPropertyType ExpectedType,
		const UObject* TypeObject,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		const TSharedPtr<FJsonValue>& Value,
		void* Destination,
		FString& OutError)
	{
		if (Property == nullptr || Destination == nullptr || !Value.IsValid())
		{
			return false;
		}
		if (Value->IsNull())
		{
			if (ExpectedType == EPropertyBagPropertyType::Object ||
				ExpectedType == EPropertyBagPropertyType::Class)
			{
				CastFieldChecked<FObjectPropertyBase>(Property)->SetObjectPropertyValue(
					Destination, nullptr);
				return true;
			}
			OutError = TEXT("Collection defaults cannot contain null for this leaf type.");
			return false;
		}

		if (ExpectedType == EPropertyBagPropertyType::Bool)
		{
			bool Parsed = false;
			if (Value->TryGetBool(Parsed))
			{
				CastFieldChecked<FBoolProperty>(Property)->SetPropertyValue(Destination, Parsed);
				return true;
			}
		}
		else if (ExpectedType == EPropertyBagPropertyType::Byte ||
			ExpectedType == EPropertyBagPropertyType::Int32 ||
			ExpectedType == EPropertyBagPropertyType::Int64)
		{
			int64 Parsed = 0;
			const int64 Minimum = ExpectedType == EPropertyBagPropertyType::Byte
				                      ? 0
				                      : ExpectedType == EPropertyBagPropertyType::Int32
				                      ? MIN_int32
				                      : MIN_int64;
			const int64 Maximum = ExpectedType == EPropertyBagPropertyType::Byte
				                      ? MAX_uint8
				                      : ExpectedType == EPropertyBagPropertyType::Int32
				                      ? MAX_int32
				                      : MAX_int64;
			if (ParseJsonInt64(Value, Parsed) && Parsed >= Minimum && Parsed <= Maximum)
			{
				if (ExpectedType == EPropertyBagPropertyType::Byte)
				{
					CastFieldChecked<FByteProperty>(Property)->SetPropertyValue(
						Destination, static_cast<uint8>(Parsed));
				}
				else if (ExpectedType == EPropertyBagPropertyType::Int32)
				{
					CastFieldChecked<FIntProperty>(Property)->SetPropertyValue(
						Destination, static_cast<int32>(Parsed));
				}
				else
				{
					CastFieldChecked<FInt64Property>(Property)->SetPropertyValue(Destination, Parsed);
				}
				return true;
			}
		}
		else if (ExpectedType == EPropertyBagPropertyType::Float ||
			ExpectedType == EPropertyBagPropertyType::Double)
		{
			double Parsed = 0.0;
			if (ParseJsonDouble(Value, Parsed))
			{
				if (ExpectedType == EPropertyBagPropertyType::Float)
				{
					const float Converted = static_cast<float>(Parsed);
					if (!FMath::IsFinite(Converted))
					{
						return false;
					}
					CastFieldChecked<FFloatProperty>(Property)->SetPropertyValue(Destination, Converted);
				}
				else
				{
					CastFieldChecked<FDoubleProperty>(Property)->SetPropertyValue(Destination, Parsed);
				}
				return true;
			}
		}
		else if (ExpectedType == EPropertyBagPropertyType::String && Value->Type == EJson::String)
		{
			CastFieldChecked<FStrProperty>(Property)->SetPropertyValue(Destination, Value->AsString());
			return true;
		}
		else if (ExpectedType == EPropertyBagPropertyType::Name && Value->Type == EJson::String)
		{
			CastFieldChecked<FNameProperty>(Property)->SetPropertyValue(Destination, FName(*Value->AsString()));
			return true;
		}
		else if (ExpectedType == EPropertyBagPropertyType::Text && Value->Type == EJson::String)
		{
			CastFieldChecked<FTextProperty>(Property)->SetPropertyValue(
				Destination, FText::FromString(Value->AsString()));
			return true;
		}
		else if ((ExpectedType == EPropertyBagPropertyType::SoftObject ||
			ExpectedType == EPropertyBagPropertyType::SoftClass) && Value->Type == EJson::String)
		{
			const FString PathText = Value->AsString();
			if (FinareSoftObjectPath::IsValid(PathText))
			{
				CastFieldChecked<FSoftObjectProperty>(Property)->SetPropertyValue(
					Destination, FSoftObjectPtr(FSoftObjectPath(PathText)));
				return true;
			}
		}
		else if (ExpectedType == EPropertyBagPropertyType::Enum && Value->Type == EJson::String)
		{
			FString Token = Value->AsString();
			int64 Parsed = 0;
			const UEnum* Enum = Cast<UEnum>(TypeObject);
			if (IsJsonIntegerToken(Token) && LexTryParseString(Parsed, *Token) &&
				IsLegalPropertyBagEnumValue(Enum, Parsed))
			{
				if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
				{
					EnumProperty->GetUnderlyingProperty()->SetIntPropertyValue(
						Destination, Parsed);
				}
				else if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
				{
					ByteProperty->SetPropertyValue(Destination, static_cast<uint8>(Parsed));
				}
				else
				{
					return false;
				}
				return true;
			}
		}
		else if (ExpectedType == EPropertyBagPropertyType::Struct && Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			if (TypeObject == TBaseStructure<FVector>::Get() && Object.IsValid() && Object->Values.Num() == 3)
			{
				double X = 0.0, Y = 0.0, Z = 0.0;
				if (ParseJsonDouble(Object->TryGetField(TEXT("x")), X) &&
					ParseJsonDouble(Object->TryGetField(TEXT("y")), Y) &&
					ParseJsonDouble(Object->TryGetField(TEXT("z")), Z))
				{
					const FVector Vector(X, Y, Z);
					CastFieldChecked<FStructProperty>(Property)->CopyCompleteValue(Destination, &Vector);
					return true;
				}
			}
			else if (TypeObject == TBaseStructure<FRotator>::Get() && Object.IsValid() && Object->Values.Num() == 3)
			{
				double Pitch = 0.0, Yaw = 0.0, Roll = 0.0;
				if (ParseJsonDouble(Object->TryGetField(TEXT("pitch")), Pitch) &&
					ParseJsonDouble(Object->TryGetField(TEXT("yaw")), Yaw) &&
					ParseJsonDouble(Object->TryGetField(TEXT("roll")), Roll))
				{
					const FRotator Rotator(Pitch, Yaw, Roll);
					CastFieldChecked<FStructProperty>(Property)->CopyCompleteValue(Destination, &Rotator);
					return true;
				}
			}
			else if (TypeObject == TBaseStructure<FTransform>::Get() && Object.IsValid() && Object->Values.Num() == 3)
			{
				const TSharedPtr<FJsonObject>* Rotation = nullptr;
				const TSharedPtr<FJsonObject>* Translation = nullptr;
				const TSharedPtr<FJsonObject>* Scale = nullptr;
				if (Object->TryGetObjectField(TEXT("rotation"), Rotation) &&
					Object->TryGetObjectField(TEXT("translation"), Translation) &&
					Object->TryGetObjectField(TEXT("scale3D"), Scale) &&
					Rotation != nullptr && Translation != nullptr && Scale != nullptr)
				{
					double X = 0.0, Y = 0.0, Z = 0.0, W = 0.0;
					double TX = 0.0, TY = 0.0, TZ = 0.0;
					double SX = 0.0, SY = 0.0, SZ = 0.0;
					if ((*Rotation)->Values.Num() == 4 && (*Translation)->Values.Num() == 3 && (*Scale)->Values.Num() ==
						3 &&
						ParseJsonDouble((*Rotation)->TryGetField(TEXT("x")), X) &&
						ParseJsonDouble((*Rotation)->TryGetField(TEXT("y")), Y) &&
						ParseJsonDouble((*Rotation)->TryGetField(TEXT("z")), Z) &&
						ParseJsonDouble((*Rotation)->TryGetField(TEXT("w")), W) &&
						ParseJsonDouble((*Translation)->TryGetField(TEXT("x")), TX) &&
						ParseJsonDouble((*Translation)->TryGetField(TEXT("y")), TY) &&
						ParseJsonDouble((*Translation)->TryGetField(TEXT("z")), TZ) &&
						ParseJsonDouble((*Scale)->TryGetField(TEXT("x")), SX) &&
						ParseJsonDouble((*Scale)->TryGetField(TEXT("y")), SY) &&
						ParseJsonDouble((*Scale)->TryGetField(TEXT("z")), SZ) &&
						FMath::IsNearlyEqual(X * X + Y * Y + Z * Z + W * W, 1.0, 1e-6))
					{
						const FTransform Transform(FQuat(X, Y, Z, W), FVector(TX, TY, TZ), FVector(SX, SY, SZ));
						CastFieldChecked<FStructProperty>(Property)->CopyCompleteValue(Destination, &Transform);
						return true;
					}
				}
			}
		}

		OutError = FString::Printf(TEXT("Collection leaf '%s' has an invalid default."), *MetadataName);
		return false;
	}

	bool AddCollectionLeaf(
		FScriptArrayHelper& Helper,
		FProperty* Property,
		EPropertyBagPropertyType Type,
		const UObject* TypeObject,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		const TSharedPtr<FJsonValue>& Value,
		FString& OutError)
	{
		const int32 Index = Helper.AddValue();
		if (!SetPropertyFromJson(Property, Type, TypeObject, MetadataName, UnrealType, Value,
		                         Helper.GetRawPtr(Index), OutError))
		{
			Helper.RemoveValues(Index);
			return false;
		}
		return true;
	}

	bool ValidateCollectionHashability(
		const FPropertyBagPropertyDesc& Desc,
		FString& OutError)
	{
		if (Desc.ContainerTypes.IsEmpty())
		{
			return true;
		}
		const EPropertyBagContainerType Container = Desc.ContainerTypes.GetFirstContainerType();
		if (Container == EPropertyBagContainerType::Array)
		{
			return true;
		}
		if (Container == EPropertyBagContainerType::Set)
		{
			const FSetProperty* Set = CastField<FSetProperty>(Desc.CachedProperty);
			if (Set == nullptr || Set->ElementProp == nullptr ||
				!Set->ElementProp->HasAllPropertyFlags(CPF_HasGetValueTypeHash))
			{
				OutError = FString::Printf(
					TEXT("Collection state '%s' uses an element type that Unreal cannot hash."),
					*Desc.Name.ToString());
				return false;
			}
			return true;
		}
		if (Container == EPropertyBagContainerType::Map)
		{
			const FMapProperty* Map = CastField<FMapProperty>(Desc.CachedProperty);
			if (Map == nullptr || Map->KeyProp == nullptr ||
				!Map->KeyProp->HasAllPropertyFlags(CPF_HasGetValueTypeHash))
			{
				OutError = FString::Printf(
					TEXT("Collection state '%s' uses a map key type that Unreal cannot hash."),
					*Desc.Name.ToString());
				return false;
			}
		}
		return true;
	}

	bool SetCollectionJsonDefault(
		FInstancedPropertyBag& Bag,
		const FPropertyBagPropertyDesc& Desc,
		const FStateUnrealType& UnrealType,
		const TSharedPtr<FJsonValue>& DefaultValue,
		FString& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
		if (!DefaultValue.IsValid() || !DefaultValue->TryGetArray(Items) || Items == nullptr ||
			UnrealType.TypeArguments.Num() != (
				Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Map ? 2 : 1))
		{
			OutError = FString::Printf(TEXT("Collection state '%s' requires an array default."), *Desc.Name.ToString());
			return false;
		}
		const int32 ValueArgumentIndex = Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Map
			                                 ? 1
			                                 : 0;
		const FString& ValueMetadata = UnrealType.ArgumentMetadataNames[ValueArgumentIndex];
		const FStateUnrealType& ValueUnrealType = UnrealType.TypeArguments[ValueArgumentIndex];
		if (Desc.ContainerTypes.GetFirstContainerType() == EPropertyBagContainerType::Array)
		{
			const FArrayProperty* Array = CastField<FArrayProperty>(Desc.CachedProperty);
			FScriptArrayHelper Helper(
				Array,
				Desc.CachedProperty->ContainerPtrToValuePtr<void>(Bag.GetMutableValue().GetMemory()));
			for (const TSharedPtr<FJsonValue>& Item : *Items)
			{
				if (!AddCollectionLeaf(Helper, Array->Inner, Desc.ValueType, Desc.ValueTypeObject,
				                       ValueMetadata, ValueUnrealType, Item, OutError))
				{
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
			for (const TSharedPtr<FJsonValue>& Item : *Items)
			{
				FScopedPropertyValue Candidate(Set->ElementProp);
				if (!SetPropertyFromJson(Set->ElementProp, Desc.ValueType, Desc.ValueTypeObject,
				                         ValueMetadata, ValueUnrealType, Item, Candidate.Value, OutError))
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
		const FMapProperty* Map = CastField<FMapProperty>(Desc.CachedProperty);
		FScriptMapHelper Helper(
			Map,
			Desc.CachedProperty->ContainerPtrToValuePtr<void>(Bag.GetMutableValue().GetMemory()));
		const FString& KeyMetadata = UnrealType.ArgumentMetadataNames[0];
		const FStateUnrealType& KeyUnrealType = UnrealType.TypeArguments[0];
		for (const TSharedPtr<FJsonValue>& Item : *Items)
		{
			const TSharedPtr<FJsonObject> Object = Item.IsValid() ? Item->AsObject() : nullptr;
			const TSharedPtr<FJsonValue> Key = Object.IsValid() ? Object->TryGetField(TEXT("key")) : nullptr;
			const TSharedPtr<FJsonValue> Value = Object.IsValid() ? Object->TryGetField(TEXT("value")) : nullptr;
			if (!Object.IsValid() || Object->Values.Num() != 2 || !Key.IsValid() || !Value.IsValid())
			{
				OutError = FString::Printf(
					TEXT("Collection state '%s' contains an invalid map entry."), *Desc.Name.ToString());
				return false;
			}
			FScopedPropertyValue KeyValue(Map->KeyProp);
			FScopedPropertyValue MappedValue(Map->ValueProp);
			if (!SetPropertyFromJson(Map->KeyProp, Desc.KeyType, Desc.KeyTypeObject,
			                         KeyMetadata, KeyUnrealType, Key, KeyValue.Value, OutError) ||
				!SetPropertyFromJson(Map->ValueProp, Desc.ValueType, Desc.ValueTypeObject,
				                     ValueMetadata, ValueUnrealType, Value, MappedValue.Value, OutError))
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
			const int32 Index = Helper.AddDefaultValue_Invalid_NeedsRehash();
			Map->KeyProp->CopyCompleteValue(Helper.GetKeyPtr(Index), KeyValue.Value);
			Map->ValueProp->CopyCompleteValue(Helper.GetValuePtr(Index), MappedValue.Value);
		}
		Helper.Rehash();
		return true;
	}

	bool SetDefaultValue(
		FInstancedPropertyBag& Bag,
		const FPropertyBagPropertyDesc& Desc,
		const TSharedPtr<FJsonValue>& DefaultValue,
		const FStateUnrealType* UnrealType,
		FString& OutError)
	{
		if (!DefaultValue.IsValid())
		{
			OutError = FString::Printf(
				TEXT("State '%s' is missing its defaultValue."),
				*Desc.Name.ToString());
			return false;
		}
		if (!Desc.ContainerTypes.IsEmpty())
		{
			return UnrealType != nullptr &&
				!DefaultValue->IsNull() &&
				SetCollectionJsonDefault(Bag, Desc, *UnrealType, DefaultValue, OutError);
		}
		if (DefaultValue->IsNull())
		{
			return Desc.ValueType == EPropertyBagPropertyType::String ||
				Desc.ValueType == EPropertyBagPropertyType::Object ||
				Desc.ValueType == EPropertyBagPropertyType::Class;
		}

		EPropertyBagResult Result = EPropertyBagResult::TypeMismatch;
		switch (Desc.ValueType)
		{
		case EPropertyBagPropertyType::Bool:
			if (DefaultValue->Type == EJson::Boolean)
			{
				Result = Bag.SetValueBool(Desc.Name, DefaultValue->AsBool());
			}
			break;
		case EPropertyBagPropertyType::Byte:
			if (DefaultValue->Type == EJson::Number)
			{
				int64 Number = 0;
				if (ParseJsonInt64(DefaultValue, Number) && Number >= 0 && Number <= MAX_uint8)
				{
					Result = Bag.SetValueByte(Desc.Name, static_cast<uint8>(Number));
				}
			}
			break;
		case EPropertyBagPropertyType::Int32:
			if (DefaultValue->Type == EJson::Number)
			{
				int64 Number = 0;
				if (ParseJsonInt64(DefaultValue, Number) && Number >= MIN_int32 && Number <= MAX_int32)
				{
					Result = Bag.SetValueInt32(Desc.Name, static_cast<int32>(Number));
				}
			}
			break;
		case EPropertyBagPropertyType::Int64:
			if (DefaultValue->Type == EJson::Number)
			{
				int64 Number = 0;
				if (ParseJsonInt64(DefaultValue, Number))
				{
					Result = Bag.SetValueInt64(Desc.Name, Number);
				}
			}
			break;
		case EPropertyBagPropertyType::Float:
			if (DefaultValue->Type == EJson::Number)
			{
				double Number = 0.0;
				if (ParseJsonDouble(DefaultValue, Number) && FMath::IsFinite(static_cast<float>(Number)))
				{
					Result = Bag.SetValueFloat(Desc.Name, static_cast<float>(Number));
				}
			}
			break;
		case EPropertyBagPropertyType::Double:
			if (DefaultValue->Type == EJson::Number)
			{
				double Number = 0.0;
				if (ParseJsonDouble(DefaultValue, Number))
				{
					Result = Bag.SetValueDouble(Desc.Name, Number);
				}
			}
			break;
		case EPropertyBagPropertyType::String:
			if (DefaultValue->Type == EJson::String)
			{
				Result = Bag.SetValueString(Desc.Name, DefaultValue->AsString());
			}
			break;
		case EPropertyBagPropertyType::SoftObject:
		case EPropertyBagPropertyType::SoftClass:
			if (DefaultValue->Type == EJson::String)
			{
				const FString PathText = DefaultValue->AsString();
				if (!FinareSoftObjectPath::IsValid(PathText))
				{
					break;
				}
				const FSoftObjectPath Path(PathText);
				if (PathText.IsEmpty() || (Path.IsValid() && Path.ToString() == PathText))
				{
					Result = Bag.SetValueSoftPath(Desc.Name, Path);
				}
			}
			break;
		case EPropertyBagPropertyType::Enum:
			if (DefaultValue->Type == EJson::String)
			{
				int64 EnumValue = 0;
				const UEnum* Enum = Cast<UEnum>(Desc.ValueTypeObject);
				if (LexTryParseString(EnumValue, *DefaultValue->AsString()) &&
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
			if (DefaultValue->Type == EJson::String)
			{
				Result = Bag.SetValueName(Desc.Name, FName(*DefaultValue->AsString()));
			}
			break;
		case EPropertyBagPropertyType::Text:
			if (DefaultValue->Type == EJson::String)
			{
				Result = Bag.SetValueText(Desc.Name, FText::FromString(DefaultValue->AsString()));
			}
			break;
		case EPropertyBagPropertyType::Struct:
			if (Desc.ValueTypeObject == TBaseStructure<FVector>::Get() &&
				DefaultValue->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject> Object = DefaultValue->AsObject();
				double X = 0.0;
				double Y = 0.0;
				double Z = 0.0;
				if (Object.IsValid() &&
					Object->TryGetNumberField(TEXT("x"), X) && FMath::IsFinite(X) &&
					Object->TryGetNumberField(TEXT("y"), Y) && FMath::IsFinite(Y) &&
					Object->TryGetNumberField(TEXT("z"), Z) && FMath::IsFinite(Z) &&
					Object->Values.Num() == 3)
				{
					Result = Bag.SetValueStruct(Desc.Name, FVector(X, Y, Z));
				}
			}
			else if (Desc.ValueTypeObject == TBaseStructure<FRotator>::Get() &&
				DefaultValue->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject> Object = DefaultValue->AsObject();
				double Pitch = 0.0;
				double Yaw = 0.0;
				double Roll = 0.0;
				if (Object.IsValid() && Object->Values.Num() == 3 &&
					Object->TryGetNumberField(TEXT("pitch"), Pitch) && FMath::IsFinite(Pitch) &&
					Object->TryGetNumberField(TEXT("yaw"), Yaw) && FMath::IsFinite(Yaw) &&
					Object->TryGetNumberField(TEXT("roll"), Roll) && FMath::IsFinite(Roll))
				{
					Result = Bag.SetValueStruct(Desc.Name, FRotator(Pitch, Yaw, Roll));
				}
			}
			else if (Desc.ValueTypeObject == TBaseStructure<FTransform>::Get() &&
				DefaultValue->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject> Object = DefaultValue->AsObject();
				const TSharedPtr<FJsonObject>* RotationObject = nullptr;
				const TSharedPtr<FJsonObject>* TranslationObject = nullptr;
				const TSharedPtr<FJsonObject>* ScaleObject = nullptr;
				if (Object.IsValid() && Object->Values.Num() == 3 &&
					Object->TryGetObjectField(TEXT("rotation"), RotationObject) &&
					Object->TryGetObjectField(TEXT("translation"), TranslationObject) &&
					Object->TryGetObjectField(TEXT("scale3D"), ScaleObject) &&
					RotationObject != nullptr && TranslationObject != nullptr && ScaleObject != nullptr)
				{
					double X = 0.0;
					double Y = 0.0;
					double Z = 0.0;
					double W = 0.0;
					double TX = 0.0;
					double TY = 0.0;
					double TZ = 0.0;
					double SX = 0.0;
					double SY = 0.0;
					double SZ = 0.0;
					if ((*RotationObject)->Values.Num() == 4 &&
						(*RotationObject)->TryGetNumberField(TEXT("x"), X) && FMath::IsFinite(X) &&
						(*RotationObject)->TryGetNumberField(TEXT("y"), Y) && FMath::IsFinite(Y) &&
						(*RotationObject)->TryGetNumberField(TEXT("z"), Z) && FMath::IsFinite(Z) &&
						(*RotationObject)->TryGetNumberField(TEXT("w"), W) && FMath::IsFinite(W) &&
						(*TranslationObject)->Values.Num() == 3 &&
						(*TranslationObject)->TryGetNumberField(TEXT("x"), TX) && FMath::IsFinite(TX) &&
						(*TranslationObject)->TryGetNumberField(TEXT("y"), TY) && FMath::IsFinite(TY) &&
						(*TranslationObject)->TryGetNumberField(TEXT("z"), TZ) && FMath::IsFinite(TZ) &&
						(*ScaleObject)->Values.Num() == 3 &&
						(*ScaleObject)->TryGetNumberField(TEXT("x"), SX) && FMath::IsFinite(SX) &&
						(*ScaleObject)->TryGetNumberField(TEXT("y"), SY) && FMath::IsFinite(SY) &&
						(*ScaleObject)->TryGetNumberField(TEXT("z"), SZ) && FMath::IsFinite(SZ))
					{
						const double LengthSquared = X * X + Y * Y + Z * Z + W * W;
						if (FMath::IsNearlyEqual(LengthSquared, 1.0, 1e-6))
						{
							Result = Bag.SetValueStruct(
								Desc.Name,
								FTransform(FQuat(X, Y, Z, W), FVector(TX, TY, TZ), FVector(SX, SY, SZ)));
						}
					}
				}
			}
			break;
		default:
			break;
		}

		if (Result != EPropertyBagResult::Success)
		{
			OutError = FString::Printf(
				TEXT("State '%s' has a defaultValue incompatible with its declared type."),
				*Desc.Name.ToString());
			return false;
		}
		return true;
	}

	bool SelectAsset(
		const TArray<TSharedPtr<FJsonValue>>& Assets,
		const FString& RequestedAssetPath,
		TSharedPtr<FJsonObject>& OutAsset,
		FString& OutAssetPath,
		FString& OutError)
	{
		for (const TSharedPtr<FJsonValue>& AssetValue : Assets)
		{
			const TSharedPtr<FJsonObject> Asset = AssetValue.IsValid()
				                                      ? AssetValue->AsObject()
				                                      : nullptr;
			FString AssetPath;
			if (!Asset.IsValid() || !Asset->TryGetStringField(TEXT("assetPath"), AssetPath))
			{
				OutError = TEXT("Declaration assets must contain an assetPath string.");
				return false;
			}
			if ((RequestedAssetPath.IsEmpty() && Assets.Num() == 1) ||
				AssetPath == RequestedAssetPath)
			{
				OutAsset = Asset;
				OutAssetPath = MoveTemp(AssetPath);
				return true;
			}
		}

		OutError = RequestedAssetPath.IsEmpty()
			           ? TEXT("DeclarationAssetPath is required when a declaration contains multiple assets.")
			           : FString::Printf(
				           TEXT("Declaration does not contain assetPath '%s'."),
				           *RequestedAssetPath);
		return false;
	}

	TArray<FGuid> CollectAllPropertyIds(const FInstancedPropertyBag& Bag)
	{
		TArray<FGuid> Result;
		if (const UPropertyBag* BagStruct = Bag.GetPropertyBagStruct())
		{
			Result.Reserve(BagStruct->GetPropertyDescs().Num());
			for (const FPropertyBagPropertyDesc& Desc : BagStruct->GetPropertyDescs())
			{
				Result.Add(Desc.ID);
			}
		}
		return Result;
	}

}
