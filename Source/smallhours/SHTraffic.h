// Small Hours - sparse oncoming traffic: now and then a car comes the other way. Its lights show on
// the trees round the bend before it does; its headlights dazzle a tired driver (and it flashes its
// main beam if yours is up); if you are in its lane it brakes, sounds the horn and pulls over.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHTraffic.generated.h"

class ASHRoad;
class ASHCarPawn;
class UBoxComponent;
class USpotLightComponent;
class UMaterialInstanceDynamic;
class UPointLightComponent;

UCLASS()
class SMALLHOURS_API ASHTraffic : public AActor
{
	GENERATED_BODY()

public:
	ASHTraffic();
	virtual void BeginPlay() override;

	void SetRoad(ASHRoad* InRoad) { Road = InRoad; }
	/** Called by the game mode every frame while driving. bFrozen holds every car still (a crash). */
	void UpdateTraffic(float Dt, ASHCarPawn* Player, bool bFrozen);
	/** A restart or a checkpoint: no cars, and the stage's cars are due again from here on. */
	void ResetTraffic();
	/** Off for the self-tests that drive the stage, so their runs stay as they were. */
	bool bScheduled = true;
	/** Self-test: a car comes round this far ahead of the player right now. */
	void SpawnAhead(float DistanceAhead);

	/** 0..1 how hard oncoming headlights are shining in the driver's eyes right now. */
	float GetGlare() const { return Glare; }
	/** For the synth: how close the nearest car is (0..1) and its Doppler pitch. */
	float GetPassLevel() const { return PassLevel; }
	float GetPassPitch() const { return PassPitch; }
	bool IsHonking() const { return HornTime > 0.8f; }
	int32 GetSpawnCount() const { return SpawnCount; }
	/** Self-test: put the broken-down car this far ahead now. */
	void PlaceBrokenDownAhead(float DistanceAhead);
	void PlaceBrokenDownAt(float Distance) { bBrokenForced = true; ShowBrokenDown(Distance); }
	/** Where the broken-down car stands (road cm), or < 0 when there is none. */
	float GetBrokenDownDistance() const { return Broken.bActive ? Broken.Distance : -1.f; }

private:
	struct FCar
	{
		USceneComponent* Root = nullptr;
		UBoxComponent* Box = nullptr;
		USpotLightComponent* Beam = nullptr;
		UMaterialInstanceDynamic* HeadMID = nullptr;
		UMaterialInstanceDynamic* TailMID = nullptr;
		bool bActive = false;
		float Distance = 0.f;      // along the road (cm); it drives towards smaller distances
		float Speed = 0.f;         // cm/s
		float Lateral = 0.f;       // cm, from the centre line in the road's frame
		float FlashTime = -1.f;    // flashing its main beam at you
		float LastDist = -1.f;     // to the player, for the Doppler shift
		bool bFlashed = false;
	};

	void BuildCar(FCar& C, int32 Index);
	void BuildBrokenDown();
	void ShowBrokenDown(float Distance);
	void UpdateBrokenDown(float Dt, float PlayerD);
	void Spawn(float Distance);
	void PlaceCar(FCar& C);

	UPROPERTY() TObjectPtr<ASHRoad> Road;
	UPROPERTY() TArray<TObjectPtr<UObject>> Parts;
	TArray<FCar> Cars;
	// A car broken down on the verge of your side, hazards flashing.
	FCar Broken;
	UPROPERTY() TObjectPtr<UPointLightComponent> HazardLight;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> HazardMID;
	float HazardTime = 0.f;
	float NextBrokenZen = -1.f;
	bool bBrokenForced = false;

	int32 NextScheduled = 0;
	float NextZenSpawn = 0.f;
	FRandomStream Rng;
	float Glare = 0.f;
	float PassLevel = 0.f;
	float PassPitch = 1.f;
	float HornTime = 0.f;
	int32 SpawnCount = 0;
	bool bZenRoad = false;
	bool bNeedsSchedule = true;
};
