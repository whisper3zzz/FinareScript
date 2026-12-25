#pragma once

#include "FinareBlueprintClassMaterializer.h"
#include "FinareSoftObjectPath.h"

#include "Dom/JsonObject.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/InheritableComponentHandler.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "Interfaces/IPluginManager.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Event.h"
#include "K2Node_CallParentFunction.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/ArchiveReplaceObjectRef.h"
#include "Serialization/ArchiveUObject.h"
#include "Serialization/StructuredArchive.h"
#include "FinareAsset.h"
#include "FinareAuthoringActivationScope.h"
#include "FinareClassBinding.h"
#include "FinareBlueprint.h"
#include "FinareActor.h"
#include "FinareClassBases.h"
#include "FinareComponent.h"
#include "FinareCoreClrHost.h"
#include "Misc/SecureHash.h"
#include "FinareDeclarationMaterializer.h"
#include "FinareClassOperationJournal.h"
#include "FinareAuthoringTransBuffer.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/EnumProperty.h"
#include "UObject/GCObject.h"
#include "UObject/ObjectKey.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectArray.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace UE::Finare::BlueprintClass::Private
{
	inline constexpr TCHAR LegacySchemaVersion[] = TEXT("unifiedscript.script-asset/v0.1");
	inline constexpr TCHAR OverrideSchemaVersion[] = TEXT("unifiedscript.script-asset/v0.2");
	inline constexpr TCHAR ClassBindingSchemaVersion[] = TEXT("unifiedscript.script-asset/v0.3");
	inline constexpr TCHAR DefaultCategory[] = TEXT("Finare");
	inline const FName ManagedStateKey(TEXT("UnifiedScript.ManagedState"));
	inline const FName StateIdKey(TEXT("UnifiedScript.StateId"));
	inline const FName TypeMetadataNameKey(TEXT("UnifiedScript.TypeMetadataName"));
	inline const FName DeclarationDefaultKey(TEXT("UnifiedScript.DeclarationDefault"));
	inline const FName ManagedFunctionKey(TEXT("UnifiedScript.ManagedFunction"));
	inline const FName FunctionIdKey(TEXT("UnifiedScript.FunctionId"));
	inline const FName ManagedFunctionNameKey(TEXT("UnifiedScript.ManagedName"));
	inline const FName BlueprintEventKey(TEXT("UnifiedScript.BlueprintEvent"));
	inline const FName BlueprintEventSuperModeKey(TEXT("UnifiedScript.SuperMode"));
	inline const FName BlueprintOverrideDeclaringTypePathKey(TEXT("UnifiedScript.BlueprintOverrideDeclaringTypePath"));
	inline const FName BlueprintOverrideFunctionNameKey(TEXT("UnifiedScript.BlueprintOverrideFunctionName"));
	inline const FName WorldContextObjectName(TEXT("WorldContextObject"));
	inline const FName CollectionSnapshotValueName(TEXT("FinareSnapshotValue"));

	namespace ClassOperationJournal = UE::Finare::ClassOperationJournal;

	struct FSnapshotObjectIdentity
	{
		FObjectKey Key;
		FString CapturedObjectPath;
		TStrongObjectPtr<UBlueprint> OwnerBlueprint;
		TStrongObjectPtr<UClass> ExpectedClass;
		bool bClassDefaultObject = false;

		void Capture(UObject* Object)
		{
			Key = FObjectKey(Object);
			CapturedObjectPath = Object != nullptr ? Object->GetPathName() : FString();
			ExpectedClass.Reset(Object != nullptr ? Object->GetClass() : nullptr);
			OwnerBlueprint.Reset();
			bClassDefaultObject = false;
			if (Object == nullptr || Object->GetClass() == nullptr)
			{
				return;
			}
			UBlueprint* GeneratedBy = Cast<UBlueprint>(Object->GetClass()->ClassGeneratedBy);
			if (GeneratedBy != nullptr && GeneratedBy->GeneratedClass == Object->GetClass())
			{
				OwnerBlueprint.Reset(GeneratedBy);
				bClassDefaultObject = Object->HasAnyFlags(RF_ClassDefaultObject);
			}
		}
	};

	struct FStateDeclaration
	{
		FGuid Id;
		FString SemanticId;
		FName Name;
		FString TypeMetadataName;
		FEdGraphPinType PinType;
		FString DefaultValue;
		FString Category;
		uint64 PropertyFlags = 0;
		FName RepNotifyFunc;
		ELifetimeCondition ReplicationCondition = COND_None;
	};

	struct FPlannedState
	{
		FStateDeclaration Declaration;
		bool bExisting = false;
		FName ExistingName;
		FString AppliedDefault;
		bool bPreserveDefaultOverride = false;
	};

	enum class EFunctionValueTypeKind : uint8
	{
		None,
		Enum,
		Struct,
		Array,
		Set,
		Map,
		Object,
		Interface,
	};

	struct FFunctionValueTypeDeclaration
	{
		EFunctionValueTypeKind Kind = EFunctionValueTypeKind::None;
		FString UnrealTypePath;
		FString UnrealNativeName;
		TArray<TArray<FName>> StructFieldPaths;
		TArray<FString> ArgumentMetadataNames;
		TArray<FFunctionValueTypeDeclaration> TypeArguments;
	};

	struct FFunctionParameterDeclaration
	{
		FGuid Id;
		FName Name;
		/** Native inherited property name; empty for ordinary managed functions. */
		FName NativeName;
		FString TypeMetadataName;
		FEdGraphPinType PinType;
		FFunctionValueTypeDeclaration ValueType;
		EFinareManagedParameterDirection Direction =
			EFinareManagedParameterDirection::Input;
	};

	struct FFunctionDeclaration
	{
		FGuid Id;
		FString SemanticId;
		FName ManagedName;
		FString ManagedNameText;
		FName InternalName;
		FString ReturnTypeMetadataName;
		FEdGraphPinType ReturnPinType;
		FFunctionValueTypeDeclaration ReturnValueType;
		bool bHasReturnValue = false;
		bool bIsStatic = false;
		bool bBlueprintEvent = false;
		bool bBlueprintOverride = false;
		FString BlueprintOverrideDeclaringTypePath;
		FString BlueprintOverrideFunctionNameText;
		FName BlueprintOverrideFunctionName;
		bool bInterfaceFunction = false;
		EFinareRpcTarget RpcTarget = EFinareRpcTarget::None;
		bool bReliable = false;
		FName RepNotifyProperty;
		TArray<FString> InterfacePaths;
		EFinareBlueprintEventSuperMode BlueprintEventSuperMode =
			EFinareBlueprintEventSuperMode::Explicit;
		TArray<FFunctionParameterDeclaration> Parameters;
	};

	struct FLifecycleDeclaration
	{
		EFinareManagedLifecycleHookKind Kind =
			EFinareManagedLifecycleHookKind::BeginPlay;
		FName ManagedName;
		FGuid Id;
	};

	struct FInputActionDeclaration
	{
		FName ManagedName;
		FGuid BindingId;
		FString ActionPath;
		EFinareManagedInputTriggerEvent TriggerEvent =
			EFinareManagedInputTriggerEvent::Triggered;
		EFinareManagedInputValueType ValueType =
			EFinareManagedInputValueType::Boolean;
		bool bConsumeInput = false;
	};

	struct FDelegateBindingDeclaration
	{
		FName ManagedName;
		FGuid BindingId;
		FString SourceTypePath;
		FString EventPath;
		EFinareManagedDelegateSource Source =
			EFinareManagedDelegateSource::Target;
		FString SourceMember;
	};

	struct FInterfaceFunctionDeclaration
	{
		FString InterfacePath;
		FName FunctionName;
		FName ManagedName;
		FGuid BindingId;
		FGuid FunctionId;
	};

	struct FPlannedFunction
	{
		FFunctionDeclaration Declaration;
		bool bExisting = false;
		bool bNeedsUpdate = false;
	};

	struct FSyncPlan
	{
		TArray<FPlannedState> States;
		TArray<FName> StaleGeneratedVariables;
		TArray<FPlannedFunction> Functions;
		TArray<FGuid> StaleGeneratedFunctionIds;
		TMap<EFinareManagedLifecycleHookKind, FFinareManagedLifecycleBinding>
		LifecycleBindings;
		TArray<FFinareManagedInputActionBinding> InputBindings;
		TArray<FFinareManagedDelegateBinding> DelegateBindings;
		TArray<FFinareManagedInterfaceFunctionBinding> InterfaceBindings;
		TArray<FString> InterfacePathsToRemove;
		TArray<FString> InterfacePathsToAdd;
		bool bLifecycleBindingsChanged = false;
		bool bGameplayBindingsChanged = false;
	};

	struct FParentChangePlan
	{
		UClass* CurrentParent = nullptr;
		UClass* RequestedParent = nullptr;
		bool bChanged = false;
	};

	struct FParentDefaultOverrideSnapshot
	{
		UObject* OldObject = nullptr;
		TStrongObjectPtr<UObject> OldObjectRoot;
		TStrongObjectPtr<UObject> OldArchetypeRoot;
		FSnapshotObjectIdentity ObjectIdentity;
		bool bFollowsArchetype = false;
		FName PropertyName;
		FInstancedPropertyBag Value;
	};

	struct FParentDefaultSnapshotReferenceGuard final : FGCObject
	{
		TArray<FParentDefaultOverrideSnapshot>& Snapshots;

		explicit FParentDefaultSnapshotReferenceGuard(
			TArray<FParentDefaultOverrideSnapshot>& InSnapshots)
			: Snapshots(InSnapshots)
		{
		}

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			for (FParentDefaultOverrideSnapshot& Snapshot : Snapshots)
			{
				Snapshot.Value.AddStructReferencedObjects(Collector);
			}
		}

		virtual FString GetReferencerName() const override
		{
			return TEXT("FinareParentDefaultSnapshots");
		}
	};

	struct FManagedStateValueSnapshot
	{
		UObject* OldObject = nullptr;
		TStrongObjectPtr<UObject> OldObjectRoot;
		TStrongObjectPtr<UObject> OldArchetypeRoot;
		FSnapshotObjectIdentity ObjectIdentity;
		bool bFollowsArchetype = false;
		bool bRestoreOnSuccess = true;
		FGuid StateId;
		FName OldPropertyName;
		FName NewPropertyName;
		FInstancedPropertyBag Value;
	};

	struct FManagedStateSnapshotReferenceGuard final : FGCObject
	{
		TArray<FManagedStateValueSnapshot>& Snapshots;

		explicit FManagedStateSnapshotReferenceGuard(
			TArray<FManagedStateValueSnapshot>& InSnapshots)
			: Snapshots(InSnapshots)
		{
		}

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			for (FManagedStateValueSnapshot& Snapshot : Snapshots)
			{
				Snapshot.Value.AddStructReferencedObjects(Collector);
			}
		}

		virtual FString GetReferencerName() const override
		{
			return TEXT("FinareManagedStateSnapshots");
		}
	};

	struct FCollectionReplacementTarget
	{
		FObjectKey Identity;
		// Reinstance can publish a worldless destination without another rooted
		// owner.  Keep each exact destination alive for this operation while the
		// stable identity chain is resolved; retired intermediates still resolve
		// through their later key edge instead of becoming a terminal value.
		TStrongObjectPtr<UObject> DestinationRoot;
		bool bExplicitNull = false;
	};

	using FCollectionReplacementMap = TMap<FObjectKey, FCollectionReplacementTarget>;

	struct FScriptComponentOwnerSnapshot
	{
		struct FEditablePropertySnapshot
		{
			FName PropertyName = NAME_None;
			bool bFollowsArchetype = false;
		};

		// These snapshots live on the stack while Blueprint compilation can run
		// GC.  TObjectPtr fields in a local TArray are not GC roots by themselves.
		TStrongObjectPtr<UBlueprint> OwnerBlueprint;
		bool bHadComponent = false;
		TStrongObjectPtr<UFinareComponent> ComponentRoot;
		TStrongObjectPtr<UClass> ComponentClass;
		TStrongObjectPtr<UFinareAsset> ScriptAsset;
		FString ScriptAssetPath;
		TArray<FGuid> ScriptStateOverrideIds;
		bool bScriptStateOverrideBaselineInitialized = false;
		TArray<FEditablePropertySnapshot> EditableProperties;
		FInstancedPropertyBag EditableValues;
	};

	struct FScriptComponentSnapshotReferenceGuard final : FGCObject
	{
		TArray<FScriptComponentOwnerSnapshot>& Snapshots;

		explicit FScriptComponentSnapshotReferenceGuard(
			TArray<FScriptComponentOwnerSnapshot>& InSnapshots)
			: Snapshots(InSnapshots)
		{
		}

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			for (FScriptComponentOwnerSnapshot& Snapshot : Snapshots)
			{
				Snapshot.EditableValues.AddStructReferencedObjects(Collector);
			}
		}

		virtual FString GetReferencerName() const override
		{
			return TEXT("FinareScriptComponentSnapshots");
		}
	};

	struct FManagedGeneratedClassSnapshot
	{
		bool bCaptured = false;
		TMap<FName, FFinareManagedFunctionBinding> ManagedFunctionBindings;
		TMap<EFinareManagedLifecycleHookKind, FFinareManagedLifecycleBinding>
		ManagedLifecycleBindings;
		TArray<FFinareManagedInputActionBinding> ManagedInputActionBindings;
		TArray<FFinareManagedDelegateBinding> ManagedDelegateBindings;
		TArray<FFinareManagedInterfaceFunctionBinding> ManagedInterfaceBindings;
		TStrongObjectPtr<UFinareAsset> ManagedScriptAsset;
		bool bHasManagedConstruction = false;
		FString ManagedConstructionProgramHash;
		FString ManagedConstructionError;
		TSet<FName> ManagedConstructionProperties;
		TMap<FName, FString> ManagedConstructionDefaults;

		void Capture(const UFinareBlueprintGeneratedClass& GeneratedClass)
		{
			bCaptured = true;
			ManagedFunctionBindings = GeneratedClass.ManagedFunctionBindings;
			ManagedLifecycleBindings = GeneratedClass.ManagedLifecycleBindings;
			ManagedInputActionBindings = GeneratedClass.ManagedInputActionBindings;
			ManagedDelegateBindings = GeneratedClass.ManagedDelegateBindings;
			ManagedInterfaceBindings = GeneratedClass.ManagedInterfaceBindings;
			ManagedScriptAsset.Reset(GeneratedClass.ManagedScriptAsset.Get());
			bHasManagedConstruction = GeneratedClass.bHasManagedConstruction;
			ManagedConstructionProgramHash = GeneratedClass.ManagedConstructionProgramHash;
			ManagedConstructionError = GeneratedClass.ManagedConstructionError;
			ManagedConstructionProperties = GeneratedClass.ManagedConstructionProperties;
			ManagedConstructionDefaults = GeneratedClass.ManagedConstructionDefaults;
		}

		bool RestoreTo(UBlueprint& Blueprint, FString& OutError) const
		{
			if (!bCaptured)
			{
				OutError.Reset();
				return true;
			}
			UFinareBlueprintGeneratedClass* GeneratedClass =
				Cast<UFinareBlueprintGeneratedClass>(Blueprint.GeneratedClass);
			if (GeneratedClass == nullptr)
			{
				OutError = FString::Printf(
					TEXT("Blueprint '%s' lost its Finare generated class while restoring the authoring transaction."),
					*Blueprint.GetPathName());
				return false;
			}
			GeneratedClass->ManagedFunctionBindings = ManagedFunctionBindings;
			GeneratedClass->ManagedLifecycleBindings = ManagedLifecycleBindings;
			GeneratedClass->ManagedInputActionBindings = ManagedInputActionBindings;
			GeneratedClass->ManagedDelegateBindings = ManagedDelegateBindings;
			GeneratedClass->ManagedInterfaceBindings = ManagedInterfaceBindings;
			GeneratedClass->ManagedScriptAsset = ManagedScriptAsset.Get();
			GeneratedClass->bHasManagedConstruction = bHasManagedConstruction;
			GeneratedClass->ManagedConstructionProgramHash = ManagedConstructionProgramHash;
			GeneratedClass->ManagedConstructionError = ManagedConstructionError;
			GeneratedClass->ManagedConstructionProperties = ManagedConstructionProperties;
			GeneratedClass->ManagedConstructionDefaults = ManagedConstructionDefaults;
			OutError.Reset();
			return true;
		}
	};

	struct FBlueprintAuthoringSnapshot
	{
		TStrongObjectPtr<UBlueprint> Blueprint;
		TStrongObjectPtr<UPackage> Package;
		bool bPackageDirty = false;
		TStrongObjectPtr<UClass> OriginalParent;
		TStrongObjectPtr<UClass> OriginalGeneratedClass;
		TStrongObjectPtr<UClass> OriginalSkeletonGeneratedClass;
		FManagedGeneratedClassSnapshot ManagedGeneratedClass;

		void Capture(UBlueprint& InBlueprint)
		{
			Blueprint.Reset(&InBlueprint);
			Package.Reset(InBlueprint.GetOutermost());
			bPackageDirty = Package.IsValid() && Package->IsDirty();
			OriginalParent.Reset(InBlueprint.ParentClass.Get());
			OriginalGeneratedClass.Reset(InBlueprint.GeneratedClass.Get());
			OriginalSkeletonGeneratedClass.Reset(InBlueprint.SkeletonGeneratedClass.Get());
			if (const UFinareBlueprintGeneratedClass* GeneratedClass =
				Cast<UFinareBlueprintGeneratedClass>(InBlueprint.GeneratedClass))
			{
				ManagedGeneratedClass.Capture(*GeneratedClass);
			}
		}

		void RestorePackageDirtyFlag() const
		{
			if (Package.IsValid())
			{
				Package->SetDirtyFlag(bPackageDirty);
			}
		}
	};

	struct FCollectionInstanceOverrideSnapshot
	{
		UObject* OldObject = nullptr;
		TStrongObjectPtr<UObject> OldObjectRoot;
		TStrongObjectPtr<UObject> OldArchetypeRoot;
		FSnapshotObjectIdentity ObjectIdentity;
		bool bFollowsArchetype = false;
		FName OldPropertyName;
		FName NewPropertyName;
		FGuid StateId;
		FInstancedPropertyBag Value;
	};

	struct FReplacementChainDiagnostics
	{
		bool bFoundReplacement = false;
		bool bSelfEdge = false;
		bool bCycle = false;
	};

	class FSnapshotObjectReferenceCollector final : public FArchiveUObject
	{
	public:
		FSnapshotObjectReferenceCollector()
		{
			ArIsObjectReferenceCollector = true;
			ArIsModifyingWeakAndStrongReferences = true;
		}

		virtual FArchive& operator<<(UObject*& Value) override
		{
			if (Value != nullptr)
			{
				ReferencedKeys.AddUnique(FObjectKey(Value));
			}
			return *this;
		}

		TArray<FObjectKey> ReferencedKeys;
	};

