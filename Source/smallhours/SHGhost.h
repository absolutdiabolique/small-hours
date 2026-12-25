// Small Hours - the ghost of your best run: a pair of tail lights somewhere ahead in the dark, driving
// the stage the way you drove it on your best night. Saved between sessions.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHGhost.generated.h"

class UPointLightComponent;
class USpotLightComponent;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;

struct FSHGhostSample
{
	float Time = 0.f;          // stage run time (s)
	FVector3f Location = FVector3f::ZeroVector;
	float Yaw = 0.f;
};

UCLASS()
class SMALLHOURS_API ASHGhost : public AActor
{
	GENERATED_BODY()

public:
	ASHGhost();
	virtual void BeginPlay() override;

	// --- recording this run
	void ResetRecording();
	void Record(float RunTime, const FVector& Location, float Yaw);
	/** A reset to a checkpoint: forget what was driven after it. */
	void TruncateRecording(float CheckpointRunTime);
	/** At the finish: keeps this run if it beats the best and saves it. True for a new best. */
	bool FinishRun(float RunTime);

	// --- the best run
	/** Puts the best run's car where it was at this run time; shows its lights when it is ahead of the player. */
	void UpdateGhost(float RunTime, const FVector& PlayerLocation, const FVector& PlayerForward, bool bEnabled);
	bool HasBest() const { return BestTime > 0.f; }
	float GetBestTime() const { return BestTime; }
	/** Self-test: the recording becomes the best run (not saved), running Lead seconds ahead. */
	void UseRecordingAsBest(float Lead);
	/** Distance to the ghost when it is showing, else < 0 (for the self-test log). */
	float GetShownDistance() const { return ShownDistance; }

private:
	bool Load();
	void Save() const;
	bool Sample(float T, FVector& OutLoc, float& OutYaw) const;

	UPROPERTY() TObjectPtr<USceneComponent> Root;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> LampL;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> LampR;
	UPROPERTY() TObjectPtr<UPointLightComponent> Glow;
	UPROPERTY() TObjectPtr<USpotLightComponent> Beam;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> LampMID;

	TArray<FSHGhostSample> Current;
	TArray<FSHGhostSample> Best;
	float BestTime = 0.f;
	float Brake = 0.f;
	float ShownDistance = -1.f;
};
