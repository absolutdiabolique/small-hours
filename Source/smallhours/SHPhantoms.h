// Small Hours prototype - perception slips (outline 6.7): what a very tired driver sees and hears that
// isn't there. From the Drowsy stage on, and more often as fatigue rises:
//  - eyes in the trees beyond the headlights;
//  - a tall figure standing on the verge (and sometimes, a little later, standing there again);
//  - headlights on the road far ahead that never get any closer, then go out;
//  - a road sign that doesn't make sense, which is an ordinary sign by the time you reach it;
//  - a whisper from the passenger seat, and if you look, someone sitting there;
//  - knocking on the roof, the phone alarm, the dashboard clock showing the wrong time.
// None of it is solid or seen by the crash predictor: it never causes a crash on its own.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHPhantoms.generated.h"

class ASHCarPawn;
class ASHRoad;
class USceneComponent;
class UTextRenderComponent;

UENUM()
enum class ESHPhantom : uint8
{
	None,
	Eyes,
	Figure,
	Headlights,
	Sign,
	Passenger,
	Knock,
	Alarm,
	Clock
};

UCLASS()
class SMALLHOURS_API ASHPhantoms : public AActor
{
	GENERATED_BODY()

public:
	ASHPhantoms();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Start one now, if it can be placed where the driver can see it. Returns false if not. */
	bool Trigger(ESHPhantom Type, int32 Count = 0);
	/** Make everything vanish (resets, restarts, naps). */
	void Clear();
	ESHPhantom GetActive() const { return Active; }
	bool IsSignFlipped() const { return Active == ESHPhantom::Sign && bSignFlipped; }
	int32 GetShownCount() const { return Shown; }

	/** Schedule slips by fatigue (off for tests that trigger them by hand). */
	bool bAuto = true;

private:
	struct FEyePair
	{
		TObjectPtr<USceneComponent> Root;
		float BlinkIn = 2.f;
		float Closed = 0.f;
	};

	void Build();
	void UpdateActive(float Dt);
	void Vanish(const TCHAR* Why);
	ESHPhantom Choose(float Fatigue) const;
	bool CanSee(const FVector& P, float MaxAngle) const;
	float GroundZ(const FVector& P, float Fallback) const;
	/** A point on or beside the road this far ahead (cm), on the ground; false if the ground there drops away. */
	bool RoadPoint(float AheadCm, float Lateral, FVector& Out) const;
	float DistToCar(const FVector& P) const;
	bool EyesClosed() const;

	ASHCarPawn* Car() const;
	ASHRoad* Road() const;

	UPROPERTY() TObjectPtr<USceneComponent> Root;
	TArray<FEyePair> Eyes;
	UPROPERTY() TObjectPtr<USceneComponent> Figure;
	UPROPERTY() TObjectPtr<USceneComponent> Lights;
	UPROPERTY() TObjectPtr<USceneComponent> Sign;
	UPROPERTY() TObjectPtr<UTextRenderComponent> SignText;
	UPROPERTY() TObjectPtr<USceneComponent> Passenger;
	bool bPassengerAttached = false;

	ESHPhantom Active = ESHPhantom::None;
	ESHPhantom Last = ESHPhantom::None;
	ESHPhantom Queued = ESHPhantom::None;   // the figure, standing there again
	float Timer = 0.f;
	float Lifetime = 6.f;
	float NextIn = 30.f;
	float AnchorDistance = 0.f;       // road distance of the slip (cm)
	float LightsAhead = 0.f;
	bool bSignFlipped = false;
	FString SignNormal;
	float PassengerSeen = 0.f;
	bool bEyesWereOpen = false;   // a blink only counts if it started after the slip appeared
	int32 Shown = 0;
};