bool ReadJsonNumberToken(const TSharedPtr<FJsonValue>& Value, FString& OutToken);
bool IsJsonIntegerToken(const FString& Token);
bool ParseJsonInt64(const TSharedPtr<FJsonValue>& Value, int64& OutValue);
bool ParseJsonDouble(const TSharedPtr<FJsonValue>& Value, double& OutValue);
UObject* ResolveReplacedObject(
		const FObjectKey& OldObjectKey,
		const FCollectionReplacementMap& ReplacedObjects,
		bool& bFoundReplacement,
		bool* bExplicitNull = nullptr);
UObject* ResolveSnapshotObject(
		FSnapshotObjectIdentity& Identity,
		UObject* OldObjectRoot,
		const FCollectionReplacementMap& ReplacedObjects,
		bool& bFoundReplacement,
		bool* bExplicitNull = nullptr);
TMap<UObject*, UObject*> FlattenReplacedObjects(
		const FCollectionReplacementMap& ReplacedObjects);
bool ValidateSnapshotReplacementReferences(
		const FProperty* SnapshotProperty,
		void* SnapshotContainer,
		const FCollectionReplacementMap& ReplacedObjects,
		const FString& SnapshotDescription,
		FString& OutError);
bool IsManagedState(const FBPVariableDescription& Variable);
bool ArePropertiesExactlyCompatible(
		const FProperty* Left,
		const FProperty* Right);
