// Small Hours prototype - what fatigue does to the body, building up with the hidden fatigue level.
// Next to the blinks, microsleeps, tunnel vision and darkness (SHCarPawn) and the perception slips
// (SHPhantoms), these are the uncomfortable things a tired body does, so the player feels the fatigue
// without a meter:
//  - Tired (25+): yawns (the eyes squeeze shut, then water), the ears ring now and then;
//  - Drowsy (45+): the eyes won't focus (the gauges or the road go soft), a hypnic jerk (the falling
//    feeling, a jolt, a gasp), lights grow halos, shadows move at the edge of vision;
//  - Exhausted (65+): the head nods forward and snaps back up, the heartbeat becomes audible, double
//    vision, hearing drops out, intrusive thoughts;
//  - Critical (85+): all of it more often, the road "breathes", the heartbeat skips.
// Being startled (a microsleep, the rumble strip, a near miss) makes the heart pound for a while.
// None of it touches the controls: it changes what the player sees and hears, not how the car drives.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SHSymptoms.generated.h"

class ASHCarPawn;

UENUM()
enum class ESHSymptom : uint8
{
	None,
	Yawn,
	Tinnitus,
	FocusNear,     // the near world (the gauges) goes soft
	FocusFar,      // the eyes focus on the glass, the road goes soft
	Jerk,          // hypnic jerk
	Shadow,        // something dark moves at the edge of vision
	Nod,
	DoubleVision,
	Deafness,      // hearing drops out under a ringing
	Thought,       // an intrusive thought, faint on the screen
	Vertigo        // the road breathes and tilts
};

UCLASS(ClassGroup = (SmallHours))
class SMALLHOURS_API USHSymptoms : public UActorComponent
{
	GENERATED_BODY()

public:
	USHSymptoms();

	/** Advance by real time; called by the car before it applies its vision, head and audio. */
	void Update(float RealDt, bool bAllowed, bool bMotion);

	/** Start one now (tests). Returns false if another is running. */
	bool Trigger(ESHSymptom Type);
	void Clear();
	/** A fright (snapping out of a microsleep, the rumble strip): the heart pounds for a while. */
	void Startle(float Amount);
	/** Hold the episode timer (tests: lets a screenshot catch the strongest moment). */
	void SetTestDuration(float Seconds) { TestDuration = Seconds; }

	ESHSymptom GetActive() const { return Active; }
	int32 GetShownCount() const { return Shown; }
	/** Schedule episodes by fatigue (off for tests that trigger them by hand). */
	bool bAuto = true;

	// --- outputs, read by the car and the HUD
	float LidAmount = 0.f;            // 0..1, joins the blinks
	float HeadPitch = 0.f;            // degrees (+ up)
	float HeadRoll = 0.f;             // degrees
	float HeadDrop = 0.f;             // cm
	float FovOffset = 0.f;            // degrees
	float NearBlur = 0.f;             // 0..1
	float FarBlur = 0.f;              // 0..1
	float SoftBlur = 0.f;             // 0..1 everything soft (watering eyes)
	float Glow = 0.f;                 // 0..1 extra bloom (halos, tears)
	float Ghost = 0.f;                // 0..1 double vision
	FVector2D GhostOffset = FVector2D::ZeroVector;   // fraction of the screen width
	float HearingGain = 1.f;          // multiplies the world sound
	float MuffleAdd = 0.f;            // 0..1
	float Ring = 0.f;                 // 0..1 tinnitus
	float HeartVolume = 0.f;          // 0..1
	float HeartRate = 60.f;           // bpm
	float HeartSkip = 0.f;            // chance of a skipped beat
	// HUD
	float ShadowAlpha = 0.f;
	float ShadowLean = 0.f;           // 0..1 how far it leans in from the edge of vision
	float ShadowSide = 1.f;           // -1 left, +1 right
	float ShadowY = 0.5f;
	float ShadowScale = 1.f;
	FString ThoughtText;
	float ThoughtAlpha = 0.f;
	FVector2D ThoughtPos = FVector2D(0.5f, 0.68f);

private:
	ASHCarPawn* Car() const;
	ESHSymptom Choose(float F) const;
	void Begin(ESHSymptom Type, float F);
	void End(const TCHAR* Why);
	void UpdateActive(float Dt, float F, bool bMotion);
	void UpdateHeart(float Dt, float F);

	ESHSymptom Active = ESHSymptom::None;
	ESHSymptom Last = ESHSymptom::None;
	float Timer = 0.f;
	float Duration = 1.f;
	float NextIn = 40.f;
	float TestDuration = 0.f;
	int32 Shown = 0;
	// Per-episode shape.
	float Depth = 1.f;
	float Side = 1.f;
	float Phase = 0.f;
	bool bSnapped = false;
	bool bCued = false;
	float SinkTime = 4.f;
	float SnapT = 0.f;
	float HoldEnd = 3.f;
	float StartleLevel = 0.f;
	ESHSymptom ForceNext = ESHSymptom::None;
	int32 ThoughtIndex = -1;
	float Clock = 0.f;
};
