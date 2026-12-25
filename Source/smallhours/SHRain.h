// Small Hours - rain on and around the car: drops gathering on the windscreen, the wipers that
// clear them, and rain falling through the headlights. How hard it rains comes from the game mode.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SHRain.generated.h"

class UProceduralMeshComponent;
class UMaterialInstanceDynamic;
class UTexture2D;

UENUM()
enum class ESHWiperMode : uint8
{
	Auto,
	Off,
	Intermittent,
	Normal,
	Fast
};

UCLASS()
class SMALLHOURS_API USHRain : public UActorComponent
{
	GENERATED_BODY()

public:
	USHRain();

	/** Builds the wipers, the drop layer on the windscreen and the rain streaks, under the car's chassis. */
	void Build(USceneComponent* Chassis, UMaterialInterface* WiperMaterial, const FVector& EyeLocal);

	struct FFrame
	{
		float Dt = 0.f;
		float Rain = 0.f;                              // 0..1
		FVector LocalVelocity = FVector::ZeroVector;   // car frame, cm/s
		float GlassLight = 0.f;                        // how brightly the drops catch the light
		float BeamLight = 0.f;                         // 0 headlights off, 1 dipped
		bool bHighBeam = false;
		bool bStreaks = true;                          // the rain in the air (cockpit view only)
		bool bPowered = true;                          // the wipers run off the ignition
	};
	void Update(const FFrame& F);

	void CycleWiperMode();
	void SetWiperMode(ESHWiperMode InMode) { Mode = InMode; }
	ESHWiperMode GetWiperMode() const { return Mode; }
	const TCHAR* GetWiperModeName() const;
	/** 0 parked .. 1 at the top of the sweep. */
	float GetWiperPosition() const { return WiperPos; }
	/** 0..1: how steadily the wipers have been beating (a hypnotic rhythm). */
	float GetWiperRhythm() const { return WiperRhythm; }
	/** 0..1: how much of the driver's half of the screen is beaded with water. */
	float GetGlassCover() const { return GlassCover; }
	/** The blades are running over glass with hardly any water on it. */
	bool IsWipingDry() const { return bWipingDry; }
	void ClearGlass();
	/** The screen as it would be after driving a while in this rain (a checkpoint, a teleport). */
	void Prefill(float Rain);

	// Windscreen geometry, chassis space: the glass rises from its foot at (96, y, 88) towards the
	// roof at (36, y, 140), 146 cm across.
	static FVector GlassPoint(float Y, float S, float Out = 0.f);

private:
	struct FDrop { float Y, S, R, B, Vs; };

	void UpdateWipers(const FFrame& F);
	void UpdateDrops(const FFrame& F);
	void UpdateStreaks(const FFrame& F);
	void UploadDrops();

	UPROPERTY() TObjectPtr<UProceduralMeshComponent> DropMesh;
	UPROPERTY() TObjectPtr<UProceduralMeshComponent> StreakMesh;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> WiperArms;
	UPROPERTY() TObjectPtr<UTexture2D> DropTex;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> DropMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> StreakMID;

	TArray<FDrop> Drops;
	float SpawnCarry = 0.f;
	bool bUploadedEmpty = false;
	float GlassCover = 0.f;
	bool bWipingDry = false;

	// Wipers
	ESHWiperMode Mode = ESHWiperMode::Auto;
	bool bWiping = false;
	float WipePhase = 0.f;
	float PauseTimer = 0.f;
	float WiperPos = 0.f;
	float WiperRhythm = 0.f;
	float PrevAngle[2] = {0.f, 0.f};
	float WetSinceWipe = 0.f;

	// Rain in the air, car space
	TArray<FVector> StreakPos;
	TArray<float> StreakFall;
	TArray<FVector> StreakVerts;
	TArray<FVector2D> StreakUV;
	FVector Eye = FVector::ZeroVector;
	FRandomStream Rng;
};
