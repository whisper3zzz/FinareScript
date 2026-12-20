#include "FinareDeclarationMaterializer.h"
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

bool FFinareDeclarationMaterializer::MaterializeFile(
	const FString& DeclarationPath,
	const FString& RequestedAssetPath,
	const FInstancedPropertyBag& ExistingState,
	FInstancedPropertyBag& OutState,
	FString& OutAssetPath,
	FString& OutError)
{
	FString Json;
	if (!IFileManager::Get().FileExists(*DeclarationPath) ||
		!FFileHelper::LoadFileToString(Json, *DeclarationPath))
	{
		OutError = FString::Printf(
			TEXT("The Script Asset declaration does not exist or cannot be read: '%s'."),
			*DeclarationPath);
		return false;
	}
	return MaterializeJson(
		Json,
		RequestedAssetPath,
		ExistingState,
		OutState,
		OutAssetPath,
		OutError);
}

bool FFinareDeclarationMaterializer::MaterializeFileWithOverrides(
	const FString& DeclarationPath,
	const FString& RequestedAssetPath,
	const FInstancedPropertyBag& ExistingState,
	TConstArrayView<FGuid> ExistingOverrideIds,
	FInstancedPropertyBag& OutState,
	TArray<FGuid>& OutOverrideIds,
	FFinareStateMigrationReport& OutMigration,
	FString& OutAssetPath,
	FString& OutError)
{
	FString Json;
	if (!IFileManager::Get().FileExists(*DeclarationPath) ||
		!FFileHelper::LoadFileToString(Json, *DeclarationPath))
	{
		OutError = FString::Printf(
			TEXT("The Script Asset declaration does not exist or cannot be read: '%s'."),
			*DeclarationPath);
		return false;
	}
	return MaterializeJsonWithOverrides(
		Json,
		RequestedAssetPath,
		ExistingState,
		ExistingOverrideIds,
		OutState,
		OutOverrideIds,
		OutMigration,
		OutAssetPath,
		OutError);
}

