#pragma once

#include "FinareDeclarationMaterializer.h"
#include "Dom/JsonObject.h"
#include "Math/Quat.h"
#include "Math/Rotator.h"
#include "Math/Transform.h"
#include "Math/Vector.h"

namespace UE::Finare::Declaration::Private
{
	inline constexpr TCHAR LegacySchemaVersion[] = TEXT("unifiedscript.script-asset/v0.1");
	inline constexpr TCHAR OverrideSchemaVersion[] = TEXT("unifiedscript.script-asset/v0.2");
	inline constexpr TCHAR ClassBindingSchemaVersion[] = TEXT("unifiedscript.script-asset/v0.3");

	struct FStateUnrealType
	{
		bool bPresent = false;
		uint8 Kind = 0;
		FString Path;
		FString NativeName;
		TArray<FString> FieldNativeNames;
		TArray<FString> FieldMetadataNames;
		TArray<FStateUnrealType> FieldTypes;
		TArray<FString> ArgumentMetadataNames;
		TArray<FStateUnrealType> TypeArguments;
	};

	struct FScopedPropertyValue
	{
		explicit FScopedPropertyValue(FProperty* InProperty)
			: Property(InProperty)
		{
			if (Property != nullptr)
			{
				Value = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
				Property->InitializeValue(Value);
			}
		}

		~FScopedPropertyValue()
		{
			if (Property != nullptr && Value != nullptr)
			{
				Property->DestroyValue(Value);
				FMemory::Free(Value);
			}
		}

		FProperty* Property = nullptr;
		void* Value = nullptr;
	};

	enum class EBinaryDefaultKind : uint8
	{
		Null = 0,
		Boolean = 1,
		SignedInteger = 2,
		UnsignedInteger = 3,
		FloatingPoint = 4,
		String = 5,
		Enum = 6,
		Name = 7,
		Text = 8,
		Vector = 9,
		Rotator = 10,
		Transform = 11,
		SoftObject = 12,
		SoftClass = 13,
		Array = 14,
		Set = 15,
		Map = 16,
	};

	struct FBinaryDefault
	{
		EBinaryDefaultKind Kind = EBinaryDefaultKind::Null;
		bool bBoolean = false;
		int64 SignedInteger = 0;
		uint64 UnsignedInteger = 0;
		double FloatingPoint = 0.0;
		FString Text;
		FVector Vector = FVector::ZeroVector;
		FRotator Rotator = FRotator::ZeroRotator;
		FTransform Transform = FTransform::Identity;
		TArray<FBinaryDefault> Children;
	};

	class FBinaryDeclarationReader
	{
	public:
		explicit FBinaryDeclarationReader(TConstArrayView<uint8> InData)
			: Data(InData)
		{
		}

		bool ReadHeader(FString& OutError)
		{
			constexpr uint8 Magic[8] = {'U', 'S', 'R', 'D', 'E', 'C', 0, 0};
			if (Data.Num() < 16 || FMemory::Memcmp(Data.GetData(), Magic, sizeof(Magic)) != 0)
			{
				OutError = TEXT("Compiled declaration payload magic is invalid.");
				return false;
			}
			Offset = 8;
			uint16 Major = 0;
			uint16 Minor = 0;
			uint32 Reserved = 0;
			if (!ReadUInt16(Major) || !ReadUInt16(Minor) || !ReadUInt32(Reserved) ||
				Major != 1 || Minor > 6 || Reserved != 0)
			{
				OutError = TEXT("Compiled declaration payload is not canonical v1.0.");
				return false;
			}
			MinorVersion = Minor;
			return true;
		}

		uint16 GetMinorVersion() const { return MinorVersion; }

		bool ReadByte(uint8& OutValue)
		{
			if (!Require(1))
			{
				return false;
			}
			OutValue = Data[Offset++];
			return true;
		}

		bool ReadUInt16(uint16& OutValue)
		{
			if (!Require(2))
			{
				return false;
			}
			OutValue = static_cast<uint16>(Data[Offset]) |
				static_cast<uint16>(Data[Offset + 1]) << 8;
			Offset += 2;
			return true;
		}

