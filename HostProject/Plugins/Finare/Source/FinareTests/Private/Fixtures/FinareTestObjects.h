#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Components/SceneComponent.h"
#include "UObject/Object.h"
#include "FinareTestObjects.generated.h"

UCLASS()
class UFinareTestObject final : public UObject
{
	GENERATED_BODY()

public:
	UPROPERTY()
	int32 Counter = 7;

	UPROPERTY()
	FString Label = TEXT("Initial");

	UFUNCTION()
	int32 Add(int32 A, int32 B) const
	{
		return A + B;
	}

	UFUNCTION()
	FString Echo(const FString& Input) const
	{
		return FString::Printf(TEXT("Echo:%s"), *Input);
	}
};

UCLASS()
class AFinareTestConstructActor : public AActor
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere)
	float MoveSpeed = 100.0f;

	UPROPERTY(EditAnywhere)
	float JumpHeight = 50.0f;

	UPROPERTY()
	TObjectPtr<USceneComponent> CustomSubobject;
};