bool FFinareDeclarationMaterializer::MaterializeChunkFileWithOverrides(
	const FString& ChunkPath,
	const FString& RequestedAssetPath,
	const FInstancedPropertyBag& ExistingState,
	TConstArrayView<FGuid> ExistingOverrideIds,
	FInstancedPropertyBag& OutState,
	TArray<FGuid>& OutOverrideIds,
	FFinareStateMigrationReport& OutMigration,
	FString& OutAssetPath,
	FString& OutError)
{
	using namespace UE::Finare::Declaration::Private;

	TArray<uint8> Payload;
	if (!FFinareCompiledChunk::LoadSection(
		ChunkPath,
		EFinareCompiledChunkSection::DeclarationData,
		Payload,
		OutError))
	{
		return false;
	}

	FBinaryDeclarationReader Reader(Payload);
	FString CompilationIdText;
	FString ConfigurationIdText;
	FGuid CompilationId;
	FGuid ConfigurationId;
	uint32 AssetCount = 0;
	if (!Reader.ReadHeader(OutError) ||
		!Reader.ReadString(CompilationIdText) ||
		!Reader.ReadString(ConfigurationIdText) ||
		!ParseSemanticId(CompilationIdText, CompilationId) ||
		!ParseSemanticId(ConfigurationIdText, ConfigurationId) ||
		!Reader.ReadCount(AssetCount) || AssetCount == 0)
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("Compiled declaration header or identity is invalid.");
		}
		return false;
	}

	TSet<FGuid> SeenAssetIds;
	TSet<FString> SeenAssetPaths;
	TArray<FPropertyBagPropertyDesc> Descs;
	TArray<FBinaryDefault> Defaults;
	TArray<FStateUnrealType> UnrealTypes;
	FGuid SelectedAssetId;
	FString SelectedQualifiedName;
	FString SelectedAssetPath;
	TOptional<FFinareClassBindingDeclaration> SelectedClassBinding;
	bool bSelected = false;
	for (uint32 AssetIndex = 0; AssetIndex < AssetCount; ++AssetIndex)
	{
		FString AssetIdText;
		FString QualifiedName;
		FString AssetPath;
		FGuid AssetId;
		uint32 StateCount = 0;
		if (!Reader.ReadString(AssetIdText) || !ParseSemanticId(AssetIdText, AssetId) ||
			!Reader.ReadString(QualifiedName) || QualifiedName.IsEmpty() ||
			!Reader.ReadString(AssetPath) || AssetPath.IsEmpty() ||
			SeenAssetIds.Contains(AssetId) || SeenAssetPaths.Contains(AssetPath))
		{
			OutError = TEXT("Compiled declaration contains an invalid or duplicate asset.");
			return false;
		}
		SeenAssetIds.Add(AssetId);
		SeenAssetPaths.Add(AssetPath);

		TOptional<FFinareClassBindingDeclaration> AssetClassBinding;
		if (Reader.GetMinorVersion() >= 5)
		{
			uint8 HasBinding = 0;
			if (!Reader.ReadByte(HasBinding) || HasBinding > 1)
			{
				OutError = FString::Printf(
					TEXT("Compiled declaration asset '%s' contains an invalid class binding presence flag."),
					*AssetPath);
				return false;
			}
			if (HasBinding != 0)
			{
				FFinareClassBindingDeclaration Binding;
				FString BaseClassPath;
				FString GeneratedClassPath;
				bool bHasBaseClassPath = false;
				bool bHasGeneratedClassPath = false;
				if (!Reader.ReadString(Binding.Kind) ||
					!Reader.ReadNullableString(BaseClassPath, bHasBaseClassPath) ||
					!Reader.ReadNullableString(GeneratedClassPath, bHasGeneratedClassPath))
				{
					OutError = FString::Printf(
						TEXT("Compiled declaration asset '%s' contains a truncated class binding."),
						*AssetPath);
					return false;
				}
				if (bHasBaseClassPath)
				{
					Binding.BaseClassPath = MoveTemp(BaseClassPath);
				}
				if (bHasGeneratedClassPath)
				{
					Binding.GeneratedClassPath = MoveTemp(GeneratedClassPath);
				}
				if (!Binding.Validate(OutError))
				{
					return false;
				}
				AssetClassBinding = MoveTemp(Binding);
			}
		}

		if (!Reader.ReadCount(StateCount))
		{
			OutError = FString::Printf(
				TEXT("Compiled declaration asset '%s' has an invalid state count."),
				*AssetPath);
			return false;
		}

		const bool bUseAsset =
			(RequestedAssetPath.IsEmpty() && AssetCount == 1) ||
			AssetPath == RequestedAssetPath;
		if (bUseAsset)
		{
			if (bSelected)
			{
				OutError = TEXT("Compiled declaration selects more than one asset.");
				return false;
			}
			bSelected = true;
			SelectedAssetId = AssetId;
			SelectedQualifiedName = QualifiedName;
			SelectedAssetPath = AssetPath;
			SelectedClassBinding = MoveTemp(AssetClassBinding);
			Descs.Reserve(static_cast<int32>(StateCount));
			Defaults.Reserve(static_cast<int32>(StateCount));
			UnrealTypes.Reserve(static_cast<int32>(StateCount));
		}

		TSet<FGuid> SeenStateIds;
		TSet<FName> SeenStateNames;
		for (uint32 StateIndex = 0; StateIndex < StateCount; ++StateIndex)
		{
			FString StateIdText;
			FString Name;
			FString TypeDisplayName;
			FString MetadataName;
			FGuid StateId;
			uint8 TypeKind = 0;
			FStateUnrealType UnrealType;
			FBinaryDefault Default;
			uint8 ExposureFlags = 0;
			FString Category;
			bool bHasCategory = false;
			if (!Reader.ReadString(StateIdText) || !ParseSemanticId(StateIdText, StateId) ||
				!Reader.ReadString(Name) || Name.IsEmpty() ||
				!Reader.ReadString(TypeDisplayName) || TypeDisplayName.IsEmpty() ||
				!Reader.ReadString(MetadataName) || MetadataName.IsEmpty() ||
				!Reader.ReadByte(TypeKind) ||
				(Reader.GetMinorVersion() >= 1 && !Reader.ReadUnrealType(UnrealType)) ||
				!Reader.ReadDefault(Default) ||
				!Reader.ReadByte(ExposureFlags) || (ExposureFlags & ~0x07) != 0 ||
				!Reader.ReadNullableString(Category, bHasCategory))
			{
				OutError = FString::Printf(
					TEXT("Compiled declaration asset '%s' contains an invalid state."),
					*AssetPath);
				return false;
			}

			if (TypeKind == 4 && UnrealType.bPresent && UnrealType.Kind == 0 &&
				Reader.GetMinorVersion() < 2)
			{
				OutError = FString::Printf(
					TEXT("Compiled declaration asset '%s' uses a typed enum without the required payload version."),
					*AssetPath);
				return false;
			}
			if ((TypeKind == 10 || TypeKind == 11) && Reader.GetMinorVersion() < 3)
			{
				OutError = FString::Printf(
					TEXT("Compiled declaration asset '%s' uses a soft reference without the required payload version."),
					*AssetPath);
				return false;
			}
			if ((TypeKind == 12 || TypeKind == 13 || TypeKind == 14) &&
				Reader.GetMinorVersion() < 4)
			{
				OutError = FString::Printf(
					TEXT(
						"Compiled declaration asset '%s' uses a collection state without the required payload version."),
					*AssetPath);
				return false;
			}

			if (!bUseAsset)
			{
				continue;
			}

			const FName PropertyName(Name);
			if (PropertyName.IsNone() || SeenStateIds.Contains(StateId) ||
				SeenStateNames.Contains(PropertyName))
			{
				OutError = FString::Printf(
					TEXT("Compiled declaration contains invalid or duplicate state '%s'."),
					*Name);
				return false;
			}

			EPropertyFlags Flags = CPF_Edit;
			if ((ExposureFlags & (1 << 0)) == 0)
			{
				Flags |= CPF_EditConst;
			}
			if ((ExposureFlags & (1 << 1)) != 0)
			{
				Flags |= CPF_SaveGame;
			}
			if ((ExposureFlags & (1 << 2)) != 0)
			{
				Flags |= CPF_Net;
			}
			FPropertyBagPropertyDesc Desc;
			const bool bContainer = TypeKind == 12 || TypeKind == 13 || TypeKind == 14;
			if (bContainer)
			{
				const FString ContainerKind = TypeKind == 12
					                              ? TEXT("array")
					                              : TypeKind == 13
					                              ? TEXT("set")
					                              : TEXT("map");
				if (!ResolveContainerPropertyType(
					ContainerKind, MetadataName, UnrealType, Desc))
				{
					OutError = FString::Printf(
						TEXT("Compiled declaration contains invalid collection type '%s'."),
						*Name);
					return false;
				}
				Desc.Name = PropertyName;
				Desc.PropertyFlags = Flags;
			}
			else
			{
				EPropertyBagPropertyType PropertyType = EPropertyBagPropertyType::None;
				const UObject* PropertyTypeObject = nullptr;
				if (!ResolveBinaryPropertyType(
					TypeKind,
					MetadataName,
					UnrealType,
					PropertyType,
					PropertyTypeObject))
				{
					OutError = FString::Printf(
						TEXT("Compiled declaration contains invalid or duplicate state '%s'."),
						*Name);
					return false;
				}
				Desc = FPropertyBagPropertyDesc(
					PropertyName,
					EPropertyBagContainerType::None,
					PropertyType,
					PropertyTypeObject,
					Flags);
			}
			Descs.Add(MoveTemp(Desc));
			FPropertyBagPropertyDesc& AddedDesc = Descs.Last();
			AddedDesc.ID = StateId;
#if WITH_EDITOR
			AddedDesc.SetMetaData(TEXT("DisplayName"), Name);
			AddedDesc.SetMetaData(TEXT("FinareSemanticId"), StateIdText);
			if (bHasCategory && !Category.IsEmpty())
			{
				AddedDesc.SetMetaData(TEXT("Category"), Category);
			}
#endif
			Defaults.Add(MoveTemp(Default));
			UnrealTypes.Add(MoveTemp(UnrealType));
			SeenStateIds.Add(StateId);
			SeenStateNames.Add(PropertyName);
		}
	}

	if (!Reader.IsAtEnd())
	{
		OutError = TEXT("Compiled declaration contains trailing or truncated bytes.");
		return false;
	}
	if (!bSelected)
	{
		OutError = RequestedAssetPath.IsEmpty()
			           ? TEXT("DeclarationAssetPath is required when a chunk contains multiple assets.")
			           : FString::Printf(
				           TEXT("Compiled declaration does not contain assetPath '%s'."),
				           *RequestedAssetPath);
		return false;
	}

	FInstancedPropertyBag DefaultsBag;
	if (!Descs.IsEmpty() &&
		DefaultsBag.AddProperties(Descs) != EPropertyBagAlterationResult::Success)
	{
		OutError = TEXT("Unreal could not create the compiled Script State layout.");
		return false;
	}
	for (const FPropertyBagPropertyDesc& InputDesc : Descs)
	{
		const FPropertyBagPropertyDesc* MaterializedDesc =
			DefaultsBag.FindPropertyDescByID(InputDesc.ID);
		if (MaterializedDesc == nullptr ||
			!ValidateCollectionHashability(*MaterializedDesc, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Unreal could not resolve a compiled Script State descriptor.");
			}
			return false;
		}
	}
	for (int32 Index = 0; Index < Descs.Num(); ++Index)
	{
		const FPropertyBagPropertyDesc* MaterializedDesc =
			DefaultsBag.FindPropertyDescByID(Descs[Index].ID);
		if (MaterializedDesc == nullptr)
		{
			OutError = TEXT("Unreal could not resolve a compiled Script State descriptor.");
			return false;
		}
		if (!SetBinaryDefaultValue(
			DefaultsBag,
			*MaterializedDesc,
			Defaults[Index],
			&UnrealTypes[Index],
			OutError))
		{
			return false;
		}
	}

	TSet<FGuid> RequestedOverrideIds;
	RequestedOverrideIds.Reserve(ExistingOverrideIds.Num());
	for (const FGuid& ExistingOverrideId : ExistingOverrideIds)
	{
		RequestedOverrideIds.Add(ExistingOverrideId);
	}

	TArray<FGuid> CompatibleOverrideIds;
	CompatibleOverrideIds.Reserve(RequestedOverrideIds.Num());
	for (const FPropertyBagPropertyDesc& TargetDesc : Descs)
	{
		if (!RequestedOverrideIds.Contains(TargetDesc.ID))
		{
			continue;
		}
		const FPropertyBagPropertyDesc* ExistingDesc =
			ExistingState.FindPropertyDescByID(TargetDesc.ID);
		if (ExistingDesc != nullptr && TargetDesc.CompatibleType(*ExistingDesc))
		{
			CompatibleOverrideIds.Add(TargetDesc.ID);
		}
	}

	FInstancedPropertyBag Candidate;
	if (Descs.IsEmpty())
	{
		Candidate.Reset();
	}
	else if (ExistingState.IsValid())
	{
		Candidate = ExistingState;
		Candidate.MigrateToNewBagInstanceWithOverrides(DefaultsBag, CompatibleOverrideIds);
	}
	else
	{
		Candidate = MoveTemp(DefaultsBag);
	}

	FFinareStateMigrationReport Migration;
	Migration.AssetId = SelectedAssetId;
	Migration.AssetQualifiedName = MoveTemp(SelectedQualifiedName);
	Migration.DeclaredStateCount = Descs.Num();
	Migration.PreservedOverrideCount = CompatibleOverrideIds.Num();
	Migration.DefaultedStateCount = Descs.Num() - CompatibleOverrideIds.Num();
	Migration.DroppedOverrideCount = RequestedOverrideIds.Num() -
		CompatibleOverrideIds.Num();
	Migration.ClassBinding = MoveTemp(SelectedClassBinding);
	OutState = MoveTemp(Candidate);
	OutOverrideIds = MoveTemp(CompatibleOverrideIds);
	OutMigration = Migration;
	OutAssetPath = MoveTemp(SelectedAssetPath);
	OutError.Reset();
	return true;
}