		bool ReadUInt32(uint32& OutValue)
		{
			if (!Require(4))
			{
				return false;
			}
			OutValue = static_cast<uint32>(Data[Offset]) |
				static_cast<uint32>(Data[Offset + 1]) << 8 |
				static_cast<uint32>(Data[Offset + 2]) << 16 |
				static_cast<uint32>(Data[Offset + 3]) << 24;
			Offset += 4;
			return true;
		}

		bool ReadUInt64(uint64& OutValue)
		{
			uint32 Low = 0;
			uint32 High = 0;
			if (!ReadUInt32(Low) || !ReadUInt32(High))
			{
				return false;
			}
			OutValue = static_cast<uint64>(Low) | static_cast<uint64>(High) << 32;
			return true;
		}

		bool ReadString(FString& OutValue)
		{
			uint32 Length = 0;
			if (!ReadUInt32(Length) || Length > 16 * 1024 * 1024 ||
				Length > static_cast<uint32>(MAX_int32) ||
				!Require(static_cast<int32>(Length)))
			{
				return false;
			}
			const FUTF8ToTCHAR Converted(
				reinterpret_cast<const ANSICHAR*>(Data.GetData() + Offset),
				static_cast<int32>(Length));
			OutValue = FString(Converted.Length(), Converted.Get());
			Offset += static_cast<int32>(Length);
			return true;
		}

		bool ReadNullableString(FString& OutValue, bool& bOutHasValue)
		{
			uint8 HasValue = 0;
			if (!ReadByte(HasValue) || HasValue > 1)
			{
				return false;
			}
			bOutHasValue = HasValue != 0;
			if (!bOutHasValue)
			{
				OutValue.Reset();
				return true;
			}
			return ReadString(OutValue);
		}

		bool ReadCount(uint32& OutCount)
		{
			return ReadUInt32(OutCount) && OutCount <= 1'000'000;
		}

		bool ReadDefault(FBinaryDefault& OutDefault, int32 Depth = 0)
		{
			if (Depth > 16)
			{
				return false;
			}
			uint8 Kind = 0;
			if (!ReadByte(Kind) || Kind > static_cast<uint8>(EBinaryDefaultKind::Map) ||
				Kind >= static_cast<uint8>(EBinaryDefaultKind::Rotator) &&
				Kind < static_cast<uint8>(EBinaryDefaultKind::SoftObject) && MinorVersion < 2 ||
				Kind >= static_cast<uint8>(EBinaryDefaultKind::SoftObject) &&
				Kind < static_cast<uint8>(EBinaryDefaultKind::Array) && MinorVersion < 3 ||
				Kind >= static_cast<uint8>(EBinaryDefaultKind::Array) && MinorVersion < 4)
			{
				return false;
			}
			OutDefault.Kind = static_cast<EBinaryDefaultKind>(Kind);
			switch (OutDefault.Kind)
			{
			case EBinaryDefaultKind::Null:
				return true;
			case EBinaryDefaultKind::Boolean:
				{
					uint8 Value = 0;
					if (!ReadByte(Value) || Value > 1)
					{
						return false;
					}
					OutDefault.bBoolean = Value != 0;
					return true;
				}
			case EBinaryDefaultKind::SignedInteger:
				{
					uint64 Bits = 0;
					if (!ReadUInt64(Bits))
					{
						return false;
					}
					OutDefault.SignedInteger = static_cast<int64>(Bits);
					return true;
				}
			case EBinaryDefaultKind::UnsignedInteger:
				return ReadUInt64(OutDefault.UnsignedInteger);
			case EBinaryDefaultKind::FloatingPoint:
				{
					uint64 Bits = 0;
					if (!ReadUInt64(Bits))
					{
						return false;
					}
					FMemory::Memcpy(&OutDefault.FloatingPoint, &Bits, sizeof(double));
					return FMath::IsFinite(OutDefault.FloatingPoint);
				}
			case EBinaryDefaultKind::String:
			case EBinaryDefaultKind::Enum:
			case EBinaryDefaultKind::Name:
			case EBinaryDefaultKind::Text:
			case EBinaryDefaultKind::SoftObject:
			case EBinaryDefaultKind::SoftClass:
				return ReadString(OutDefault.Text);
			case EBinaryDefaultKind::Array:
			case EBinaryDefaultKind::Set:
			case EBinaryDefaultKind::Map:
				{
					uint32 Count = 0;
					if (!ReadCount(Count) || Count > 1'000'000)
					{
						return false;
					}
					OutDefault.Children.SetNum(static_cast<int32>(Count));
					for (FBinaryDefault& Child : OutDefault.Children)
					{
						if (!ReadDefault(Child, Depth + 1))
						{
							return false;
						}
					}
					return true;
				}
			case EBinaryDefaultKind::Vector:
				{
					double Components[3] = {};
					for (double& Component : Components)
					{
						uint64 Bits = 0;
						if (!ReadUInt64(Bits))
						{
							return false;
						}
						FMemory::Memcpy(&Component, &Bits, sizeof(double));
						if (!FMath::IsFinite(Component))
						{
							return false;
						}
					}
					OutDefault.Vector = FVector(Components[0], Components[1], Components[2]);
					return true;
				}
			case EBinaryDefaultKind::Rotator:
				{
					double Components[3] = {};
					for (double& Component : Components)
					{
						uint64 Bits = 0;
						if (!ReadUInt64(Bits))
						{
							return false;
						}
						FMemory::Memcpy(&Component, &Bits, sizeof(double));
						if (!FMath::IsFinite(Component))
						{
							return false;
						}
					}
					OutDefault.Rotator = FRotator(Components[0], Components[1], Components[2]);
					return true;
				}
			case EBinaryDefaultKind::Transform:
				{
					double Components[10] = {};
					for (double& Component : Components)
					{
						uint64 Bits = 0;
						if (!ReadUInt64(Bits))
						{
							return false;
						}
						FMemory::Memcpy(&Component, &Bits, sizeof(double));
						if (!FMath::IsFinite(Component))
						{
							return false;
						}
					}
					const double LengthSquared = Components[0] * Components[0] +
						Components[1] * Components[1] + Components[2] * Components[2] +
						Components[3] * Components[3];
					if (!FMath::IsNearlyEqual(LengthSquared, 1.0, 1e-6))
					{
						return false;
					}
					OutDefault.Transform = FTransform(
						FQuat(Components[0], Components[1], Components[2], Components[3]),
						FVector(Components[4], Components[5], Components[6]),
						FVector(Components[7], Components[8], Components[9]));
					return true;
				}
			default:
				return false;
			}
		}

