// Small Hours prototype - hidden fatigue model (outline section 6).
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SHTypes.h"
#include "SHFatigueComponent.generated.h"

/** What the car tells the fatigue model each frame. */
struct FSHFatigueInputs
{
	double ClockSeconds = 0.0;   // master clock, seconds since midnight
	float SpeedKmh = 0.f;
	float SteerInput = 0.f;
	float YawRateDeg = 0.f;
	bool bHeaterOn = true;
	float RadioStimulation = 0.f;   // 0..1: a voice on the radio keeps the mind busier than music, static not at all
	bool bWindowOpen = false;
	float Rhythm = 0.f;             // 0..1 a steady beat (the wipers) that lulls
};

UCLASS(ClassGroup = (SmallHours), meta = (BlueprintSpawnableComponent))
class SMALLHOURS_API USHFatigueComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	USHFatigueComponent();

	/** Advance the model by DeltaSeconds of game time. */
	void Step(float DeltaSeconds, const FSHFatigueInputs& In);

	/** Fatigue as experienced right now (0..100): base fatigue minus temporary relief. */
	float GetEffective() const;
	float GetBase() const { return State.Fatigue; }
	ESHFatigueStage GetStage() const;
	float GetMonotony() const { return State.Monotony; }
	float GetAdrenaline() const { return State.Adrenaline; }
	float GetGrogginess() const;            // 0..1
	float GetCoffeeRelief(double Clock) const;
	bool IsCoffeeActive(double Clock) const;
	bool HasPendingCoffee(double Clock) const;

	/** Sharp, temporary alertness that rebounds higher afterwards. */
	void AddAdrenaline(float Amount);
	void DrinkCoffee(double Clock);
	/** Apply a nap of the given length (minutes). Returns the recovery applied. */
	float ApplyNap(int32 Minutes);
	void AddDebug(float Amount) { State.Fatigue = FMath::Clamp(State.Fatigue + Amount, 0.f, 100.f); }

	const FSHFatigueState& GetState() const { return State; }
	void SetState(const FSHFatigueState& In) { State = In; }

	/** Multiplier on fatigue gain so the prototype can be tested in ~20 minutes (outline section 17). */
	UPROPERTY(EditAnywhere, Category = "Fatigue")
	float TestScale = 5.f;

	/** Base gain per minute of driving at 1x (before body clock and other multipliers). */
	UPROPERTY(EditAnywhere, Category = "Fatigue")
	float BaseGainPerMinute = 0.30f;

	static float StageThreshold(ESHFatigueStage Stage);

private:
	FSHFatigueState State;
	float SteerEMA = 0.f;
	float YawEMA = 0.f;
	float SpeedChangeEMA = 0.f;
	float LastSpeed = 0.f;
	float LastSteer = 0.f;
	double LastClock = 0.0;
};