void CopyTypedPropertyValue(
		const FProperty* DestinationProperty,
		void* DestinationContainer,
		const FProperty* SourceProperty,
		const void* SourceContainer);
bool AreTypedPropertyValuesIdentical(
		const FProperty* LeftProperty,
		const void* LeftContainer,
		const FProperty* RightProperty,
		const void* RightContainer);
bool CaptureParentDefaultOverrides(
		const UBlueprint& Blueprint,
		UClass* OriginalParent,
		UClass* RequestedParent,
		TArray<FParentDefaultOverrideSnapshot>& OutSnapshots,
		FString& OutError);
bool RestoreParentDefaultOverrides(
		TArray<FParentDefaultOverrideSnapshot>& Snapshots,
		const FCollectionReplacementMap& ReplacedObjects,
		FString& OutError);
UFinareComponent* FindManagedScriptComponent(UClass* GeneratedClass);
UFinareComponent* FindManagedScriptComponentTemplate(UBlueprint& Blueprint);
bool CopyScriptComponentConfiguration(
		const UFinareComponent& Source,
		UFinareComponent& Destination);
bool IsOrdinaryActorParent(const UClass* ParentClass);
bool EnsureOrdinaryActorScriptComponent(
		UBlueprint& Blueprint,
		UFinareAsset& ScriptAsset,
		UFinareComponent* ExistingComponent,
		FString& OutError);