		bool ReadUnrealType(FStateUnrealType& OutType, int32 Depth = 0)
		{
			if (Depth > 16)
			{
				return false;
			}
			uint8 HasType = 0;
			if (!ReadByte(HasType) || HasType > 1)
			{
				return false;
			}
			OutType = {};
			if (HasType == 0)
			{
				return true;
			}

			OutType.bPresent = true;
			uint32 FieldCount = 0;
			if (!ReadByte(OutType.Kind) || OutType.Kind > 6 || (OutType.Kind >= 5 && MinorVersion < 6) ||
				!ReadString(OutType.Path) ||
				!ReadString(OutType.NativeName) || OutType.NativeName.IsEmpty() ||
				!ReadCount(FieldCount))
			{
				return false;
			}
			if ((OutType.Kind < 2 || OutType.Kind >= 5) && OutType.Path.IsEmpty())
			{
				return false;
			}
			for (uint32 FieldIndex = 0; FieldIndex < FieldCount; ++FieldIndex)
			{
				uint32 DeclaredIndex = 0;
				FString NativeName;
				FString MetadataName;
				FStateUnrealType NestedType;
				if (!ReadUInt32(DeclaredIndex) || DeclaredIndex != FieldIndex ||
					!ReadString(NativeName) || NativeName.IsEmpty() ||
					!ReadString(MetadataName) || MetadataName.IsEmpty() ||
					!ReadUnrealType(NestedType, Depth + 1))
				{
					return false;
				}
				OutType.FieldNativeNames.Add(MoveTemp(NativeName));
				OutType.FieldMetadataNames.Add(MoveTemp(MetadataName));
				OutType.FieldTypes.Add(MoveTemp(NestedType));
			}
			if (OutType.Kind == 2 || OutType.Kind == 3 || OutType.Kind == 4)
			{
				const int32 ExpectedCount = OutType.Kind == 4 ? 2 : 1;
				uint32 ArgumentCount = 0;
				if (!ReadCount(ArgumentCount) || ArgumentCount != ExpectedCount)
				{
					return false;
				}
				for (uint32 ArgumentIndex = 0; ArgumentIndex < ArgumentCount; ++ArgumentIndex)
				{
					FString MetadataName;
					FStateUnrealType ArgumentType;
					if (!ReadString(MetadataName) || MetadataName.IsEmpty() ||
						!ReadUnrealType(ArgumentType, Depth + 1))
					{
						return false;
					}
					if (ArgumentType.bPresent && ArgumentType.Kind >= 2 && ArgumentType.Kind <= 4)
					{
						return false;
					}
					OutType.ArgumentMetadataNames.Add(MoveTemp(MetadataName));
					OutType.TypeArguments.Add(MoveTemp(ArgumentType));
				}
				return FieldCount == 0;
			}
			return OutType.Kind == 1 || ((OutType.Kind == 0 || OutType.Kind == 5 || OutType.Kind == 6) && FieldCount == 0);
		}

