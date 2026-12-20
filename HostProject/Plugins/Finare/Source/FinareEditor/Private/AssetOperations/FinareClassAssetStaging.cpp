#include "AssetOperations/FinareClassAssetOperationsInternal.h"

namespace UE::Finare::ClassAssetOperations::Private
{
	UFinareAsset* GetBlueprintScriptAsset(UBlueprint* Blueprint)
	{
		if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
		{
			return nullptr;
		}
		if (const UFinareBlueprint* UnifiedBlueprint =
				Cast<UFinareBlueprint>(Blueprint);
			UnifiedBlueprint != nullptr && UnifiedBlueprint->ScriptAsset != nullptr)
		{
			return UnifiedBlueprint->ScriptAsset.Get();
		}
		if (const AFinareActor* Defaults = Cast<AFinareActor>(
			Blueprint->GeneratedClass->GetDefaultObject()))
		{
			return Defaults->ScriptComponent != nullptr
				       ? Defaults->ScriptComponent->ScriptAsset.Get()
				       : nullptr;
		}
		if (const UFinareComponent* Defaults = Cast<UFinareComponent>(
			Blueprint->GeneratedClass->GetDefaultObject()))
		{
			return Defaults->ScriptAsset.Get();
		}
		return nullptr;
	}
	bool SetBlueprintScriptAsset(
		UBlueprint* Blueprint,
		UFinareAsset* ScriptAsset,
		FString& OutError)
	{
		if (Blueprint == nullptr || Blueprint->GeneratedClass == nullptr)
		{
			OutError = TEXT("The generated Blueprint proxy is unavailable.");
			return false;
		}
		UFinareBlueprint* UnifiedBlueprint = Cast<UFinareBlueprint>(Blueprint);
		if (UnifiedBlueprint == nullptr)
		{
			OutError = TEXT("The generated proxy is not a product-owned Finare Blueprint.");
			return false;
		}
		UnifiedBlueprint->Modify();
		UnifiedBlueprint->ScriptAsset = ScriptAsset;
		if (AFinareActor* Defaults = Cast<AFinareActor>(
			Blueprint->GeneratedClass->GetDefaultObject()))
		{
			if (Defaults->ScriptComponent == nullptr)
			{
				OutError = TEXT("The generated Actor proxy has no Script Component.");
				return false;
			}
			Defaults->ScriptComponent->Modify();
			Defaults->ScriptComponent->ScriptAsset = ScriptAsset;
			return true;
		}
		if (UFinareComponent* Defaults = Cast<UFinareComponent>(
			Blueprint->GeneratedClass->GetDefaultObject()))
		{
			Defaults->Modify();
			Defaults->ScriptAsset = ScriptAsset;
			return true;
		}
		OutError.Reset();
		return true;
	}
	bool BuildContext(
		UFinareAsset* ScriptAsset,
		FClassOperationContext& OutContext,
		FString& OutError)
	{
		if (!IsValid(ScriptAsset) || !ScriptAsset->ScriptClassId.IsValid() ||
			ScriptAsset->ScriptClassKind == EFinareClassKind::None)
		{
			OutError = TEXT("The selected Script Asset is not a persistent Script Class.");
			return false;
		}

		UClass* GeneratedClass = ScriptAsset->GeneratedClassPath.TryLoadClass<UObject>();
		UBlueprint* Blueprint = GeneratedClass != nullptr
			                        ? Cast<UBlueprint>(GeneratedClass->ClassGeneratedBy)
			                        : nullptr;
		if (Blueprint == nullptr || GetBlueprintScriptAsset(Blueprint) != ScriptAsset)
		{
			OutError = TEXT("The selected Script Asset is not owned by its exact generated Blueprint proxy.");
			return false;
		}

		FString ManagedNamespace;
		FString OldTypeName;
		if (!ScriptAsset->ScriptTypeName.Split(
				TEXT("."),
				&ManagedNamespace,
				&OldTypeName,
				ESearchCase::CaseSensitive,
				ESearchDir::FromEnd) ||
			!IsManagedIdentifier(OldTypeName))
		{
			OutError = FString::Printf(
				TEXT("Managed type identity '%s' is invalid."),
				*ScriptAsset->ScriptTypeName);
			return false;
		}

		FClassOperationContext Context;
		Context.ScriptAsset = ScriptAsset;
		Context.Blueprint = Blueprint;
		Context.ProjectRoot = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		FPaths::NormalizeDirectoryName(Context.ProjectRoot);
		Context.FirstPlayRequestPath =
			FFinareProjectSetup::GetFirstPlayRequestPath(Context.ProjectRoot);
		Context.SourcePath =
			FFinareEditorPaths::ResolveConfiguredPath(ScriptAsset->SourcePath);
		Context.ConfiguredSourcePath = ScriptAsset->SourcePath;
		Context.BlueprintPackagePath = Blueprint->GetOutermost()->GetName();
		Context.ScriptAssetPackagePath = ScriptAsset->GetOutermost()->GetName();
		Context.OldTypeName = OldTypeName;
		Context.ManagedNamespace = ManagedNamespace;
		Context.ManagedTypeName = ScriptAsset->ScriptTypeName;
		Context.DeclarationAssetPath = ScriptAsset->DeclarationAssetPath;
		Context.ClassId = FString::Printf(
			TEXT("us_%s"),
			*ScriptAsset->ScriptClassId.ToString(EGuidFormats::Digits).ToLower());

		if (!FFileHelper::LoadFileToString(Context.Source, *Context.SourcePath))
		{
			OutError = FString::Printf(
				TEXT("Cannot read managed source '%s'."),
				*Context.SourcePath);
			return false;
		}

		const FString OnboardingPath = FPaths::Combine(
			Context.ProjectRoot,
			TEXT("Config/Finare.onboarding.json"));
		TSharedPtr<FJsonObject> Onboarding;
		if (!ReadJsonFile(OnboardingPath, Onboarding, OutError))
		{
			return false;
		}
		const TSharedPtr<FJsonObject>* Managed = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* ManagedProjects = nullptr;
		if (!Onboarding->TryGetObjectField(TEXT("managed"), Managed) ||
			Managed == nullptr ||
			!(*Managed)->TryGetArrayField(TEXT("projects"), ManagedProjects) ||
			ManagedProjects == nullptr ||
			ManagedProjects->IsEmpty())
		{
			OutError = TEXT("Finare onboarding does not identify a managed project.");
			return false;
		}
		TArray<FString> ResolvedManagedProjects;
		for (const TSharedPtr<FJsonValue>& Value : *ManagedProjects)
		{
			FString ProjectPath;
			if (!Value.IsValid() || !Value->TryGetString(ProjectPath))
			{
				OutError = TEXT("Finare onboarding contains an invalid managed project path.");
				return false;
			}
			ResolvedManagedProjects.Add(ResolveRelativeTo(
				FPaths::GetPath(OnboardingPath),
				ProjectPath));
		}
		Context.ManagedProjectPath = ResolvedManagedProjects[0];
		for (const FString& ProjectPath : ResolvedManagedProjects)
		{
			if (FPaths::IsUnderDirectory(
				Context.SourcePath,
				FPaths::GetPath(ProjectPath)))
			{
				Context.ManagedProjectPath = ProjectPath;
				break;
			}
		}

		const TSharedPtr<IPlugin> Plugin =
			IPluginManager::Get().FindPlugin(TEXT("Finare"));
		const FString PluginRoot = Plugin.IsValid()
			                           ? Plugin->GetBaseDir()
			                           : FPaths::Combine(Context.ProjectRoot, TEXT("Plugins/Finare"));
		const FString CliCandidates[] = {
			FPaths::Combine(
				PluginRoot,
				TEXT("Tools/Finare.Cli/Finare.Cli.exe")),
			FPaths::Combine(
				Context.ProjectRoot,
				TEXT("../src/Finare.Cli/bin/Release/net10.0/Finare.Cli.exe")),
			FPaths::Combine(
				Context.ProjectRoot,
				TEXT("../src/Finare.Cli/bin/Debug/net10.0/Finare.Cli.exe")),
		};
		for (FString CliCandidate : CliCandidates)
		{
			CliCandidate = FPaths::ConvertRelativePathToFull(CliCandidate);
			FPaths::NormalizeFilename(CliCandidate);
			if (IFileManager::Get().FileExists(*CliCandidate))
			{
				Context.CliExecutable = MoveTemp(CliCandidate);
				break;
			}
		}
		if (Context.CliExecutable.IsEmpty())
		{
			OutError = TEXT(
				"Finare CLI is unavailable; run Project Setup Repair before changing Script Class identity.");
			return false;
		}
		const TSharedPtr<FJsonObject>* Deployment = nullptr;
		FString Manifest;
		if (!Onboarding->TryGetObjectField(TEXT("deployment"), Deployment) ||
			Deployment == nullptr ||
			!(*Deployment)->TryGetStringField(TEXT("manifest"), Manifest))
		{
			OutError = TEXT("Finare onboarding does not identify the deployment manifest.");
			return false;
		}
		Context.DeploymentPath = ResolveRelativeTo(
			FPaths::GetPath(OnboardingPath),
			Manifest);
		if (!ReadJsonFile(Context.DeploymentPath, Context.DeploymentRoot, OutError) ||
			!FFileHelper::LoadFileToArray(
				Context.OriginalDeploymentBytes,
				*Context.DeploymentPath))
		{
			if (OutError.IsEmpty())
			{
				OutError = FString::Printf(
					TEXT("Cannot snapshot deployment manifest '%s'."),
					*Context.DeploymentPath);
			}
			return false;
		}

		OutContext = MoveTemp(Context);
		OutError.Reset();
		return true;
	}
	bool BuildTarget(
		const FClassOperationContext& Context,
		const FString& TargetBlueprintPackagePath,
		const FGuid& ClassId,
		FTargetIdentity& OutTarget,
		FString& OutError)
	{
		FText PackageError;
		if (!FPackageName::IsValidLongPackageName(
			TargetBlueprintPackagePath,
			false,
			&PackageError))
		{
			OutError = PackageError.ToString();
			return false;
		}
		const FString TypeName = FPackageName::GetLongPackageAssetName(
			TargetBlueprintPackagePath);
		if (!IsManagedIdentifier(TypeName))
		{
			OutError = FString::Printf(
				TEXT("'%s' is not a valid managed class name."),
				*TypeName);
			return false;
		}

		const FString PackageDirectory =
			FPackageName::GetLongPackagePath(TargetBlueprintPackagePath);
		const FString ScriptAssetName = TEXT("SA_") + TypeName;
		const FString ScriptAssetPackagePath =
			PackageDirectory / ScriptAssetName;
		if (TargetBlueprintPackagePath == Context.BlueprintPackagePath ||
			FindPackage(nullptr, *TargetBlueprintPackagePath) != nullptr ||
			FPackageName::DoesPackageExist(TargetBlueprintPackagePath) ||
			FindPackage(nullptr, *ScriptAssetPackagePath) != nullptr ||
			FPackageName::DoesPackageExist(ScriptAssetPackagePath))
		{
			OutError = FString::Printf(
				TEXT("Target Script Class assets already exist at '%s'."),
				*TargetBlueprintPackagePath);
			return false;
		}

		FTargetIdentity Target;
		Target.TypeName = TypeName;
		Target.BlueprintPackagePath = TargetBlueprintPackagePath;
		Target.BlueprintPackageDirectory = PackageDirectory;
		Target.BlueprintAssetPath = FString::Printf(
			TEXT("%s.%s"),
			*TargetBlueprintPackagePath,
			*TypeName);
		Target.BlueprintClassPath = Target.BlueprintAssetPath + TEXT("_C");
		Target.ScriptAssetName = ScriptAssetName;
		Target.ScriptAssetPackagePath = ScriptAssetPackagePath;
		Target.ScriptAssetObjectPath = FString::Printf(
			TEXT("%s.%s"),
			*ScriptAssetPackagePath,
			*ScriptAssetName);
		Target.SourcePath = FPaths::Combine(
			FPaths::GetPath(Context.SourcePath),
			TypeName + TEXT(".cs"));
		Target.ConfiguredSourcePath = FPaths::GetPath(Context.ConfiguredSourcePath) /
			(TypeName + TEXT(".cs"));
		Target.ConfiguredSourcePath.ReplaceInline(TEXT("\\"), TEXT("/"));
		Target.ManagedTypeName = Context.ManagedNamespace + TEXT(".") + TypeName;
		Target.DeclarationAssetPath = FPaths::GetPath(Context.DeclarationAssetPath) /
			TypeName;
		Target.ClassId = FString::Printf(
			TEXT("us_%s"),
			*ClassId.ToString(EGuidFormats::Digits).ToLower());
		if (IFileManager::Get().FileExists(*Target.SourcePath))
		{
			OutError = FString::Printf(
				TEXT("Target managed source already exists: '%s'."),
				*Target.SourcePath);
			return false;
		}
		OutTarget = MoveTemp(Target);
		OutError.Reset();
		return true;
	}
	bool ReplaceUniqueCapture(
		FString& Source,
		const FRegexPattern& Pattern,
		int32 CaptureIndex,
		const FString& Expected,
		const FString& Replacement,
		const TCHAR* Description,
		FString& OutError)
	{
		FRegexMatcher Matcher(Pattern, Source);
		if (!Matcher.FindNext() || Matcher.GetCaptureGroup(CaptureIndex) != Expected)
		{
			OutError = FString::Printf(
				TEXT("Cannot find the exact %s identity '%s' in managed source."),
				Description,
				*Expected);
			return false;
		}
		const int32 Begin = Matcher.GetCaptureGroupBeginning(CaptureIndex);
		const int32 End = Matcher.GetCaptureGroupEnding(CaptureIndex);
		if (Matcher.FindNext())
		{
			OutError = FString::Printf(
				TEXT("Managed source contains more than one %s identity."),
				Description);
			return false;
		}
		Source = Source.Left(Begin) + Replacement + Source.Mid(End);
		return true;
	}
	bool ReplaceOptionalUniqueCapture(
		FString& Source,
		const FRegexPattern& Pattern,
		int32 CaptureIndex,
		const FString& Expected,
		const FString& Replacement,
		const TCHAR* Description,
		FString& OutError)
	{
		FRegexMatcher Matcher(Pattern, Source);
		if (!Matcher.FindNext())
		{
			return true;
		}
		if (Matcher.GetCaptureGroup(CaptureIndex) != Expected)
		{
			OutError = FString::Printf(
				TEXT("Managed source contains stale %s identity '%s'; expected '%s'."),
				Description,
				*Matcher.GetCaptureGroup(CaptureIndex),
				*Expected);
			return false;
		}
		const int32 Begin = Matcher.GetCaptureGroupBeginning(CaptureIndex);
		const int32 End = Matcher.GetCaptureGroupEnding(CaptureIndex);
		if (Matcher.FindNext())
		{
			OutError = FString::Printf(
				TEXT("Managed source contains more than one %s identity."),
				Description);
			return false;
		}
		Source = Source.Left(Begin) + Replacement + Source.Mid(End);
		return true;
	}
	bool TransformSourceText(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FString Source,
		bool bReplaceClassDeclaration,
		FString& OutSource,
		FString& OutError)
	{
		const FRegexPattern ScriptAssetPattern(TEXT(
			R"REGEX(\[\s*ScriptAsset\s*\(\s*"([^"]+)"\s*,\s*ClassId\s*=\s*"([^"]+)"\s*\)\s*\])REGEX"));
		if (!ReplaceUniqueCapture(
				Source,
				ScriptAssetPattern,
				2,
				Context.ClassId,
				Target.ClassId,
				TEXT("Script Class ID"),
				OutError) ||
			!ReplaceUniqueCapture(
				Source,
				ScriptAssetPattern,
				1,
				Context.DeclarationAssetPath,
				Target.DeclarationAssetPath,
				TEXT("declaration asset path"),
				OutError))
		{
			return false;
		}

		const FRegexPattern GeneratedClassPattern(TEXT(
			R"REGEX(\[\s*UnrealScriptClass\s*\([^)]*GeneratedClassPath\s*=\s*"([^"]+)"[^)]*\)\s*\])REGEX"));
		const FString ExistingBlueprintClassPath = FString::Printf(
			TEXT("%s.%s_C"),
			*Context.BlueprintPackagePath,
			*Context.OldTypeName);
		if (!ReplaceOptionalUniqueCapture(
			Source,
			GeneratedClassPattern,
			1,
			ExistingBlueprintClassPath,
			Target.BlueprintClassPath,
			TEXT("generated Blueprint class path"),
			OutError))
		{
			return false;
		}

		if (bReplaceClassDeclaration)
		{
			const FRegexPattern ClassPattern(FString::Printf(
				TEXT(R"(\bclass\s+(%s)\b)"),
				*Context.OldTypeName));
			if (!ReplaceUniqueCapture(
				Source,
				ClassPattern,
				1,
				Context.OldTypeName,
				Target.TypeName,
				TEXT("class declaration"),
				OutError))
			{
				return false;
			}
		}
		OutSource = MoveTemp(Source);
		OutError.Reset();
		return true;
	}
	bool TransformSource(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FString& OutSource,
		FString& OutError)
	{
		return TransformSourceText(
			Context,
			Target,
			Context.Source,
			true,
			OutSource,
			OutError);
	}
	TSharedPtr<FJsonObject> FindDeploymentEntry(
		const FClassOperationContext& Context,
		TArray<TSharedPtr<FJsonValue>>& OutScripts,
		FString& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* ExistingScripts = nullptr;
		if (!Context.DeploymentRoot->TryGetArrayField(TEXT("scripts"), ExistingScripts) ||
			ExistingScripts == nullptr)
		{
			OutError = TEXT("Finare deployment scripts are unavailable.");
			return nullptr;
		}
		OutScripts = *ExistingScripts;
		TSharedPtr<FJsonObject> Match;
		for (const TSharedPtr<FJsonValue>& Value : OutScripts)
		{
			const TSharedPtr<FJsonObject> Entry = Value->AsObject();
			FString AssetPath;
			FString TypeName;
			if (Entry.IsValid() &&
				Entry->TryGetStringField(TEXT("assetPath"), AssetPath) &&
				Entry->TryGetStringField(TEXT("typeName"), TypeName) &&
				AssetPath == Context.ScriptAssetPackagePath &&
				TypeName == Context.ManagedTypeName)
			{
				if (Match.IsValid())
				{
					OutError = TEXT("Deployment contains duplicate entries for the selected Script Class.");
					return nullptr;
				}
				Match = Entry;
			}
		}
		if (!Match.IsValid())
		{
			OutError = TEXT("Deployment does not contain the exact selected Script Class identity.");
		}
		return Match;
	}
	bool BuildDeployment(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		bool bDuplicate,
		FString& OutJson,
		FString& OutError)
	{
		TArray<TSharedPtr<FJsonValue>> Scripts;
		const TSharedPtr<FJsonObject> Existing = FindDeploymentEntry(
			Context,
			Scripts,
			OutError);
		if (!Existing.IsValid())
		{
			return false;
		}

		TSharedPtr<FJsonObject> TargetEntry = Existing;
		if (bDuplicate)
		{
			TargetEntry = MakeShared<FJsonObject>();
			TargetEntry->Values = Existing->Values;
			Scripts.Add(MakeShared<FJsonValueObject>(TargetEntry));
			Context.DeploymentRoot->SetArrayField(TEXT("scripts"), Scripts);
		}
		TargetEntry->SetStringField(TEXT("assetPath"), Target.ScriptAssetPackagePath);
		TargetEntry->SetStringField(TEXT("typeName"), Target.ManagedTypeName);
		TargetEntry->SetStringField(
			TEXT("sourcePath"),
			Target.ConfiguredSourcePath);
		TargetEntry->SetStringField(
			TEXT("declarationAssetPath"),
			Target.DeclarationAssetPath);
		return SerializeJson(Context.DeploymentRoot.ToSharedRef(), OutJson, OutError);
	}
	bool BuildDeleteDeployment(
		const FClassOperationContext& Context,
		FString& OutJson,
		FString& OutError)
	{
		TArray<TSharedPtr<FJsonValue>> Scripts;
		const TSharedPtr<FJsonObject> Existing = FindDeploymentEntry(
			Context,
			Scripts,
			OutError);
		if (!Existing.IsValid())
		{
			return false;
		}
		const int32 Removed = Scripts.RemoveAll(
			[&Existing](const TSharedPtr<FJsonValue>& Value)
			{
				return Value.IsValid() && Value->AsObject() == Existing;
			});
		if (Removed != 1)
		{
			OutError = TEXT("Deployment did not remove exactly one Script Class identity.");
			return false;
		}
		Context.DeploymentRoot->SetArrayField(TEXT("scripts"), Scripts);
		return SerializeJson(Context.DeploymentRoot.ToSharedRef(), OutJson, OutError);
	}
	FString GetBlueprintAssetPath(const FClassOperationContext& Context)
	{
		return FString::Printf(
			TEXT("%s.%s"),
			*Context.BlueprintPackagePath,
			*Context.OldTypeName);
	}
	FString GetScriptAssetObjectPath(const FClassOperationContext& Context)
	{
		return FString::Printf(
			TEXT("%s.%s"),
			*Context.ScriptAssetPackagePath,
			*FPackageName::GetLongPackageAssetName(Context.ScriptAssetPackagePath));
	}
	bool ShouldDeleteFirstPlayRequest(
		const FClassOperationContext& Context,
		bool& bOutDelete,
		FString& OutError)
	{
		bOutDelete = false;
		if (!IFileManager::Get().FileExists(*Context.FirstPlayRequestPath))
		{
			return true;
		}
		FFinareFirstPlayRequest Request;
		if (!FFinareProjectSetup::ReadFirstPlayRequest(
			Context.FirstPlayRequestPath,
			Request,
			OutError))
		{
			OutError = TEXT("Cannot safely classify the existing first-Play request: ") +
				OutError;
			return false;
		}
		bOutDelete = Request.RequestId == Context.ClassId ||
			Request.BlueprintAssetPath == GetBlueprintAssetPath(Context) ||
			Request.ScriptAssetPath == GetScriptAssetObjectPath(Context) ||
			FPaths::IsSamePath(Request.SourcePath, Context.SourcePath) ||
			Request.ManagedTypeName == Context.ManagedTypeName;
		return true;
	}
	bool ValidateNoExternalAssetReferencers(
		const FClassOperationContext& Context,
		FString& OutError)
	{
		IAssetRegistry& AssetRegistry =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		const FName InternalPackages[] = {
			FName(*Context.BlueprintPackagePath),
			FName(*Context.ScriptAssetPackagePath),
		};
		TArray<FString> ExternalReferencers;
		for (const FName Package : InternalPackages)
		{
			TArray<FName> Referencers;
			AssetRegistry.GetReferencers(
				Package,
				Referencers,
				UE::AssetRegistry::EDependencyCategory::Package);
			for (const FName Referencer : Referencers)
			{
				if (Referencer != InternalPackages[0] &&
					Referencer != InternalPackages[1])
				{
					ExternalReferencers.AddUnique(Referencer.ToString());
				}
			}
		}
		ExternalReferencers.Sort();
		if (!ExternalReferencers.IsEmpty())
		{
			OutError = FString::Printf(
				TEXT("Cannot delete Script Class '%s'; UE assets still reference it: %s"),
				*Context.ManagedTypeName,
				*FString::Join(ExternalReferencers, TEXT(", ")));
			return false;
		}
		return true;
	}
	bool CollectExternalAssetReferencers(
		const FClassOperationContext& Context,
		TArray<FName>& OutReferencers,
		FString& OutError)
	{
		IAssetRegistry& AssetRegistry =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		const FName InternalPackages[] = {
			FName(*Context.BlueprintPackagePath),
			FName(*Context.ScriptAssetPackagePath),
		};
		TArray<FName> Referencers;
		for (const FName Package : InternalPackages)
		{
			TArray<FName> PackageReferencers;
			AssetRegistry.GetReferencers(
				Package,
				PackageReferencers,
				UE::AssetRegistry::EDependencyCategory::Package);
			for (const FName Referencer : PackageReferencers)
			{
				if (Referencer != InternalPackages[0] &&
					Referencer != InternalPackages[1])
				{
					Referencers.AddUnique(Referencer);
				}
			}
		}
		Referencers.Sort(FNameLexicalLess());
		for (const FName Referencer : Referencers)
		{
			if (const UPackage* LoadedPackage = FindPackage(
					nullptr,
					*Referencer.ToString());
				LoadedPackage != nullptr && LoadedPackage->IsDirty())
			{
				OutError = FString::Printf(
					TEXT(
						"Cannot rename Script Class '%s'; UE referencer '%s' has unsaved changes. Save or revert that package before retrying."),
					*Context.ManagedTypeName,
					*Referencer.ToString());
				return false;
			}
		}
		OutReferencers = MoveTemp(Referencers);
		return true;
	}
	bool BuildFirstPlayRequest(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		FString& OutJson,
		FString& OutError)
	{
		if (Context.ScriptAsset->ScriptClassKind != EFinareClassKind::Actor &&
			Context.ScriptAsset->ScriptClassKind != EFinareClassKind::ActorComponent)
		{
			OutJson.Reset();
			OutError.Reset();
			return true;
		}
		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(
			TEXT("schemaVersion"),
			TEXT("unifiedscript.first-play-request/v0.1"));
		Root->SetStringField(TEXT("requestId"), Target.ClassId);
		Root->SetStringField(TEXT("status"), TEXT("buildRequired"));
		Root->SetStringField(
			TEXT("classKind"),
			Context.ScriptAsset->ScriptClassKind == EFinareClassKind::Actor
				? TEXT("actor")
				: TEXT("actorComponent"));
		Root->SetStringField(TEXT("blueprintAssetPath"), Target.BlueprintAssetPath);
		Root->SetStringField(TEXT("scriptAssetPath"), Target.ScriptAssetObjectPath);
		Root->SetStringField(
			TEXT("sourcePath"),
			FPaths::ConvertRelativePathToFull(Target.SourcePath));
		Root->SetStringField(TEXT("managedTypeName"), Target.ManagedTypeName);
		return SerializeJson(Root, OutJson, OutError);
	}
	bool CaptureExternalSnapshots(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TArray<FString>& AdditionalPaths,
		TArray<FFileSnapshot>& OutSnapshots,
		FString& OutError)
	{
		TArray<FString> Paths = {
			Context.SourcePath,
			Target.SourcePath,
			Context.DeploymentPath,
			Context.FirstPlayRequestPath,
		};
		Paths.Append(AdditionalPaths);
		TArray<FFileSnapshot> Snapshots;
		for (const FString& Path : Paths)
		{
			if (Snapshots.ContainsByPredicate(
				[&Path](const FFileSnapshot& Item) { return Item.Path == Path; }))
			{
				continue;
			}
			FFileSnapshot Snapshot;
			if (!CaptureFile(Path, Snapshot, OutError))
			{
				return false;
			}
			Snapshots.Add(MoveTemp(Snapshot));
		}
		OutSnapshots = MoveTemp(Snapshots);
		return true;
	}
	bool CaptureSnapshotIfMissing(
		const FString& Path,
		TArray<FFileSnapshot>& Snapshots,
		FString& OutError)
	{
		if (Snapshots.ContainsByPredicate(
			[&Path](const FFileSnapshot& Item)
			{
				return FPaths::IsSamePath(Item.Path, Path);
			}))
		{
			return true;
		}
		FFileSnapshot Snapshot;
		if (!CaptureFile(Path, Snapshot, OutError))
		{
			return false;
		}
		Snapshots.Add(MoveTemp(Snapshot));
		return true;
	}
	void AddPackageFileCandidates(
		const FString& PackagePath,
		TArray<FString>& OutPaths)
	{
		const FString AssetPath = FPaths::ConvertRelativePathToFull(
			FPackageName::LongPackageNameToFilename(
				PackagePath,
				FPackageName::GetAssetPackageExtension()));
		OutPaths.AddUnique(AssetPath);
		OutPaths.AddUnique(FPaths::ChangeExtension(AssetPath, TEXT("uexp")));
		OutPaths.AddUnique(FPaths::ChangeExtension(AssetPath, TEXT("ubulk")));
		OutPaths.AddUnique(FPaths::ChangeExtension(AssetPath, TEXT("uptnl")));
	}
	bool BuildRecoverySnapshots(
		const FClassOperationContext& Context,
		const FTargetIdentity& Target,
		const TArray<FFileSnapshot>& ExternalSnapshots,
		const TArray<FName>& AdditionalPackageNames,
		TArray<FFileSnapshot>& OutSnapshots,
		FString& OutError)
	{
		TArray<FFileSnapshot> Snapshots = ExternalSnapshots;
		TArray<FString> PackagePaths;
		AddPackageFileCandidates(Context.BlueprintPackagePath, PackagePaths);
		AddPackageFileCandidates(Context.ScriptAssetPackagePath, PackagePaths);
		AddPackageFileCandidates(Target.BlueprintPackagePath, PackagePaths);
		AddPackageFileCandidates(Target.ScriptAssetPackagePath, PackagePaths);
		for (const FName PackageName : AdditionalPackageNames)
		{
			AddPackageFileCandidates(PackageName.ToString(), PackagePaths);
		}
		for (const FString& Path : PackagePaths)
		{
			if (!CaptureSnapshotIfMissing(Path, Snapshots, OutError))
			{
				return false;
			}
		}
		OutSnapshots = MoveTemp(Snapshots);
		return true;
	}
}