bool RemoveOrdinaryActorScriptComponent(
		UBlueprint& Blueprint,
		const UFinareAsset& ScriptAsset,
		FString& OutError);
bool ValidateScriptComponentIdentity(
		const UBlueprint& Blueprint,
		UFinareComponent* Component,
		const UClass* ExpectedComponentClass,
		FString& OutError);
bool CaptureScriptComponentOwner(
		const UBlueprint& Blueprint,
		FScriptComponentOwnerSnapshot& OutSnapshot,
		FString& OutError);
bool RestoreScriptComponentOwner(
		FScriptComponentOwnerSnapshot& Snapshot,
		const FCollectionReplacementMap& ReplacedObjects,
		const bool bRollback,
		FString& OutError);
bool CaptureScriptComponentOwners(
		UBlueprint& Blueprint,
		TArray<FScriptComponentOwnerSnapshot>& OutSnapshots,
		FString& OutError);
bool PrepareParentChange(UBlueprint& Blueprint, UClass& NewParent, FString& OutError);
UClass* LoadExactParentClass(const FString& Path, FString& OutError);
bool ValidateParentFamily(
		const UFinareAsset& ScriptAsset,
		UClass& ParentClass,
		FString& OutError);
bool BuildParentChangePlan(
		UFinareAsset& ScriptAsset,
		UBlueprint& Blueprint,
		const TOptional<FFinareClassBindingDeclaration>& Binding,
		FParentChangePlan& OutPlan,
		FString& OutError);
bool ParseSemanticId(const FString& SemanticId, FGuid& OutId);
bool TryCanonicalEnumName(const UEnum* Enum, int64 Value, FString& OutName);
bool IsBlueprintEnumValue(int64 Value);
int32 FindVariableByGuid(const UBlueprint& Blueprint, const FGuid& Id);
int32 FindVariableByStateId(const UBlueprint& Blueprint, const FString& SemanticId);
bool ValidateAddedStateNameConflicts(
		const UBlueprint& Blueprint,
		TConstArrayView<FStateDeclaration> Declarations,
		FString& OutError);
bool ResolvePinType(
		const FString& TypeKind,
		const FString& MetadataName,
		FEdGraphPinType& OutType,
		const FFunctionValueTypeDeclaration* UnrealType = nullptr);
bool ResolveFunctionPinType(
		const FString& MetadataName,
		const FFunctionValueTypeDeclaration& ValueType,
		bool bAllowVoid,
		FEdGraphPinType& OutType,
		bool& bOutHasValue);
FEdGraphPinType MakeWorldContextPinType();
FName MakeManagedFunctionInternalName(const FGuid& Id);
const FName& EffectiveParameterName(const FFunctionParameterDeclaration& Parameter);
const TCHAR* ParameterDirectionName(EFinareManagedParameterDirection Direction);
bool ResolveBlueprintOverrideFunction(
		const UBlueprint& Blueprint,
		const FFunctionDeclaration& Declaration,
		UFunction*& OutFunction,
		FString& OutError,
		const UClass* ProspectiveParentClass = nullptr);
bool OverridePinTypesCompatible(
		const FEdGraphPinType& ManagedType,
		const FEdGraphPinType& NativeType);
bool NativeParameterDirection(
		const FProperty& Property,
		EFinareManagedParameterDirection& OutDirection);
bool ValidateBlueprintOverrideSignature(
		const UFunction& NativeFunction,
		FFunctionDeclaration& Declaration,
		FString& OutError);
