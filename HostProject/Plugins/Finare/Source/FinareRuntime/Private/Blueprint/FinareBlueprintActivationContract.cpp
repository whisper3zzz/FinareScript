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
	uint64 DoubleBits(double Value)
	{
		uint64 Bits = 0;
		static_assert(sizeof(Bits) == sizeof(Value));
		FMemory::Memcpy(&Bits, &Value, sizeof(Bits));
		return Bits;
	}

	double BitsDouble(uint64 Bits)
	{
		double Value = 0.0;
		static_assert(sizeof(Bits) == sizeof(Value));
		FMemory::Memcpy(&Value, &Bits, sizeof(Value));
		return Value;
	}

	bool PathStartsWith(TConstArrayView<FName> Path, TConstArrayView<FName> Prefix)
	{
		if (Path.Num() < Prefix.Num())
		{
			return false;
		}
		for (int32 Index = 0; Index < Prefix.Num(); ++Index)
		{
			if (Path[Index] != Prefix[Index])
			{
				return false;
			}
		}
		return true;
	}

	void CollectDirectStructFields(
		const FFinareManagedValueTypeBinding& Binding,
		TConstArrayView<FName> Prefix,
		TArray<FName, TInlineAllocator<32>>& OutNames)
	{
		OutNames.Reset();
		for (const FFinareManagedStructFieldPath& Field : Binding.StructFields)
		{
			if (Field.Segments.Num() == Prefix.Num() + 1 &&
				PathStartsWith(Field.Segments, Prefix))
			{
				OutNames.Add(Field.Segments.Last());
			}
		}
	}

	constexpr TCHAR BlueprintOverrideActivationSchema[] =
		TEXT("unifiedscript.blueprint-override-contract/v0.1");
	constexpr int32 BlueprintOverrideActivationMaximumBytes = 256 * 1024;
	constexpr int32 BlueprintOverrideActivationMaximumDepth = 16;

	TSharedPtr<FJsonObject> MakeActivationShape(
		const TCHAR* Kind,
		const FString& NativeName,
		const FString& TypePath)
	{
		TSharedPtr<FJsonObject> Shape = MakeShared<FJsonObject>();
		Shape->SetStringField(TEXT("kind"), Kind);
		Shape->SetStringField(TEXT("nativeName"), NativeName);
		Shape->SetStringField(TEXT("typePath"), TypePath);
		return Shape;
	}

	bool HasBindingPath(
		const FFinareManagedValueTypeBinding& Binding,
		TConstArrayView<FName> Path)
	{
		return Binding.StructFields.ContainsByPredicate(
			[&Path](const FFinareManagedStructFieldPath& Field)
			{
				return Field.Segments.Num() == Path.Num() &&
					PathStartsWith(Field.Segments, Path);
			});
	}

	bool IsNativeConstParameter(const FProperty& Property)
	{
		if (Property.HasAnyPropertyFlags(CPF_ConstParm))
		{
			return true;
		}
#if WITH_METADATA
		return Property.HasMetaData(TEXT("NativeConst"));
#else
		return false;
#endif
	}

	bool GetNativeParameterDirection(
		const FProperty& Property,
		EFinareManagedParameterDirection& OutDirection)
	{
		if (!Property.HasAnyPropertyFlags(CPF_Parm) ||
			Property.HasAnyPropertyFlags(CPF_ReturnParm))
		{
			return false;
		}
		if (IsNativeConstParameter(Property) ||
			!Property.HasAnyPropertyFlags(CPF_OutParm))
		{
			OutDirection = EFinareManagedParameterDirection::Input;
		}
		else if (Property.HasAnyPropertyFlags(CPF_ReferenceParm))
		{
			OutDirection = EFinareManagedParameterDirection::InputOutput;
		}
		else
		{
			OutDirection = EFinareManagedParameterDirection::Output;
		}
		return true;
	}

	bool BuildActivationShape(
		const FProperty& Property,
		const FFinareManagedValueTypeBinding* Binding,
		TConstArrayView<FName> Prefix,
		int32 Depth,
		TArray<TArray<FName>>* ConsumedPaths,
		TSharedPtr<FJsonObject>& OutShape,
		FString& OutError)
	{
		if (Property.ArrayDim != 1)
		{
			OutError = FString::Printf(
				TEXT("Blueprint activation property '%s' uses a fixed native array, which has no reviewed ABI shape."),
				*Property.GetName());
			return false;
		}
		if (Depth > BlueprintOverrideActivationMaximumDepth)
		{
			OutError = FString::Printf(
				TEXT("Blueprint activation shape for '%s' exceeds the %d-level nesting limit."),
				*Property.GetName(),
				BlueprintOverrideActivationMaximumDepth);
			return false;
		}
		if (Binding == nullptr)
		{
			OutError = FString::Printf(
				TEXT("Blueprint activation shape for '%s' has no persistent type binding."),
				*Property.GetName());
			return false;
		}
		if (ConsumedPaths != nullptr && !Prefix.IsEmpty() &&
			!ConsumedPaths->ContainsByPredicate(
				[&Prefix](const TArray<FName>& Existing)
				{
					return Existing.Num() == Prefix.Num() &&
						PathStartsWith(Existing, Prefix);
				}))
		{
			TArray<FName>& Consumed = ConsumedPaths->AddDefaulted_GetRef();
			Consumed.Append(Prefix.GetData(), Prefix.Num());
		}

		const FString NativeName =
			UE::Finare::PropertyValueCodec::ContainerValueNativeName(Property);
		const bool bTopLevel = Prefix.IsEmpty();
		const auto RequireEmptyBinding = [&]()
		{
			if (bTopLevel &&
				(!Binding->UnrealTypePath.IsEmpty() || !Binding->StructFields.IsEmpty()))
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation shape for '%s' has unexpected struct/type metadata."),
					*Property.GetName());
				return false;
			}
			return true;
		};

		if (const FSoftClassProperty* SoftClass = CastField<FSoftClassProperty>(&Property))
		{
			(void)SoftClass;
			if (!RequireEmptyBinding())
			{
				return false;
			}
			OutShape = MakeActivationShape(TEXT("value"), NativeName, TEXT(""));
			return true;
		}
		if (const FSoftObjectProperty* SoftObject = CastField<FSoftObjectProperty>(&Property))
		{
			(void)SoftObject;
			if (!RequireEmptyBinding())
			{
				return false;
			}
			OutShape = MakeActivationShape(TEXT("value"), NativeName, TEXT(""));
			return true;
		}

		const UEnum* Enum = nullptr;
		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(&Property))
		{
			Enum = EnumProperty->GetEnum();
		}
		else if (const FByteProperty* ByteProperty = CastField<FByteProperty>(&Property))
		{
			Enum = ByteProperty->Enum;
		}
		if (Enum != nullptr)
		{
			const FString TypePath = Enum->GetPathName();
			if (bTopLevel && Binding->UnrealTypePath != TypePath)
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation enum '%s' resolved '%s', expected '%s'."),
					*Property.GetName(),
					*TypePath,
					*Binding->UnrealTypePath);
				return false;
			}
			if (bTopLevel && !Binding->StructFields.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation enum '%s' has unexpected field paths."),
					*Property.GetName());
				return false;
			}
			OutShape = MakeActivationShape(TEXT("enum"), NativeName, TypePath);
			return true;
		}

		if (const FArrayProperty* Array = CastField<FArrayProperty>(&Property))
		{
			if (bTopLevel && !Binding->UnrealTypePath.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation array '%s' has unexpected type path '%s'."),
					*Property.GetName(),
					*Binding->UnrealTypePath);
				return false;
			}
			TArray<FName, TInlineAllocator<8>> ChildPrefix;
			ChildPrefix.Append(Prefix.GetData(), Prefix.Num());
			ChildPrefix.Add(FName(TEXT("$element")));
			if (!HasBindingPath(*Binding, ChildPrefix))
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation array '%s' is missing its $element contract."),
					*Property.GetName());
				return false;
			}
			TSharedPtr<FJsonObject> Element;
			if (!BuildActivationShape(
				*Array->Inner,
				Binding,
				ChildPrefix,
				Depth + 1,
				ConsumedPaths,
				Element,
				OutError))
			{
				return false;
			}
			OutShape = MakeActivationShape(TEXT("array"), NativeName, TEXT(""));
			OutShape->SetObjectField(TEXT("element"), Element);
			return true;
		}
		if (const FSetProperty* Set = CastField<FSetProperty>(&Property))
		{
			if (bTopLevel && !Binding->UnrealTypePath.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation set '%s' has unexpected type path '%s'."),
					*Property.GetName(),
					*Binding->UnrealTypePath);
				return false;
			}
			TArray<FName, TInlineAllocator<8>> ChildPrefix;
			ChildPrefix.Append(Prefix.GetData(), Prefix.Num());
			ChildPrefix.Add(FName(TEXT("$element")));
			if (!HasBindingPath(*Binding, ChildPrefix))
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation set '%s' is missing its $element contract."),
					*Property.GetName());
				return false;
			}
			TSharedPtr<FJsonObject> Element;
			if (!BuildActivationShape(
				*Set->ElementProp,
				Binding,
				ChildPrefix,
				Depth + 1,
				ConsumedPaths,
				Element,
				OutError))
			{
				return false;
			}
			OutShape = MakeActivationShape(TEXT("set"), NativeName, TEXT(""));
			OutShape->SetObjectField(TEXT("element"), Element);
			return true;
		}
		if (const FMapProperty* Map = CastField<FMapProperty>(&Property))
		{
			if (bTopLevel && !Binding->UnrealTypePath.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation map '%s' has unexpected type path '%s'."),
					*Property.GetName(),
					*Binding->UnrealTypePath);
				return false;
			}
			TArray<FName, TInlineAllocator<8>> KeyPrefix;
			KeyPrefix.Append(Prefix.GetData(), Prefix.Num());
			KeyPrefix.Add(FName(TEXT("$key")));
			TArray<FName, TInlineAllocator<8>> ValuePrefix;
			ValuePrefix.Append(Prefix.GetData(), Prefix.Num());
			ValuePrefix.Add(FName(TEXT("$value")));
			if (!HasBindingPath(*Binding, KeyPrefix) ||
				!HasBindingPath(*Binding, ValuePrefix))
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation map '%s' is missing its $key or $value contract."),
					*Property.GetName());
				return false;
			}
			TSharedPtr<FJsonObject> Key;
			TSharedPtr<FJsonObject> Value;
			if (!BuildActivationShape(
					*Map->KeyProp,
					Binding,
					KeyPrefix,
					Depth + 1,
					ConsumedPaths,
					Key,
					OutError) ||
				!BuildActivationShape(
					*Map->ValueProp,
					Binding,
					ValuePrefix,
					Depth + 1,
					ConsumedPaths,
					Value,
					OutError))
			{
				return false;
			}
			OutShape = MakeActivationShape(TEXT("map"), NativeName, TEXT(""));
			OutShape->SetObjectField(TEXT("key"), Key);
			OutShape->SetObjectField(TEXT("value"), Value);
			return true;
		}

		if (const FStructProperty* Struct = CastField<FStructProperty>(&Property))
		{
			if (Struct->Struct == TBaseStructure<FVector>::Get() ||
				Struct->Struct == TBaseStructure<FRotator>::Get() ||
				Struct->Struct == TBaseStructure<FTransform>::Get())
			{
				if (!RequireEmptyBinding())
				{
					return false;
				}
				OutShape = MakeActivationShape(TEXT("value"), NativeName, TEXT(""));
				return true;
			}
			const FString TypePath = Struct->Struct->GetPathName();
			if (bTopLevel && Binding->UnrealTypePath != TypePath)
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation struct '%s' resolved '%s', expected '%s'."),
					*Property.GetName(),
					*TypePath,
					*Binding->UnrealTypePath);
				return false;
			}
			TArray<FName, TInlineAllocator<32>> FieldNames;
			CollectDirectStructFields(*Binding, Prefix, FieldNames);
			if (FieldNames.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation struct '%s' has no persisted direct fields."),
					*TypePath);
				return false;
			}
			TSet<FName> SeenFields;
			TArray<TSharedPtr<FJsonValue>> Fields;
			for (int32 Index = 0; Index < FieldNames.Num(); ++Index)
			{
				const FName FieldName = FieldNames[Index];
				if (SeenFields.Contains(FieldName))
				{
					OutError = FString::Printf(
						TEXT("Blueprint activation struct '%s' repeats field '%s'."),
						*TypePath,
						*FieldName.ToString());
					return false;
				}
				SeenFields.Add(FieldName);
				const FProperty* Field = FindFProperty<FProperty>(Struct->Struct, FieldName);
				if (Field == nullptr)
				{
					OutError = FString::Printf(
						TEXT("Blueprint activation struct '%s' no longer contains field '%s'."),
						*TypePath,
						*FieldName.ToString());
					return false;
				}
				TArray<FName, TInlineAllocator<8>> ChildPrefix;
				ChildPrefix.Append(Prefix.GetData(), Prefix.Num());
				ChildPrefix.Add(FieldName);
				TSharedPtr<FJsonObject> FieldShape;
				if (!BuildActivationShape(
					*Field,
					Binding,
					ChildPrefix,
					Depth + 1,
					ConsumedPaths,
					FieldShape,
					OutError))
				{
					return false;
				}
				TSharedPtr<FJsonObject> FieldObject = MakeShared<FJsonObject>();
				FieldObject->SetStringField(TEXT("nativeName"), Field->GetName());
				FieldObject->SetObjectField(TEXT("type"), FieldShape);
				Fields.Add(MakeShared<FJsonValueObject>(FieldObject));
			}
			OutShape = MakeActivationShape(TEXT("struct"), NativeName, TypePath);
			OutShape->SetArrayField(TEXT("fields"), MoveTemp(Fields));
			return true;
		}

		if (!RequireEmptyBinding() || NativeName.IsEmpty())
		{
			if (OutError.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation property '%s' uses an unsupported native shape '%s'."),
					*Property.GetName(),
					*Property.GetClass()->GetName());
			}
			return false;
		}
		OutShape = MakeActivationShape(TEXT("value"), NativeName, TEXT(""));
		return true;
	}

	bool BuildValidatedActivationShape(
		const FProperty& Property,
		const FFinareManagedValueTypeBinding& Binding,
		TSharedPtr<FJsonObject>& OutShape,
		FString& OutError)
	{
		OutError.Reset();
		TArray<FName> Prefix;
		TArray<TArray<FName>> ConsumedPaths;
		if (!BuildActivationShape(
			Property,
			&Binding,
			Prefix,
			0,
			&ConsumedPaths,
			OutShape,
			OutError))
		{
			return false;
		}

		const auto HasPath = [](const TArray<TArray<FName>>& Paths,
		                        const TArray<FName>& Path)
		{
			return Paths.ContainsByPredicate(
				[&Path](const TArray<FName>& Candidate)
				{
					return Candidate.Num() == Path.Num() &&
						PathStartsWith(Candidate, Path);
				});
		};
		if (ConsumedPaths.Num() != Binding.StructFields.Num())
		{
			OutError = FString::Printf(
				TEXT("Blueprint activation shape for '%s' does not consume every persisted field path."),
				*Property.GetName());
			return false;
		}
		for (const FFinareManagedStructFieldPath& Field : Binding.StructFields)
		{
			if (!HasPath(ConsumedPaths, Field.Segments))
			{
				OutError = FString::Printf(
					TEXT("Blueprint activation shape for '%s' leaves persisted field path '%s' unused."),
					*Property.GetName(),
					*FString::JoinBy(Field.Segments, TEXT("."),
					                 [](const FName& Segment) { return Segment.ToString(); }));
				return false;
			}
		}

		return true;
	}

	bool BuildActivationShapeJson(
		const FProperty& Property,
		const FFinareManagedValueTypeBinding& Binding,
		FString& OutJson,
		FString& OutError)
	{
		OutJson.Reset();
		TSharedPtr<FJsonObject> Shape;
		if (!BuildValidatedActivationShape(Property, Binding, Shape, OutError))
		{
			return false;
		}

		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutJson);
		if (!FJsonSerializer::Serialize(Shape.ToSharedRef(), Writer))
		{
			OutError = FString::Printf(
				TEXT("Failed to serialize the activation shape for '%s'."),
				*Property.GetName());
			OutJson.Reset();
			return false;
		}
		const FTCHARToUTF8 Utf8(*OutJson);
		if (Utf8.Length() > BlueprintOverrideActivationMaximumBytes)
		{
			OutJson.Reset();
			OutError = FString::Printf(
				TEXT("The activation shape for '%s' exceeds the %d-byte UTF-8 limit."),
				*Property.GetName(),
				BlueprintOverrideActivationMaximumBytes);
			return false;
		}
		return true;
	}

	bool SerializeActivationContract(
		const TArray<TSharedPtr<FJsonValue>>& Routes,
		FString& OutJson,
		FString& OutError)
	{
		TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("schema"), BlueprintOverrideActivationSchema);
		Root->SetArrayField(TEXT("overrides"), Routes);
		OutJson.Reset();
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutJson);
		if (!FJsonSerializer::Serialize(Root.ToSharedRef(), Writer))
		{
			OutError = TEXT("Failed to serialize the Blueprint override activation contract.");
			return false;
		}
		const FTCHARToUTF8 Utf8(*OutJson);
		if (Utf8.Length() > BlueprintOverrideActivationMaximumBytes)
		{
			OutJson.Reset();
			OutError = FString::Printf(
				TEXT("The Blueprint override activation contract exceeds the %d-byte UTF-8 limit."),
				BlueprintOverrideActivationMaximumBytes);
			return false;
		}
		return true;
	}

}