bool FFinareDeclarationMaterializer::MaterializeJson(
	const FString& DeclarationJson,
	const FString& RequestedAssetPath,
	const FInstancedPropertyBag& ExistingState,
	FInstancedPropertyBag& OutState,
	FString& OutAssetPath,
	FString& OutError)
{
	using namespace UE::Finare::Declaration::Private;

	const TArray<FGuid> LegacyOverrideIds = CollectAllPropertyIds(ExistingState);
	TArray<FGuid> MigratedOverrideIds;
	FFinareStateMigrationReport Migration;
	return MaterializeJsonWithOverrides(
		DeclarationJson,
		RequestedAssetPath,
		ExistingState,
		LegacyOverrideIds,
		OutState,
		MigratedOverrideIds,
		Migration,
		OutAssetPath,
		OutError);
}

bool FFinareDeclarationMaterializer::MaterializeJsonWithOverrides(
	const FString& DeclarationJson,
	const FString& RequestedAssetPath,
	const FInstancedPropertyBag& ExistingState,
	TConstArrayView<FGuid> ExistingOverrideIds,
	FInstancedPropertyBag& OutState,
	TArray<FGuid>& OutOverrideIds,
	FFinareStateMigrationReport& OutMigration,
	FString& OutAssetPath,
	FString& OutError)
{
	using namespace UE::Finare::Declaration::Private;

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(DeclarationJson);
	if (!FJsonSerializer::Deserialize(
		Reader, Root, FJsonSerializer::EFlags::StoreNumbersAsStrings) || !Root.IsValid())
	{
		OutError = FString::Printf(
			TEXT("Script Asset declaration JSON is invalid: %s"),
			*Reader->GetErrorMessage());
		return false;
	}

	FString ParsedSchema;
	if (!Root->TryGetStringField(TEXT("schemaVersion"), ParsedSchema) ||
		(!ParsedSchema.Equals(LegacySchemaVersion, ESearchCase::CaseSensitive) &&
			!ParsedSchema.Equals(OverrideSchemaVersion, ESearchCase::CaseSensitive) &&
			!ParsedSchema.Equals(ClassBindingSchemaVersion, ESearchCase::CaseSensitive)))
	{
		OutError = FString::Printf(
			TEXT("Unsupported Script Asset declaration schema '%s'."),
			*ParsedSchema);
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
	if (!Root->TryGetArrayField(TEXT("assets"), Assets) || Assets == nullptr || Assets->IsEmpty())
	{
		OutError = TEXT("Script Asset declaration must contain at least one asset.");
		return false;
	}
	if (!ValidateFinareClassBindingsJson(*Assets, ParsedSchema, OutError))
	{
		return false;
	}
	if (ParsedSchema.Equals(LegacySchemaVersion, ESearchCase::CaseSensitive) &&
		HasBlueprintOverrideMetadata(*Assets))
	{
		OutError = FString::Printf(
			TEXT("Script Asset declaration schema '%s' cannot contain Blueprint override metadata; use '%s'."),
			LegacySchemaVersion,
			OverrideSchemaVersion);
		return false;
	}

	TSharedPtr<FJsonObject> Asset;
	FString SelectedAssetPath;
	if (!SelectAsset(*Assets, RequestedAssetPath, Asset, SelectedAssetPath, OutError))
	{
		return false;
	}

	FString AssetIdText;
	FString AssetQualifiedName;
	FGuid AssetId;
	TOptional<FFinareClassBindingDeclaration> SelectedClassBinding;
	if (!Asset->TryGetStringField(TEXT("id"), AssetIdText) ||
		!ParseSemanticId(AssetIdText, AssetId) ||
		!Asset->TryGetStringField(TEXT("qualifiedName"), AssetQualifiedName) ||
		AssetQualifiedName.IsEmpty())
	{
		OutError = FString::Printf(
			TEXT("Declaration asset '%s' has an invalid class identity."),
			*SelectedAssetPath);
		return false;
	}
	if (!FFinareClassBindingDeclaration::ReadJson(
		Asset, SelectedClassBinding, OutError))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* States = nullptr;
	if (!Asset->TryGetArrayField(TEXT("states"), States) || States == nullptr)
	{
		OutError = FString::Printf(
			TEXT("Declaration asset '%s' must contain a states array."),
			*SelectedAssetPath);
		return false;
	}

	TArray<FPropertyBagPropertyDesc> Descs;
	TArray<TSharedPtr<FJsonValue>> Defaults;
	TArray<FStateUnrealType> UnrealTypes;
	TSet<FGuid> SeenIds;
	TSet<FName> SeenNames;
	Descs.Reserve(States->Num());
	Defaults.Reserve(States->Num());
	UnrealTypes.Reserve(States->Num());
	for (const TSharedPtr<FJsonValue>& StateValue : *States)
	{
		const TSharedPtr<FJsonObject> State = StateValue.IsValid()
			                                      ? StateValue->AsObject()
			                                      : nullptr;
		FString SemanticId;
		FString Name;
		FString TypeKind;
		FString MetadataName;
		if (!State.IsValid() ||
			!State->TryGetStringField(TEXT("id"), SemanticId) ||
			!State->TryGetStringField(TEXT("name"), Name) ||
			!State->TryGetStringField(TEXT("typeKind"), TypeKind) ||
			!State->TryGetStringField(TEXT("typeMetadataName"), MetadataName))
		{
			OutError = FString::Printf(
				TEXT("Declaration asset '%s' contains an incomplete state."),
				*SelectedAssetPath);
			return false;
		}

		FGuid Id;
		const FName PropertyName(Name);
		FStateUnrealType UnrealType;
		EPropertyBagPropertyType PropertyType = EPropertyBagPropertyType::None;
		const UObject* PropertyTypeObject = nullptr;
		if (!ParseSemanticId(SemanticId, Id))
		{
			OutError = FString::Printf(TEXT("State '%s' has invalid semantic id '%s'."), *Name, *SemanticId);
			return false;
		}
		if (Name.IsEmpty() || PropertyName.IsNone())
		{
			OutError = TEXT("Declaration state names cannot be empty.");
			return false;
		}
		if (SeenIds.Contains(Id) || SeenNames.Contains(PropertyName))
		{
			OutError = FString::Printf(TEXT("Declaration contains duplicate state '%s' or semantic id."), *Name);
			return false;
		}
		if (!ReadJsonUnrealType(State, UnrealType) ||
			(TypeKind == TEXT("array") || TypeKind == TEXT("set") || TypeKind == TEXT("map")
				 ? false
				 : !ResolvePropertyType(
					 TypeKind,
					 MetadataName,
					 UnrealType,
					 PropertyType,
					 PropertyTypeObject)))
		{
			OutError = FString::Printf(
				TEXT("State '%s' uses unsupported declaration type '%s' (%s)."),
				*Name,
				*TypeKind,
				*MetadataName);
			return false;
		}

		bool bInstanceEditable = false;
		bool bSaveGame = false;
		bool bReplicated = false;
		FString Category;
		const TSharedPtr<FJsonObject>* Exposure = nullptr;
		if (State->TryGetObjectField(TEXT("exposure"), Exposure) && Exposure != nullptr)
		{
			(*Exposure)->TryGetBoolField(TEXT("instanceEditable"), bInstanceEditable);
			(*Exposure)->TryGetBoolField(TEXT("saveGame"), bSaveGame);
			(*Exposure)->TryGetBoolField(TEXT("replicated"), bReplicated);
			(*Exposure)->TryGetStringField(TEXT("category"), Category);
		}

		EPropertyFlags Flags = CPF_Edit;
		if (!bInstanceEditable)
		{
			Flags |= CPF_EditConst;
		}
		if (bSaveGame)
		{
			Flags |= CPF_SaveGame;
		}
		if (bReplicated)
		{
			Flags |= CPF_Net;
		}

		FPropertyBagPropertyDesc Desc;
		if (TypeKind == TEXT("array") || TypeKind == TEXT("set") || TypeKind == TEXT("map"))
		{
			if (!ResolveContainerPropertyType(TypeKind, MetadataName, UnrealType, Desc))
			{
				OutError = FString::Printf(
					TEXT("State '%s' uses unsupported or nested collection metadata."), *Name);
				return false;
			}
			Desc.Name = PropertyName;
			Desc.PropertyFlags = static_cast<uint64>(Flags);
		}
		else
		{
			Desc = FPropertyBagPropertyDesc(
				PropertyName,
				EPropertyBagContainerType::None,
				PropertyType,
				PropertyTypeObject,
				Flags);
		}
		Descs.Add(MoveTemp(Desc));
		FPropertyBagPropertyDesc& AddedDesc = Descs.Last();
		AddedDesc.ID = Id;
#if WITH_EDITOR
		AddedDesc.SetMetaData(TEXT("DisplayName"), Name);
		AddedDesc.SetMetaData(TEXT("FinareSemanticId"), SemanticId);
		if (!Category.IsEmpty())
		{
			AddedDesc.SetMetaData(TEXT("Category"), Category);
		}
#endif
		Defaults.Add(State->TryGetField(TEXT("defaultValue")));
		UnrealTypes.Add(MoveTemp(UnrealType));
		SeenIds.Add(Id);
		SeenNames.Add(PropertyName);
	}

	FInstancedPropertyBag DefaultsBag;
	if (!Descs.IsEmpty() &&
		DefaultsBag.AddProperties(Descs) != EPropertyBagAlterationResult::Success)
	{
		OutError = TEXT("Unreal could not create the declared Script State layout.");
		return false;
	}
	for (const FPropertyBagPropertyDesc& InputDesc : Descs)
	{
		const FPropertyBagPropertyDesc* MaterializedDesc =
			DefaultsBag.FindPropertyDescByID(InputDesc.ID);
		if (MaterializedDesc == nullptr ||
			!ValidateCollectionHashability(*MaterializedDesc, OutError))
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Unreal could not resolve a declared Script State descriptor.");
			}
			return false;
		}
	}
	for (int32 Index = 0; Index < Descs.Num(); ++Index)
	{
		const FPropertyBagPropertyDesc* MaterializedDesc =
			DefaultsBag.FindPropertyDescByID(Descs[Index].ID);
		if (MaterializedDesc == nullptr)
		{
			OutError = TEXT("Unreal could not resolve a declared Script State descriptor.");
			return false;
		}
		if (!SetDefaultValue(
			DefaultsBag,
			*MaterializedDesc,
			Defaults[Index],
			&UnrealTypes[Index],
			OutError))
		{
			return false;
		}
	}

	TSet<FGuid> RequestedOverrideIds;
	RequestedOverrideIds.Reserve(ExistingOverrideIds.Num());
	for (const FGuid& ExistingOverrideId : ExistingOverrideIds)
	{
		RequestedOverrideIds.Add(ExistingOverrideId);
	}

	TArray<FGuid> CompatibleOverrideIds;
	CompatibleOverrideIds.Reserve(RequestedOverrideIds.Num());
	for (const FPropertyBagPropertyDesc& TargetDesc : Descs)
	{
		if (!RequestedOverrideIds.Contains(TargetDesc.ID))
		{
			continue;
		}

		const FPropertyBagPropertyDesc* ExistingDesc =
			ExistingState.FindPropertyDescByID(TargetDesc.ID);
		if (ExistingDesc != nullptr && TargetDesc.CompatibleType(*ExistingDesc))
		{
			CompatibleOverrideIds.Add(TargetDesc.ID);
		}
	}

	FInstancedPropertyBag Candidate;
	if (Descs.IsEmpty())
	{
		Candidate.Reset();
	}
	else if (ExistingState.IsValid())
	{
		Candidate = ExistingState;
		Candidate.MigrateToNewBagInstanceWithOverrides(
			DefaultsBag,
			CompatibleOverrideIds);
	}
	else
	{
		Candidate = MoveTemp(DefaultsBag);
	}

	FFinareStateMigrationReport Migration;
	Migration.AssetId = AssetId;
	Migration.AssetQualifiedName = MoveTemp(AssetQualifiedName);
	Migration.DeclaredStateCount = Descs.Num();
	Migration.PreservedOverrideCount = CompatibleOverrideIds.Num();
	Migration.DefaultedStateCount = Descs.Num() - CompatibleOverrideIds.Num();
	Migration.DroppedOverrideCount = RequestedOverrideIds.Num() -
		CompatibleOverrideIds.Num();
	Migration.ClassBinding = MoveTemp(SelectedClassBinding);

	OutState = MoveTemp(Candidate);
	OutOverrideIds = MoveTemp(CompatibleOverrideIds);
	OutMigration = Migration;
	OutAssetPath = MoveTemp(SelectedAssetPath);
	OutError.Reset();
	return true;
}