const FKismetUserDeclaredFunctionMetadata* GetFunctionEntryMetadata(
		const UEdGraph& Graph);
bool HasManagedFunctionGraphMetadata(const UEdGraph& Graph);
const FFinareManagedFunctionBinding* FindPersistedManagedFunctionBinding(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph);
bool IsManagedFunctionGraph(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph);
bool TryReadManagedFunctionGraphId(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph,
		FGuid& OutId);
UEdGraph* FindManagedFunctionGraphById(UBlueprint& Blueprint, const FGuid& Id);
bool IsInterfaceGraph(const UBlueprint& Blueprint, const UEdGraph* Candidate);
UEdGraph* FindFunctionGraphByName(const UBlueprint& Blueprint, FName Name);
UK2Node_Event* FindUserOwnedOverrideEvent(
		const UBlueprint& Blueprint,
		FName FunctionName);
bool FunctionGraphSignatureMatches(
		const UEdGraph& Graph,
		const FFunctionDeclaration& Declaration);
bool OverrideFunctionGraphSignatureMatches(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph,
		const FFunctionDeclaration& Declaration);
bool RuntimeValueTypeBindingMatches(
		const FFinareManagedValueTypeBinding& Binding,
		const FFunctionValueTypeDeclaration& Declaration);
bool RuntimeFunctionBindingContractMatches(
		const FFinareManagedFunctionBinding& Binding,
		const FFunctionDeclaration& Declaration);
bool RuntimeFunctionBindingMatches(
		const FFinareManagedFunctionBinding& Binding,
		const FFunctionDeclaration& Declaration);
FString BlueprintOverrideRouteForDiagnostics(
		const FString& DeclaringTypePath,
		const FString& FunctionName);
FString LiveBlueprintOverrideContractError(
		const UBlueprint& Blueprint,
		const FString& Route,
		const FString& Reason);
bool ValidateLiveBlueprintOverrideContract(
		const UBlueprint& Blueprint,
		const UFinareBlueprintGeneratedClass& GeneratedClass,
		const TArray<FFunctionDeclaration>& FunctionDeclarations,
		FString& OutError);
bool FunctionGraphMatches(
		const UBlueprint& Blueprint,
		const UEdGraph& Graph,
		const FFunctionDeclaration& Declaration);
bool ValidateInterfaceFunctionSignature(
		const FFunctionDeclaration& Declaration,
		FString& OutError);
bool ReadCanonicalDefault(
		const FString& StateName,
		const FString& TypeKind,
		const FString& MetadataName,
		const FFunctionValueTypeDeclaration* UnrealType,
		const TSharedPtr<FJsonValue>& Value,
		FString& OutDefault,
		FString& OutError);
bool ReadRequiredString(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError);
bool ParseFunctionValueType(
		const TSharedPtr<FJsonObject>& Owner,
		const TCHAR* Field,
		FFunctionValueTypeDeclaration& OutType,
		FString& OutError,
		int32 Depth = 0);
bool AppendFunctionValueType(
		const TSharedPtr<FJsonObject>& Object,
		bool bTopLevel,
		TArray<FName>& Prefix,
		FFunctionValueTypeDeclaration& OutType,
		FString& OutError,
		int32 Depth);
FFinareManagedValueTypeBinding MakeRuntimeValueTypeBinding(
		const FFunctionValueTypeDeclaration& Declaration);
bool ParseGameplayBindings(
		EFinareClassKind ClassKind,
		const TArray<TSharedPtr<FJsonValue>>& Functions,
		TArray<FInputActionDeclaration>& OutInputBindings,
		TArray<FDelegateBindingDeclaration>& OutDelegateBindings,
		TArray<FInterfaceFunctionDeclaration>& OutInterfaceBindings,
		TMap<FGuid, FName>& OutInterfaceFunctionNames,
		FString& OutError);
bool ParseDeclaration(
		UFinareAsset& ScriptAsset,
		const UBlueprint& Blueprint,
		const UClass* ProspectiveParentClass,
		const FString& DeclarationJson,
		TArray<FStateDeclaration>& OutStates,
		TArray<FFunctionDeclaration>& OutFunctions,
		TArray<FLifecycleDeclaration>& OutLifecycleHooks,
		TArray<FInputActionDeclaration>& OutInputBindings,
		TArray<FDelegateBindingDeclaration>& OutDelegateBindings,
		TArray<FInterfaceFunctionDeclaration>& OutInterfaceBindings,
		TOptional<FFinareClassBindingDeclaration>& OutClassBinding,
		FString& OutError);
bool ReadSelectedClassBinding(
		UFinareAsset& ScriptAsset,
		const FString& DeclarationJson,
		TOptional<FFinareClassBindingDeclaration>& OutBinding,
		FString& OutError);
bool CanonicalCurrentDefault(
		const UBlueprint& Blueprint,
		const FBPVariableDescription& Variable,
		FString& OutValue,
		FString& OutError);
bool IsCollectionProperty(const FProperty* Property);
bool ImportSerializedPropertyValue(
		const FProperty* Property,
		const FString& Text,
		void* OutValue);
bool SerializedPropertyValueEquals(
		const FProperty* Property,
		const FString& Left,
		const FString& Right,
		FString& OutError);
bool HasMetadataValue(
		const FBPVariableDescription& Variable,
		const FName& Key,
		const FString& Value);
bool BuildPlan(
		const UBlueprint& Blueprint,
		const UClass* EffectiveParentClass,
		TConstArrayView<FStateDeclaration> Declarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError);
bool BuildFunctionPlan(
		const UBlueprint& Blueprint,
		const UClass* EffectiveParentClass,
		TConstArrayView<FFunctionDeclaration> Declarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError);
bool BuildLifecyclePlan(
		const UBlueprint& Blueprint,
		TConstArrayView<FLifecycleDeclaration> Declarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError);
bool InputBindingMatches(
		const FFinareManagedInputActionBinding& Left,
		const FFinareManagedInputActionBinding& Right);
bool DelegateBindingMatches(
		const FFinareManagedDelegateBinding& Left,
		const FFinareManagedDelegateBinding& Right);
bool InterfaceBindingMatches(
		const FFinareManagedInterfaceFunctionBinding& Left,
		const FFinareManagedInterfaceFunctionBinding& Right);
