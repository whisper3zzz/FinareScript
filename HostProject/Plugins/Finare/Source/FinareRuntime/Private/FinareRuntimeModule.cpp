#include "Modules/ModuleManager.h"
#include "FinareCoreClrHost.h"

#if !UE_BUILD_SHIPPING
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "FinareActor.h"
#include "FinareAsset.h"
#include "FinareComponent.h"
#include "FinareWorldSubsystem.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#endif

namespace UE::Finare::Runtime::Private
{
#if !UE_BUILD_SHIPPING
	void WritePackagedVerifyResult(const FString& ResultPath, const FString& Content)
	{
		if (!ResultPath.IsEmpty())
		{
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(ResultPath), true);
			FFileHelper::SaveStringToFile(
				Content,
				*ResultPath,
				FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		}
	}

	void FailPackagedVerify(const FString& ResultPath, const FString& Reason)
	{
		WritePackagedVerifyResult(
			ResultPath,
			FString::Printf(TEXT("FAIL\nreason=%s\n"), *Reason));
		FPlatformMisc::RequestExitWithStatus(false, 1);
	}

	bool RunPackagedVerification(UWorld* World, const FString& ResultPath, const FString& AssetPath)
	{
		const double StartSeconds = FPlatformTime::Seconds();

		UFinareWorldSubsystem* Subsystem = World->GetSubsystem<UFinareWorldSubsystem>();
		if (Subsystem == nullptr || !Subsystem->IsManagedWorldReady())
		{
			FailPackagedVerify(ResultPath, TEXT("UFinareWorldSubsystem managed world is not ready."));
			return false;
		}

		const FString HostFxr = FFinareCoreClrHost::Get().GetHostFxrPath();
		if (HostFxr.IsEmpty())
		{
			FailPackagedVerify(ResultPath, TEXT("FFinareCoreClrHost hostfxr path is empty."));
			return false;
		}

		UFinareAsset* Asset = LoadObject<UFinareAsset>(nullptr, *AssetPath);
		if (Asset == nullptr)
		{
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("Failed to load FinareAsset '%s'."), *AssetPath));
			return false;
		}

		FString ProgramPath;
		FString TypeName;
		FString Error;
		if (!Asset->ResolveRuntimeConfiguration(true, ProgramPath, TypeName, Error))
		{
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("ResolveRuntimeConfiguration failed: %s"), *Error));
			return false;
		}
		if (!ProgramPath.EndsWith(TEXT(".uschunk"), ESearchCase::IgnoreCase))
		{
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("Resolved program is not a .uschunk: '%s'."), *ProgramPath));
			return false;
		}
		if (!IFileManager::Get().FileExists(*ProgramPath))
		{
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("Resolved .uschunk does not exist on disk: '%s'."), *ProgramPath));
			return false;
		}

		UClass* ActorClass = nullptr;
		if (Asset->GeneratedClassPath.IsValid())
		{
			ActorClass = Asset->GeneratedClassPath.TryLoadClass<AActor>();
			if (ActorClass == nullptr)
			{
				FailPackagedVerify(
					ResultPath,
					FString::Printf(
						TEXT("Failed to load GeneratedClassPath '%s'."),
						*Asset->GeneratedClassPath.ToString()));
				return false;
			}
		}
		else
		{
			ActorClass = AFinareActor::StaticClass();
		}

		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Actor = World->SpawnActor<AActor>(
			ActorClass,
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams);
		if (Actor == nullptr)
		{
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("Failed to spawn Actor class '%s'."), *ActorClass->GetPathName()));
			return false;
		}

		UFinareComponent* Component = Actor->FindComponentByClass<UFinareComponent>();
		if (Component == nullptr)
		{
			Actor->Destroy();
			FailPackagedVerify(
				ResultPath,
				FString::Printf(
					TEXT("Spawned Actor '%s' has no UFinareComponent."),
					*ActorClass->GetPathName()));
			return false;
		}

		if (!Component->bScriptRunning)
		{
			if (Component->ScriptAsset == nullptr)
			{
				Component->ScriptAsset = Asset;
			}
			if (!Component->StartScript())
			{
				const FString StartError = Component->LastScriptError;
				Actor->Destroy();
				FailPackagedVerify(
					ResultPath,
					FString::Printf(TEXT("StartScript failed: %s"), *StartError));
				return false;
			}
		}

		if (!Component->bScriptRunning || !Component->LastScriptError.IsEmpty())
		{
			const FString Err = Component->LastScriptError;
			Component->StopScript();
			Actor->Destroy();
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("Script not cleanly running after StartScript: %s"), *Err));
			return false;
		}

		Component->TickComponent(0.016f, LEVELTICK_All, nullptr);
		if (!Component->bScriptRunning || !Component->LastScriptError.IsEmpty())
		{
			const FString Err = Component->LastScriptError;
			Component->StopScript();
			Actor->Destroy();
			FailPackagedVerify(
				ResultPath,
				FString::Printf(TEXT("Script failed during TickComponent: %s"), *Err));
			return false;
		}

		const FString ActiveProgram = Component->GetActiveProgramPath();
		const double ElapsedMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;

		Component->StopScript();
		const bool bRunningAfterStop = Component->bScriptRunning;
		Actor->Destroy();
		if (bRunningAfterStop)
		{
			FailPackagedVerify(ResultPath, TEXT("Script remained running after StopScript."));
			return false;
		}
		if (Subsystem->GetGameplayLifecycleClaimCount() != 0)
		{
			FailPackagedVerify(
				ResultPath,
				FString::Printf(
					TEXT("Gameplay lifecycle claims leaked after destroy: %d"),
					Subsystem->GetGameplayLifecycleClaimCount()));
			return false;
		}

		const FString Report = FString::Printf(
			TEXT("PASS\nhostfxr=%s\nprogram=%s\ntype=%s\nasset=%s\nactorClass=%s\nstartupMs=%.3f\nrunningBeforeStop=true\nrunningAfterStop=false\n"),
			*HostFxr,
			*ActiveProgram,
			*TypeName,
			*AssetPath,
			*ActorClass->GetPathName(),
			ElapsedMs);
		WritePackagedVerifyResult(ResultPath, Report);
		FPlatformMisc::RequestExitWithStatus(false, 0);
		return true;
	}
