// Small Hours prototype - shared types.
#pragma once

#include "CoreMinimal.h"
#include "SHTypes.generated.h"

UENUM(BlueprintType)
enum class ESHSurface : uint8
{
	Asphalt,
	Rumble,
	Gravel,
	Grass
};

UENUM(BlueprintType)
enum class ESHFatigueStage : uint8
{
	Alert,
	Tired,
	Drowsy,
	Exhausted,
	Critical
};

/** Result of asking the road where a world position is. */
struct FSHRoadQuery
{
	float Distance = 0.f;      // distance along the loop (cm)
	float Lateral = 0.f;       // signed offset from centreline (cm, +right of travel direction)
	FVector Tangent = FVector::ForwardVector;
	int32 SampleIndex = 0;
	bool bInRestStop = false;
	bool bAtTimeControl = false;
	ESHSurface Surface = ESHSurface::Asphalt;
};

/** Fatigue state that is saved in checkpoints. */
USTRUCT()
struct FSHFatigueState
{
	GENERATED_BODY()

	UPROPERTY() float Fatigue = 6.f;
	UPROPERTY() float Adrenaline = 0.f;
	UPROPERTY() float WindowRelief = 0.f;
	UPROPERTY() float CoffeeDrinkClock = -1.f;   // master clock seconds when coffee was drunk, -1 = none
	UPROPERTY() bool bCoffeeSlumpApplied = true;
	UPROPERTY() int32 NapCount = 0;
	UPROPERTY() float GroggySeconds = 0.f;
	UPROPERTY() float GroggyIntensity = 0.f;
	UPROPERTY() float Monotony = 0.f;
	UPROPERTY() bool bDawnBonusApplied = false;
};

/** Car state that is saved in checkpoints. */
USTRUCT()
struct FSHCarState
{
	GENERATED_BODY()

	UPROPERTY() FVector Location = FVector::ZeroVector;
	UPROPERTY() float Yaw = 0.f;
	UPROPERTY() float Fuel = 42.f;
	UPROPERTY() float Damage = 0.f;          // 0..1
	UPROPERTY() float SteeringPull = 0.f;    // -1..1
	UPROPERTY() bool bLeftHeadlightBroken = false;
	UPROPERTY() float Odometer = 0.f;        // metres
	UPROPERTY() int32 RoadSampleHint = 0;
	UPROPERTY() float LastRoadDistance = 0.f;
};

USTRUCT()
struct FSHSplit
{
	GENERATED_BODY()
	UPROPERTY() FString Name;
	UPROPERTY() float RunTime = 0.f;
};

/** Everything a checkpoint stores (outline section 8.2). */
USTRUCT()
struct FSHCheckpoint
{
	GENERATED_BODY()

	UPROPERTY() bool bValid = false;
	UPROPERTY() FSHCarState Car;
	UPROPERTY() FSHFatigueState Fatigue;
	UPROPERTY() double MasterClock = 0.0;
	UPROPERTY() double RunTime = 0.0;
	UPROPERTY() int32 SplitsPassed = 0;
	UPROPERTY() TArray<FSHSplit> Splits;
	UPROPERTY() int32 NapCount = 0;
	UPROPERTY() float NapSeconds = 0.f;
	UPROPERTY() FString Label;
};

namespace SHTime
{
	/** "02:37" style from seconds since midnight. */
	inline FString Clock(double Seconds)
	{
		int32 Total = FMath::FloorToInt(Seconds / 60.0);
		Total = ((Total % 1440) + 1440) % 1440;
		return FString::Printf(TEXT("%02d:%02d"), Total / 60, Total % 60);
	}

	/** "01:41:08" style from a duration. */
	inline FString Duration(double Seconds)
	{
		const int32 S = FMath::Max(0, FMath::FloorToInt(Seconds));
		return FString::Printf(TEXT("%02d:%02d:%02d"), S / 3600, (S / 60) % 60, S % 60);
	}
}