TArray<FFinareManagedInterfaceFunctionBinding> BindingsForInterface(
		const TArray<FFinareManagedInterfaceFunctionBinding>& Bindings,
		const FString& InterfacePath);
bool BuildGameplayBindingPlan(
		const UBlueprint& Blueprint,
		TConstArrayView<FInputActionDeclaration> InputDeclarations,
		TConstArrayView<FDelegateBindingDeclaration> DelegateDeclarations,
		TConstArrayView<FInterfaceFunctionDeclaration> InterfaceDeclarations,
		FSyncPlan& OutPlan,
		FFinareBlueprintClassSyncResult& OutResult,
		FString& OutError);
FName MakeTemporaryName(const UBlueprint& Blueprint, const FGuid& Id);
bool ConfigureFunctionGraph(
		UBlueprint& Blueprint,
		const FFunctionDeclaration& Declaration,
		UEdGraph*& InOutGraph,
		FString& OutError);
bool ApplyPlan(
		UBlueprint& Blueprint,
		const FSyncPlan& Plan,
		FString& OutError,
		const bool bCombinedParentChange);
FReplacementChainDiagnostics InspectReplacementChain(
		const FObjectKey& OldObjectKey,
		const FCollectionReplacementMap& ReplacedObjects);
FProperty* FindStateProperty(
		UClass* Class,
		const FGuid& StateId,
		FName FallbackName);
bool CaptureManagedStateValueSnapshots(
		const UBlueprint& Blueprint,
		const FSyncPlan& Plan,
		TArray<FManagedStateValueSnapshot>& OutSnapshots,
		FString& OutError);
bool RestoreManagedStateValueSnapshots(
		TArray<FManagedStateValueSnapshot>& Snapshots,
		const FCollectionReplacementMap& ReplacedObjects,
		const bool bRollback,
		FString& OutError);
bool IsCollectionPin(const FEdGraphPinType& PinType);
bool CaptureCollectionInstanceOverrides(
		UBlueprint& Blueprint,
		const FSyncPlan& Plan,
		TArray<FCollectionInstanceOverrideSnapshot>& OutSnapshots,
		FString& OutError);
bool RestoreCollectionInstanceOverrides(
		TArray<FCollectionInstanceOverrideSnapshot>& Snapshots,
		const FCollectionReplacementMap& ReplacedObjects,
		const bool bRollback,
		FString& OutError);
void DestroyCollectionInstanceOverrides(
		TArray<FCollectionInstanceOverrideSnapshot>& Snapshots);
FString ResolveConfiguredPath(const FString& ConfiguredPath);
bool SaveBlueprint(UBlueprint& Blueprint, FString& OutError);
bool BuildDeploymentParentCandidate(
		const UFinareAsset& ScriptAsset,
		const FString& RequiredTargetClassPath,
		FString& OutPath,
		TArray<uint8>& OutContent,
		FString& OutError,
		const TArray<FFinareExternalPublicationFile>* ExistingCandidates = nullptr);
bool SaveScriptAsset(UFinareAsset& ScriptAsset, FString& OutError);
bool ResolveExternalPublicationPath(
		const FString& InputPath,
		FString& OutPath,
		FString& OutError);