		bool IsAtEnd() const { return Offset == Data.Num(); }

	private:
		bool Require(int32 Length) const
		{
			return Length >= 0 && Offset >= 0 && Offset <= Data.Num() &&
				Length <= Data.Num() - Offset;
		}

		TConstArrayView<uint8> Data;
		int32 Offset = 0;
		uint16 MinorVersion = 0;
	};

	// FinareDeclarationTypes.cpp
	bool IsJsonIntegerToken(const FString& Token);
	bool ParseJsonInt64(const TSharedPtr<FJsonValue>& Value, int64& OutValue);
	bool ParseJsonDouble(const TSharedPtr<FJsonValue>& Value, double& OutValue);
	bool ParseSemanticId(const FString& SemanticId, FGuid& OutId);
	bool HasBlueprintOverrideMetadata(const TArray<TSharedPtr<FJsonValue>>& Assets);
	bool IsLegalEnumValue(const UEnum* Enum, int64 Value);
	bool IsLegalPropertyBagEnumValue(const UEnum* Enum, int64 Value);
	bool ResolvePropertyType(
		const FString& Kind,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		EPropertyBagPropertyType& OutType,
		const UObject*& OutTypeObject);
	bool ReadJsonUnrealType(
		const TSharedPtr<FJsonObject>& State,
		FStateUnrealType& OutType,
		int32 Depth = 0);
	FString InferLeafKind(
		const FString& MetadataName,
		const FStateUnrealType& UnrealType);
	bool IsValidCollectionLeafDescriptor(
		const FString& MetadataName,
		const FStateUnrealType& UnrealType);
	bool ResolveContainerPropertyType(
		const FString& TypeKind,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		FPropertyBagPropertyDesc& OutDesc);

	// FinareDeclarationJsonDefaults.cpp
	bool SetPropertyFromJson(
		FProperty* Property,
		EPropertyBagPropertyType ExpectedType,
		const UObject* TypeObject,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		const TSharedPtr<FJsonValue>& Value,
		void* Destination,
		FString& OutError);
	bool ValidateCollectionHashability(
		const FPropertyBagPropertyDesc& Desc,
		FString& OutError);
	bool SetDefaultValue(
		FInstancedPropertyBag& Bag,
		const FPropertyBagPropertyDesc& Desc,
		const TSharedPtr<FJsonValue>& DefaultValue,
		const FStateUnrealType* UnrealType,
		FString& OutError);
	bool SelectAsset(
		const TArray<TSharedPtr<FJsonValue>>& Assets,
		const FString& RequestedAssetPath,
		TSharedPtr<FJsonObject>& OutAsset,
		FString& OutAssetPath,
		FString& OutError);
	TArray<FGuid> CollectAllPropertyIds(const FInstancedPropertyBag& Bag);

	// FinareDeclarationBinaryDefaults.cpp
	bool ResolveBinaryPropertyType(
		uint8 TypeKind,
		const FString& MetadataName,
		const FStateUnrealType& UnrealType,
		EPropertyBagPropertyType& OutType,
		const UObject*& OutTypeObject);
	bool SetBinaryDefaultValue(
		FInstancedPropertyBag& Bag,
		const FPropertyBagPropertyDesc& Desc,
		const FBinaryDefault& Default,
		const FStateUnrealType* UnrealType,
		FString& OutError);
}
