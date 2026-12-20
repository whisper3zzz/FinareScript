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
	bool ReadJsonNumberToken(const TSharedPtr<FJsonValue>& Value, FString& OutToken)
	{
		return Value.IsValid() && Value->Type == EJson::Number &&
			Value->TryGetString(OutToken) && !OutToken.IsEmpty();
	}

	bool IsJsonIntegerToken(const FString& Token)
	{
		int32 Start = 0;
		if (Token.StartsWith(TEXT("-")))
		{
			Start = 1;
		}
		if (Start == Token.Len())
		{
			return false;
		}
		if (Token[Start] == TEXT('0') && Token.Len() > Start + 1)
		{
			return false;
		}
		for (int32 Index = Start; Index < Token.Len(); ++Index)
		{
			if (Token[Index] < TEXT('0') || Token[Index] > TEXT('9'))
			{
				return false;
			}
		}
		return true;
	}

	bool ParseJsonInt64(const TSharedPtr<FJsonValue>& Value, int64& OutValue)
	{
		FString Token;
		if (!ReadJsonNumberToken(Value, Token) || !IsJsonIntegerToken(Token))
		{
			return false;
		}
		const bool bNegative = Token.StartsWith(TEXT("-"));
		const int32 Start = bNegative ? 1 : 0;
		uint64 Magnitude = 0;
		const uint64 Limit = bNegative ? (static_cast<uint64>(MAX_int64) + 1ull) : static_cast<uint64>(MAX_int64);
		for (int32 Index = Start; Index < Token.Len(); ++Index)
		{
			const uint64 Digit = static_cast<uint64>(Token[Index] - TEXT('0'));
			if (Magnitude > (Limit - Digit) / 10ull)
			{
				return false;
			}
			Magnitude = Magnitude * 10ull + Digit;
		}
		if (bNegative)
		{
			if (Magnitude == static_cast<uint64>(MAX_int64) + 1ull)
			{
				OutValue = MIN_int64;
			}
			else
			{
				OutValue = -static_cast<int64>(Magnitude);
			}
		}
		else
		{
			OutValue = static_cast<int64>(Magnitude);
		}
		return true;
	}

	bool ParseJsonDouble(const TSharedPtr<FJsonValue>& Value, double& OutValue)
	{
		FString Token;
		return ReadJsonNumberToken(Value, Token) && LexTryParseString(OutValue, *Token) &&
			FMath::IsFinite(OutValue);
	}

	bool ParseSemanticId(const FString& SemanticId, FGuid& OutId)
	{
		FString Digits = SemanticId;
		if (!Digits.RemoveFromStart(TEXT("us_")) || Digits.Len() != 32)
		{
			return false;
		}
		return FGuid::ParseExact(Digits, EGuidFormats::Digits, OutId);
	}

	bool HasBlueprintOverrideMetadata(
		const TArray<TSharedPtr<FJsonValue>>& Assets)
	{
		for (const TSharedPtr<FJsonValue>& AssetValue : Assets)
		{
			const TSharedPtr<FJsonObject> Asset = AssetValue.IsValid()
				                                      ? AssetValue->AsObject()
				                                      : nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
			if (!Asset.IsValid() ||
				!Asset->TryGetArrayField(TEXT("functions"), Functions) ||
				Functions == nullptr)
			{
				continue;
			}
			for (const TSharedPtr<FJsonValue>& FunctionValue : *Functions)
			{
				const TSharedPtr<FJsonObject> Function = FunctionValue.IsValid()
					                                         ? FunctionValue->AsObject()
					                                         : nullptr;
				const TSharedPtr<FJsonObject>* BlueprintEvent = nullptr;
				const TSharedPtr<FJsonObject>* Override = nullptr;
				if (Function.IsValid() &&
					Function->TryGetObjectField(TEXT("blueprintEvent"), BlueprintEvent) &&
					BlueprintEvent != nullptr && BlueprintEvent->IsValid() &&
					(*BlueprintEvent)->TryGetObjectField(TEXT("override"), Override) &&
					Override != nullptr && Override->IsValid())
				{
					return true;
				}
			}
		}
		return false;
	}

	bool IsLegalEnumValue(const UEnum* Enum, int64 Value)
	{
		if (Enum == nullptr)
		{
			return false;
		}
		for (int32 Index = 0; Index < Enum->NumEnums(); ++Index)
		{
			if (Enum->GetValueByIndex(Index) == Value)
			{
				return true;
			}
		}
		return false;
	}

	bool IsLegalPropertyBagEnumValue(const UEnum* Enum, int64 Value)
	{
		if (!IsLegalEnumValue(Enum, Value))
		{
			return false;
		}

		// PropertyBag follows UHT here: non enum-class UEnums are represented by
		// FByteProperty, while enum classes retain their declared integral type.
		return Enum->GetCppForm() == UEnum::ECppForm::EnumClass ||
			(Value >= 0 && Value <= 255);
	}

	bool ResolvePropertyType(
		const FString& Kind,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		EPropertyBagPropertyType& OutType,
		const UObject*& OutTypeObject)
	{
		OutTypeObject = nullptr;
		if (Kind == TEXT("boolean"))
		{
			OutType = EPropertyBagPropertyType::Bool;
			return MetadataName == TEXT("System.Boolean");
		}
		if (Kind == TEXT("integer"))
		{
			if (MetadataName == TEXT("System.Byte"))
			{
				OutType = EPropertyBagPropertyType::Byte;
				return true;
			}
			if (MetadataName == TEXT("System.Int64"))
			{
				OutType = EPropertyBagPropertyType::Int64;
				return true;
			}
			if (MetadataName == TEXT("System.Int32"))
			{
				OutType = EPropertyBagPropertyType::Int32;
				return true;
			}
			return false;
		}
		if (Kind == TEXT("floatingPoint"))
		{
			if (MetadataName == TEXT("System.Single"))
			{
				OutType = EPropertyBagPropertyType::Float;
				return true;
			}
			if (MetadataName == TEXT("System.Double"))
			{
				OutType = EPropertyBagPropertyType::Double;
				return true;
			}
			return false;
		}
		if (Kind == TEXT("string") && MetadataName == TEXT("System.String"))
		{
			OutType = EPropertyBagPropertyType::String;
			return true;
		}
		if (Kind == TEXT("enum"))
		{
			if (UnrealType.bPresent)
			{
				if (UnrealType.Kind != 0 || !UnrealType.TypeArguments.IsEmpty())
				{
					return false;
				}
				UEnum* Enum = LoadObject<UEnum>(nullptr, *UnrealType.Path);
				if (Enum == nullptr || Enum->GetPathName() != UnrealType.Path ||
					Enum->GetName() != UnrealType.NativeName)
				{
					return false;
				}
				OutType = EPropertyBagPropertyType::Enum;
				OutTypeObject = Enum;
				return true;
			}
			OutType = EPropertyBagPropertyType::String;
			return MetadataName == TEXT("System.Enum") || !MetadataName.IsEmpty();
		}
		if (Kind == TEXT("name") &&
			MetadataName == TEXT("Finare.Unreal.UnrealName"))
		{
			OutType = EPropertyBagPropertyType::Name;
			return true;
		}
		if (Kind == TEXT("text") &&
			MetadataName == TEXT("Finare.Unreal.UnrealText"))
		{
			OutType = EPropertyBagPropertyType::Text;
			return true;
		}
		if (Kind == TEXT("object") && UnrealType.bPresent && (UnrealType.Kind == 5 || UnrealType.Kind == 6))
		{
			UClass* Class = LoadObject<UClass>(nullptr, *UnrealType.Path);
			if (Class == nullptr || Class->GetPathName() != UnrealType.Path || Class->GetName() != UnrealType.NativeName ||
				Class->HasAnyClassFlags(CLASS_Interface) != (UnrealType.Kind == 6)) return false;
			OutType = EPropertyBagPropertyType::Object;
			// Property bags carry defaults; the generated UClass uses an FInterfaceProperty for interface state.
			OutTypeObject = UnrealType.Kind == 6 ? UObject::StaticClass() : Class;
			return true;
		}
		if (Kind == TEXT("object") &&
			MetadataName == TEXT("Finare.Unreal.UnrealObjectHandle"))
		{
			OutType = EPropertyBagPropertyType::Object;
			OutTypeObject = UObject::StaticClass();
			return true;
		}
		if (Kind == TEXT("class") &&
			MetadataName == TEXT("Finare.Unreal.UnrealClassHandle"))
		{
			OutType = EPropertyBagPropertyType::Class;
			OutTypeObject = UObject::StaticClass();
			return true;
		}
		if (Kind == TEXT("softObject") &&
			MetadataName == TEXT("Finare.Unreal.UnrealSoftObjectHandle") &&
			!UnrealType.bPresent)
		{
			OutType = EPropertyBagPropertyType::SoftObject;
			OutTypeObject = UObject::StaticClass();
			return true;
		}
		if (Kind == TEXT("softClass") &&
			MetadataName == TEXT("Finare.Unreal.UnrealSoftClassHandle") &&
			!UnrealType.bPresent)
		{
			OutType = EPropertyBagPropertyType::SoftClass;
			OutTypeObject = UObject::StaticClass();
			return true;
		}
		if (Kind == TEXT("struct") &&
			MetadataName == TEXT("Finare.Unreal.UnrealVector") &&
			UnrealType.bPresent && UnrealType.Kind == 1 &&
			UnrealType.Path == TEXT("/Script/CoreUObject.Vector") &&
			UnrealType.NativeName == TEXT("Vector"))
		{
			OutType = EPropertyBagPropertyType::Struct;
			OutTypeObject = TBaseStructure<FVector>::Get();
			return true;
		}
		if (Kind == TEXT("struct") && MetadataName == TEXT("Finare.Unreal.UnrealRotator") &&
			UnrealType.bPresent && UnrealType.Kind == 1 &&
			UnrealType.Path == TEXT("/Script/CoreUObject.Rotator") &&
			UnrealType.NativeName == TEXT("Rotator"))
		{
			OutType = EPropertyBagPropertyType::Struct;
			OutTypeObject = TBaseStructure<FRotator>::Get();
			return true;
		}
		if (Kind == TEXT("struct") && MetadataName == TEXT("Finare.Unreal.UnrealTransform") &&
			UnrealType.bPresent && UnrealType.Kind == 1 &&
			UnrealType.Path == TEXT("/Script/CoreUObject.Transform") &&
			UnrealType.NativeName == TEXT("Transform"))
		{
			OutType = EPropertyBagPropertyType::Struct;
			OutTypeObject = TBaseStructure<FTransform>::Get();
			return true;
		}
		return false;
	}

	bool ReadJsonUnrealType(
		const TSharedPtr<FJsonObject>& State,
		FStateUnrealType& OutType,
		int32 Depth)
	{
		if (Depth > 16)
		{
			return false;
		}
		OutType = {};
		const TSharedPtr<FJsonObject>* TypeObject = nullptr;
		if (!State->TryGetObjectField(TEXT("unrealType"), TypeObject) || TypeObject == nullptr)
		{
			return true;
		}

		FString Kind;
		OutType.bPresent = true;
		if (!(*TypeObject)->TryGetStringField(TEXT("kind"), Kind) ||
			!(*TypeObject)->TryGetStringField(TEXT("unrealTypePath"), OutType.Path) ||
			!(*TypeObject)->TryGetStringField(TEXT("unrealNativeName"), OutType.NativeName))
		{
			return false;
		}
		if (Kind == TEXT("array") || Kind == TEXT("set") || Kind == TEXT("map"))
		{
			const FString ExpectedNativeName = Kind == TEXT("array")
				                                   ? TEXT("TArray")
				                                   : Kind == TEXT("set")
				                                   ? TEXT("TSet")
				                                   : TEXT("TMap");
			const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Arguments = nullptr;
			if (!OutType.Path.IsEmpty() || OutType.NativeName != ExpectedNativeName ||
				!(*TypeObject)->TryGetArrayField(TEXT("fields"), Fields) ||
				Fields == nullptr || !Fields->IsEmpty() ||
				!(*TypeObject)->TryGetArrayField(TEXT("typeArguments"), Arguments) ||
				Arguments == nullptr || Arguments->Num() != (Kind == TEXT("map") ? 2 : 1))
			{
				return false;
			}
			OutType.Kind = Kind == TEXT("array") ? 2 : Kind == TEXT("set") ? 3 : 4;
			for (const TSharedPtr<FJsonValue>& ArgumentValue : *Arguments)
			{
				const TSharedPtr<FJsonObject> Argument = ArgumentValue.IsValid()
					                                         ? ArgumentValue->AsObject()
					                                         : nullptr;
				FString MetadataName;
				if (!Argument.IsValid() ||
					!Argument->TryGetStringField(TEXT("typeMetadataName"), MetadataName) ||
					MetadataName.IsEmpty())
				{
					return false;
				}
				OutType.ArgumentMetadataNames.Add(MetadataName);
				FStateUnrealType Child;
				if (Argument->HasField(TEXT("unrealType")))
				{
					const TSharedPtr<FJsonObject>* ChildObject = nullptr;
					if (!Argument->TryGetObjectField(TEXT("unrealType"), ChildObject) ||
						ChildObject == nullptr || ChildObject->IsValid() == false)
					{
						return false;
					}
					// Recurse through the same strict shape rules used by state
					// metadata. The helper expects the owner to contain the field.
					TSharedPtr<FJsonObject> ChildOwner = MakeShared<FJsonObject>();
					ChildOwner->SetObjectField(TEXT("unrealType"), *ChildObject);
					if (!ReadJsonUnrealType(ChildOwner, Child, Depth + 1) ||
						(Child.bPresent && Child.Kind >= 2 && Child.Kind <= 4))
					{
						return false;
					}
				}
				OutType.TypeArguments.Add(MoveTemp(Child));
			}
			return true;
		}
		if (Kind == TEXT("object") || Kind == TEXT("interface"))
		{
			const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
			if (!(*TypeObject)->TryGetArrayField(TEXT("fields"), Fields) || Fields == nullptr || !Fields->IsEmpty() ||
				(*TypeObject)->HasField(TEXT("typeArguments")) || !OutType.Path.StartsWith(TEXT("/Script/"))) return false;
			OutType.Kind = Kind == TEXT("object") ? 5 : 6;
			return true;
		}
		if (Kind == TEXT("enum"))
		{
			if ((*TypeObject)->HasField(TEXT("fields")))
			{
				const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
				if (!(*TypeObject)->TryGetArrayField(TEXT("fields"), Fields) ||
					Fields == nullptr || !Fields->IsEmpty())
				{
					return false;
				}
			}
			OutType.Kind = 0;
			return true;
		}
		if (Kind == TEXT("struct"))
		{
			const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
			if (!(*TypeObject)->TryGetArrayField(TEXT("fields"), Fields) || Fields == nullptr)
			{
				return false;
			}
			OutType.Kind = 1;
			for (int32 FieldIndex = 0; FieldIndex < Fields->Num(); ++FieldIndex)
			{
				const TSharedPtr<FJsonObject> Field = (*Fields)[FieldIndex].IsValid()
					                                      ? (*Fields)[FieldIndex]->AsObject()
					                                      : nullptr;
				double DeclaredIndex = -1.0;
				FString NativeName;
				FString MetadataName;
				if (!Field.IsValid() ||
					!Field->TryGetNumberField(TEXT("index"), DeclaredIndex) ||
					DeclaredIndex != static_cast<double>(FieldIndex) ||
					!Field->TryGetStringField(TEXT("nativeName"), NativeName) || NativeName.IsEmpty() ||
					!Field->TryGetStringField(TEXT("typeMetadataName"), MetadataName) || MetadataName.IsEmpty())
				{
					return false;
				}
				OutType.FieldNativeNames.Add(MoveTemp(NativeName));
				OutType.FieldMetadataNames.Add(MoveTemp(MetadataName));
				FStateUnrealType FieldType;
				if (Field->HasField(TEXT("unrealType")))
				{
					TSharedPtr<FJsonObject> FieldOwner = MakeShared<FJsonObject>();
					const TSharedPtr<FJsonObject>* Nested = nullptr;
					if (!Field->TryGetObjectField(TEXT("unrealType"), Nested) ||
						Nested == nullptr || !Nested->IsValid())
					{
						return false;
					}
					FieldOwner->SetObjectField(TEXT("unrealType"), *Nested);
					if (!ReadJsonUnrealType(FieldOwner, FieldType, Depth + 1))
					{
						return false;
					}
				}
				OutType.FieldTypes.Add(MoveTemp(FieldType));
			}
			return true;
		}
		return false;
	}

	FString InferLeafKind(
		const FString& MetadataName,
		const FStateUnrealType& UnrealType)
	{
		if (UnrealType.bPresent && (UnrealType.Kind == 5 || UnrealType.Kind == 6)) return TEXT("object");
		if (UnrealType.bPresent && UnrealType.Kind == 0)
		{
			return TEXT("enum");
		}
		if (UnrealType.bPresent && UnrealType.Kind == 1)
		{
			return TEXT("struct");
		}
		if (MetadataName == TEXT("System.Boolean"))
		{
			return TEXT("boolean");
		}
		if (MetadataName == TEXT("System.Byte") || MetadataName == TEXT("System.Int32") ||
			MetadataName == TEXT("System.Int64"))
		{
			return TEXT("integer");
		}
		if (MetadataName == TEXT("System.Single") || MetadataName == TEXT("System.Double"))
		{
			return TEXT("floatingPoint");
		}
		if (MetadataName == TEXT("System.String"))
		{
			return TEXT("string");
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealName"))
		{
			return TEXT("name");
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealText"))
		{
			return TEXT("text");
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealObjectHandle"))
		{
			return TEXT("object");
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealClassHandle"))
		{
			return TEXT("class");
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealSoftObjectHandle"))
		{
			return TEXT("softObject");
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealSoftClassHandle"))
		{
			return TEXT("softClass");
		}
		return FString();
	}

	bool IsValidCollectionLeafDescriptor(
		const FString& MetadataName,
		const FStateUnrealType& UnrealType)
	{
		if (!UnrealType.bPresent)
		{
			return MetadataName == TEXT("System.Boolean") || MetadataName == TEXT("System.Byte") ||
				MetadataName == TEXT("System.Int32") || MetadataName == TEXT("System.Int64") ||
				MetadataName == TEXT("System.Single") || MetadataName == TEXT("System.Double") ||
				MetadataName == TEXT("System.String") ||
				MetadataName == TEXT("Finare.Unreal.UnrealName") ||
				MetadataName == TEXT("Finare.Unreal.UnrealText") ||
				MetadataName == TEXT("Finare.Unreal.UnrealObjectHandle") ||
				MetadataName == TEXT("Finare.Unreal.UnrealClassHandle") ||
				MetadataName == TEXT("Finare.Unreal.UnrealSoftObjectHandle") ||
				MetadataName == TEXT("Finare.Unreal.UnrealSoftClassHandle");
		}
		if (UnrealType.Kind == 0 || UnrealType.Kind == 5 || UnrealType.Kind == 6)
		{
			return UnrealType.FieldNativeNames.IsEmpty() && UnrealType.FieldMetadataNames.IsEmpty() &&
				UnrealType.FieldTypes.IsEmpty() && UnrealType.TypeArguments.IsEmpty();
		}
		if (UnrealType.Kind != 1 || !UnrealType.TypeArguments.IsEmpty())
		{
			return false;
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealVector"))
		{
			return UnrealType.Path == TEXT("/Script/CoreUObject.Vector") &&
				UnrealType.NativeName == TEXT("Vector") &&
				UnrealType.FieldNativeNames == TArray<FString>{TEXT("X"), TEXT("Y"), TEXT("Z")} &&
				UnrealType.FieldMetadataNames == TArray<FString>{
					TEXT("System.Double"), TEXT("System.Double"), TEXT("System.Double")
				} &&
				UnrealType.FieldTypes.Num() == 3 &&
				!UnrealType.FieldTypes[0].bPresent && !UnrealType.FieldTypes[1].bPresent &&
				!UnrealType.FieldTypes[2].bPresent;
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealRotator"))
		{
			return UnrealType.Path == TEXT("/Script/CoreUObject.Rotator") &&
				UnrealType.NativeName == TEXT("Rotator") && UnrealType.FieldNativeNames.IsEmpty() &&
				UnrealType.FieldMetadataNames.IsEmpty() && UnrealType.FieldTypes.IsEmpty();
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealTransform"))
		{
			return UnrealType.Path == TEXT("/Script/CoreUObject.Transform") &&
				UnrealType.NativeName == TEXT("Transform") && UnrealType.FieldNativeNames.IsEmpty() &&
				UnrealType.FieldMetadataNames.IsEmpty() && UnrealType.FieldTypes.IsEmpty();
		}
		return false;
	}

	bool ResolveContainerPropertyType(
		const FString& TypeKind,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		FPropertyBagPropertyDesc& OutDesc)
	{
		const uint8 ExpectedKind = TypeKind == TEXT("array")
			                           ? 2
			                           : TypeKind == TEXT("set")
			                           ? 3
			                           : TypeKind == TEXT("map")
			                           ? 4
			                           : 0;
		const int32 Arity = TypeKind == TEXT("map") ? 2 : 1;
		if (ExpectedKind == 0 || !UnrealType.bPresent || UnrealType.Kind != ExpectedKind ||
			UnrealType.ArgumentMetadataNames.Num() != Arity || UnrealType.TypeArguments.Num() != Arity)
		{
			return false;
		}
		const FString Definition = TypeKind == TEXT("array")
			                           ? TEXT("System.Collections.Generic.IReadOnlyList")
			                           : TypeKind == TEXT("set")
			                           ? TEXT("System.Collections.Generic.IReadOnlySet")
			                           : TEXT("System.Collections.Generic.IReadOnlyDictionary");
		if (MetadataName != Definition + TEXT("<") +
			FString::Join(UnrealType.ArgumentMetadataNames, TEXT(", ")) + TEXT(">"))
		{
			return false;
		}

		EPropertyBagPropertyType ValueType = EPropertyBagPropertyType::None;
		const UObject* ValueObject = nullptr;
		const FString ValueKind = InferLeafKind(
			UnrealType.ArgumentMetadataNames[TypeKind == TEXT("map") ? 1 : 0],
			UnrealType.TypeArguments[TypeKind == TEXT("map") ? 1 : 0]);
		if (!IsValidCollectionLeafDescriptor(
				UnrealType.ArgumentMetadataNames[TypeKind == TEXT("map") ? 1 : 0],
				UnrealType.TypeArguments[TypeKind == TEXT("map") ? 1 : 0]) ||
			ValueKind.IsEmpty() ||
			!ResolvePropertyType(
				ValueKind,
				UnrealType.ArgumentMetadataNames[TypeKind == TEXT("map") ? 1 : 0],
				UnrealType.TypeArguments[TypeKind == TEXT("map") ? 1 : 0],
				ValueType,
				ValueObject))
		{
			return false;
		}
		if (UnrealType.TypeArguments[TypeKind == TEXT("map") ? 1 : 0].bPresent &&
			UnrealType.TypeArguments[TypeKind == TEXT("map") ? 1 : 0].Kind >= 2 && UnrealType.TypeArguments[TypeKind == TEXT("map") ? 1 : 0].Kind <= 4)
		{
			return false;
		}

		const EPropertyBagContainerType Container = TypeKind == TEXT("array")
			                                            ? EPropertyBagContainerType::Array
			                                            : TypeKind == TEXT("set")
			                                            ? EPropertyBagContainerType::Set
			                                            : EPropertyBagContainerType::Map;
		if (Container != EPropertyBagContainerType::Map)
		{
			OutDesc = FPropertyBagPropertyDesc(FName(), Container, ValueType, ValueObject);
			return true;
		}

		EPropertyBagPropertyType KeyType = EPropertyBagPropertyType::None;
		const UObject* KeyObject = nullptr;
		const FString KeyKind = InferLeafKind(
			UnrealType.ArgumentMetadataNames[0], UnrealType.TypeArguments[0]);
		if (!IsValidCollectionLeafDescriptor(
				UnrealType.ArgumentMetadataNames[0], UnrealType.TypeArguments[0]) ||
			KeyKind.IsEmpty() ||
			!ResolvePropertyType(
				KeyKind,
				UnrealType.ArgumentMetadataNames[0],
				UnrealType.TypeArguments[0],
				KeyType,
				KeyObject) ||
			UnrealType.TypeArguments[0].bPresent && UnrealType.TypeArguments[0].Kind >= 2 && UnrealType.TypeArguments[0].Kind <= 4)
		{
			return false;
		}
		OutDesc = FPropertyBagPropertyDesc(
			FName(),
			EPropertyBagContainerType::Map,
			ValueType,
			ValueObject,
			CPF_Edit,
			KeyType,
			KeyObject);
		return true;
	}

}