bool WriteExternalPublicationFile(
		const FFinareExternalPublicationFile& File,
		FString& OutError);

	template <typename BindingType, typename PredicateType>
	bool BindingArraysMatch(
		const TArray<BindingType>& Left,
		const TArray<BindingType>& Right,
		PredicateType&& Predicate)
	{
		if (Left.Num() != Right.Num())
		{
			return false;
		}
		for (int32 Index = 0; Index < Left.Num(); ++Index)
		{
			if (!Predicate(Left[Index], Right[Index]))
			{
				return false;
			}
		}
		return true;
	}

	class FLocalBlueprintTransaction final : public FGCObject
	{
	public:
		explicit FLocalBlueprintTransaction(UBlueprint& InBlueprint)
			: Blueprint(InBlueprint)
		{
		}

		bool Isolate(FString& OutError)
		{
			if (bIsolated)
			{
				return true;
			}
			if (GEditor == nullptr || GIsTransacting || (!IsRunningCommandlet() && GEditor->Trans == nullptr))
			{
				OutError = TEXT(
					"Cannot begin Blueprint parent transaction while another editor transaction is active.");
				return false;
			}
			LocalTransactor = TStrongObjectPtr<UTransBuffer>(
				NewObject<UFinareAuthoringTransBuffer>(GetTransientPackage()));
			if (!LocalTransactor.IsValid())
			{
				OutError = TEXT("Could not allocate a private Blueprint parent transaction buffer.");
				return false;
			}
			LocalTransactor->Initialize(64ull * 1024ull * 1024ull);
			// GEditor->Trans is a reflected property, but assigning the local
			// transactor into it removes the editor's only reflected reference to
			// this previous host.  Keep the host strongly rooted for the whole
			// swap and restoration; its current transaction is the owner of the
			// raw GUndo pointer saved below.
			PreviousTransactor.Reset(GEditor->Trans.Get());
			PreviousUndo = GUndo;
			GEditor->Trans = LocalTransactor.Get();
			GUndo = nullptr;
			bIsolated = true;
			OutError.Reset();
			return true;
		}

		bool Begin(FString& OutError, UObject* RelatedAsset = nullptr)
		{
			if (bActive)
			{
				return true;
			}
			if (!bIsolated || GEditor == nullptr || LocalTransactor == nullptr || GIsTransacting)
			{
				OutError = TEXT(
					"Cannot begin Blueprint parent transaction outside its isolated editor transaction scope.");
				return false;
			}
			const int32 BeginResult = LocalTransactor->Begin(
				TEXT("FinareBlueprintClassMaterializer"),
				FText::FromString(TEXT("Synchronize Finare Blueprint")));
			if (BeginResult != 0)
			{
				OutError = TEXT("Could not begin a private Blueprint parent transaction.");
				return false;
			}
			check(GUndo != nullptr);
			FAuthoringBlueprintTransaction* AuthoringTransaction =
				static_cast<FAuthoringBlueprintTransaction*>(GUndo);
			AuthoringTransaction->BeginExplicitAuthoringCapture();
			if (RelatedAsset != nullptr)
			{
				// The transactor ignores objects outside this explicit capture.
				// Include the Script Asset before changing its carrier requirement.
				Save(RelatedAsset);
				RelatedAssetPackage = RelatedAsset->GetOutermost();
				bRelatedAssetPackageDirty = RelatedAssetPackage.IsValid() && RelatedAssetPackage->IsDirty();
			}
			CaptureBlueprint(Blueprint);
			const UClass* OriginalGeneratedClass = Blueprint.GeneratedClass;
			if (OriginalGeneratedClass != nullptr)
			{
				for (TObjectIterator<UBlueprint> It; It; ++It)
				{
					UBlueprint* Descendant = *It;
					if (Descendant != nullptr && Descendant != &Blueprint &&
						Descendant->GeneratedClass != nullptr &&
						Descendant->GeneratedClass->IsChildOf(OriginalGeneratedClass))
					{
						CaptureBlueprint(*Descendant);
					}
				}
				AuthoringSnapshots.Sort(
					[OriginalGeneratedClass](
					const FBlueprintAuthoringSnapshot& Left,
					const FBlueprintAuthoringSnapshot& Right)
					{
						auto DepthFromRoot = [OriginalGeneratedClass](
							const FBlueprintAuthoringSnapshot& Snapshot)
						{
							int32 Depth = 0;
							for (const UClass* Current = Snapshot.OriginalGeneratedClass.Get();
							     Current != nullptr && Current != OriginalGeneratedClass;
							     Current = Current->GetSuperClass())
							{
								++Depth;
							}
							return Depth;
						};
						return DepthFromRoot(Left) < DepthFromRoot(Right);
					});
			}
			AuthoringTransaction->EndExplicitAuthoringCapture();
			bActive = true;
			OutError.Reset();
			return true;
		}

		bool Finalize(FString& OutError)
		{
			if (!bActive)
			{
				OutError.Reset();
				return true;
			}
			const int32 EndResult = LocalTransactor->End();
			if (EndResult != 1)
			{
				OutError = TEXT("Could not finalize the private Blueprint parent transaction.");
				return false;
			}
			bActive = false;
			bRollbackAvailable = true;
			OutError.Reset();
			return true;
		}

		bool Rollback(FString& OutError)
		{
			if (!bRollbackAvailable && !bActive)
			{
				OutError.Reset();
				return true;
			}
			if (!Finalize(OutError))
			{
				return false;
			}
			const bool bRestored = LocalTransactor->Undo(false);
			bRollbackAvailable = false;
			if (!bRestored)
			{
				OutError = TEXT("The private Blueprint parent transaction could not restore its captured state.");
				return false;
			}
			if (!RecompileRestoredAuthoring(OutError))
			{
				return false;
			}
			OutError.Reset();
			return true;
		}

		void DiscardRollbackAbility()
		{
			bRollbackAvailable = false;
		}

		void RestoreCapturedPackageDirtyFlags() const
		{
			for (const FBlueprintAuthoringSnapshot& Snapshot : AuthoringSnapshots)
			{
				Snapshot.RestorePackageDirtyFlag();
			}
			if (RelatedAssetPackage.IsValid())
			{
				RelatedAssetPackage->SetDirtyFlag(bRelatedAssetPackageDirty);
			}
		}

		virtual ~FLocalBlueprintTransaction() override
		{
			if (bActive)
			{
				FString Ignored;
				Rollback(Ignored);
			}
			ReleaseIsolation();
		}

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			if (LocalTransactor.IsValid())
			{
				UTransBuffer::AddReferencedObjects(LocalTransactor.Get(), Collector);
			}
			for (TObjectPtr<UObject>& Object : ReferencedObjects)
			{
				Collector.AddReferencedObject(Object);
			}
		}

		virtual FString GetReferencerName() const override
		{
			return TEXT("FLocalBlueprintTransaction");
		}

	private:
		void ReleaseIsolation()
		{
			if (!bIsolated)
			{
				return;
			}
			if (GEditor != nullptr && LocalTransactor.IsValid())
			{
				GEditor->Trans = PreviousTransactor.Get();
			}
			GUndo = PreviousUndo;
			PreviousUndo = nullptr;
			// Release only after both globals point back at the original host.
			PreviousTransactor.Reset();
			LocalTransactor.Reset();
			bIsolated = false;
			bActive = false;
			bRollbackAvailable = false;
		}

		void Save(UObject* Object)
		{
			if (Object != nullptr && GUndo != nullptr)
			{
				GUndo->SaveObject(Object);
				ReferencedObjects.AddUnique(Object);
			}
		}

		void CaptureObjectTree(UObject* Root)
		{
			if (Root == nullptr)
			{
				return;
			}
			Save(Root);
			ForEachObjectWithOuter(
				Root,
				[this](UObject* SubObject)
				{
					Save(SubObject);
				},
				EGetObjectsFlags::IncludeNestedObjects,
				RF_NoFlags,
				EInternalObjectFlags::None);
		}

		void CaptureBlueprint(UBlueprint& Candidate)
		{
			FBlueprintAuthoringSnapshot& AuthoringSnapshot = AuthoringSnapshots.AddDefaulted_GetRef();
			AuthoringSnapshot.Capture(Candidate);
			Save(&Candidate);
			if (UInheritableComponentHandler* Handler = Candidate.GetInheritableComponentHandler(false))
			{
				Save(Handler);
				TArray<UActorComponent*> Templates;
				Handler->GetAllTemplates(Templates, true);
				for (UActorComponent* Template : Templates)
				{
					CaptureObjectTree(Template);
				}
			}
			if (Candidate.GeneratedClass != nullptr)
			{
				CaptureObjectTree(Candidate.GeneratedClass->GetDefaultObject());
			}
			if (Candidate.SimpleConstructionScript != nullptr)
			{
				CaptureObjectTree(Candidate.SimpleConstructionScript);
				for (USCS_Node* Node : Candidate.SimpleConstructionScript->GetAllNodes())
				{
					if (Node != nullptr)
					{
						Save(Node);
						Save(Node->ComponentTemplate);
					}
				}
			}
			auto CaptureGraph = [this](UEdGraph* Graph)
			{
				if (Graph == nullptr)
				{
					return;
				}
				CaptureObjectTree(Graph);
				for (UEdGraphNode* Node : Graph->Nodes)
				{
					Save(Node);
				}
			};
			for (UEdGraph* Graph : Candidate.FunctionGraphs)
			{
				CaptureGraph(Graph);
			}
			for (UEdGraph* Graph : Candidate.UbergraphPages)
			{
				CaptureGraph(Graph);
			}
			for (UEdGraph* Graph : Candidate.MacroGraphs)
			{
				CaptureGraph(Graph);
			}
			for (const FBPInterfaceDescription& Interface : Candidate.ImplementedInterfaces)
			{
				for (UEdGraph* Graph : Interface.Graphs)
				{
					CaptureGraph(Graph);
				}
			}
		}

		bool RecompileRestoredAuthoring(FString& OutError)
		{
			for (const FBlueprintAuthoringSnapshot& Snapshot : AuthoringSnapshots)
			{
				UBlueprint* Candidate = Snapshot.Blueprint.Get();
				if (Candidate == nullptr ||
					Candidate->ParentClass != Snapshot.OriginalParent.Get())
				{
					OutError = Candidate != nullptr
						           ? FString::Printf(
							           TEXT(
								           "Blueprint '%s' did not restore its original parent before authoring rollback recompilation."),
							           *Candidate->GetPathName())
						           : TEXT(
							           "A Blueprint captured by the private transaction was destroyed before authoring rollback recompilation.");
					return false;
				}
			}

			for (const FBlueprintAuthoringSnapshot& Snapshot : AuthoringSnapshots)
			{
				UBlueprint* Candidate = Snapshot.Blueprint.Get();
				if (Candidate == nullptr)
				{
					OutError = TEXT(
						"A Blueprint captured by the private transaction was destroyed during authoring rollback recompilation.");
					return false;
				}

				if (UFinareBlueprintGeneratedClass* GeneratedClass =
					Cast<UFinareBlueprintGeneratedClass>(Candidate->GeneratedClass))
				{
					// Clear routes from the post-mutation generated class before
					// restoring the captured maps.  The mutated class may have
					// routes which are absent from the old snapshot.
					GeneratedClass->PrepareManagedFunctionsForRecompile();
				}
				if (!Snapshot.ManagedGeneratedClass.RestoreTo(*Candidate, OutError))
				{
					return false;
				}

				if (UBlueprintGeneratedClass* GeneratedClass =
					Cast<UBlueprintGeneratedClass>(Candidate->GeneratedClass))
				{
					if (UClass* OriginalParent = Snapshot.OriginalParent.Get())
					{
						GeneratedClass->PrepareToConformSparseClassData(
							OriginalParent->GetSparseClassDataStruct());
					}
				}

				FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Candidate);
				FKismetEditorUtilities::CompileBlueprint(
					Candidate,
					EBlueprintCompileOptions::SkipSave |
					EBlueprintCompileOptions::UseDeltaSerializationDuringReinstancing);
				if (Candidate->Status == BS_Error || Candidate->GeneratedClass == nullptr)
				{
					OutError = FString::Printf(
						TEXT(
							"Blueprint '%s' failed to recompile its restored authoring state during transaction rollback."),
						*Candidate->GetPathName());
					return false;
				}

				if (!Snapshot.ManagedGeneratedClass.RestoreTo(*Candidate, OutError))
				{
					return false;
				}
				if (UFinareBlueprintGeneratedClass* GeneratedClass =
					Cast<UFinareBlueprintGeneratedClass>(Candidate->GeneratedClass))
				{
					GeneratedClass->BindManagedFunctions();
					for (const TPair<FName, FFinareManagedFunctionBinding>& Pair :
					     GeneratedClass->ManagedFunctionBindings)
					{
						if (!GeneratedClass->IsManagedFunctionBound(Pair.Key))
						{
							OutError = FString::Printf(
								TEXT(
									"Blueprint '%s' did not restore managed function binding '%s' during transaction rollback."),
								*Candidate->GetPathName(),
								*Pair.Key.ToString());
							return false;
						}
					}
				}
				else if (Snapshot.ManagedGeneratedClass.bCaptured)
				{
					OutError = FString::Printf(
						TEXT("Blueprint '%s' lost its Finare generated class after authoring rollback recompilation."),
						*Candidate->GetPathName());
					return false;
				}

				if (Candidate->GeneratedClass->GetSuperClass() != Candidate->ParentClass)
				{
					OutError = FString::Printf(
						TEXT(
							"Blueprint '%s' did not restore its original generated superclass during transaction rollback."),
						*Candidate->GetPathName());
					return false;
				}
			}

			OutError.Reset();
			return true;
		}

		UBlueprint& Blueprint;
		TStrongObjectPtr<UTransBuffer> LocalTransactor;
		TStrongObjectPtr<UTransactor> PreviousTransactor;
		ITransaction* PreviousUndo = nullptr;
		TArray<TObjectPtr<UObject>> ReferencedObjects;
		TArray<FBlueprintAuthoringSnapshot> AuthoringSnapshots;
		TWeakObjectPtr<UPackage> RelatedAssetPackage;
		bool bRelatedAssetPackageDirty = false;
		bool bIsolated = false;
		bool bActive = false;
		bool bRollbackAvailable = false;
	};

	struct FScopedBlueprintStructuralSuppression
	{
		UBlueprint& Blueprint;
		const bool bEnabled;
		const uint8 PreviousValue;
		bool bRestored = false;

		FScopedBlueprintStructuralSuppression(
			UBlueprint& InBlueprint,
			const bool bInEnabled)
			: Blueprint(InBlueprint)
			  , bEnabled(bInEnabled)
			  , PreviousValue(InBlueprint.bSuppressStructurallyModified)
		{
			if (bEnabled)
			{
				Blueprint.bSuppressStructurallyModified = true;
			}
		}

		void Restore()
		{
			if (!bRestored)
			{
				Blueprint.bSuppressStructurallyModified = PreviousValue;
				bRestored = true;
			}
		}

		~FScopedBlueprintStructuralSuppression()
		{
			Restore();
		}
	};

	struct FCollectionSnapshotReferenceGuard final : FGCObject
	{
		TArray<FCollectionInstanceOverrideSnapshot>& Snapshots;

		explicit FCollectionSnapshotReferenceGuard(
			TArray<FCollectionInstanceOverrideSnapshot>& InSnapshots)
			: Snapshots(InSnapshots)
		{
		}

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			for (FCollectionInstanceOverrideSnapshot& Snapshot : Snapshots)
			{
				Snapshot.Value.AddStructReferencedObjects(Collector);
			}
		}

		virtual FString GetReferencerName() const override
		{
			return TEXT("FinareCollectionInstanceOverrideSnapshots");
		}
	};
}