#endif
}

class FFinareRuntimeModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if !UE_BUILD_SHIPPING
		if (!GIsEditor)
		{
			FString ResultPath;
			if (FParse::Value(FCommandLine::Get(), TEXT("FinareVerifyPackaged="), ResultPath) &&
				!ResultPath.IsEmpty())
			{
				PackagedVerifyResultPath = ResultPath;
				if (!FParse::Value(
						FCommandLine::Get(),
						TEXT("FinareVerifyAsset="),
						PackagedVerifyAssetPath) ||
					PackagedVerifyAssetPath.IsEmpty())
				{
					PackagedVerifyAssetPath = TEXT("/Game/UnifiedScript/FirstScript/SA_FirstScript.SA_FirstScript");
				}
				PackagedVerifyStartTime = FPlatformTime::Seconds();
				PackagedVerifyTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
					FTickerDelegate::CreateRaw(this, &FFinareRuntimeModule::TickPackagedVerify),
					0.1f);
			}
		}
#endif
	}

	virtual void ShutdownModule() override
	{
#if !UE_BUILD_SHIPPING
		if (PackagedVerifyTickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(PackagedVerifyTickerHandle);
			PackagedVerifyTickerHandle.Reset();
		}
#endif
		FFinareCoreClrHost::Get().Shutdown();
	}

private:
#if !UE_BUILD_SHIPPING
	bool TickPackagedVerify(float DeltaTime)
	{
		if (FPlatformTime::Seconds() - PackagedVerifyStartTime > 20.0)
		{
			UE::Finare::Runtime::Private::FailPackagedVerify(
				PackagedVerifyResultPath,
				TEXT("Timed out waiting for a Game UWorld that has begun play."));
			PackagedVerifyTickerHandle.Reset();
			return false;
		}

		if (GEngine == nullptr)
		{
			return true;
		}

		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World != nullptr && World->IsGameWorld() && World->HasBegunPlay())
			{
				PackagedVerifyTickerHandle.Reset();
				UE::Finare::Runtime::Private::RunPackagedVerification(
					World,
					PackagedVerifyResultPath,
					PackagedVerifyAssetPath);
				return false;
			}
		}

		return true;
	}

	FTSTicker::FDelegateHandle PackagedVerifyTickerHandle;
	FString PackagedVerifyResultPath;
	FString PackagedVerifyAssetPath;
	double PackagedVerifyStartTime = 0.0;
#endif
};

IMPLEMENT_MODULE(FFinareRuntimeModule, FinareRuntime);
