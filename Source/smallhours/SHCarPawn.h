// Small Hours prototype - the car, seen from the driver's seat.
// A grounded, slightly old left-hand-drive, rear-wheel-drive saloon with its own handling model: a
// two-axle bicycle model with load-sensitive tyres, weight transfer, wheelspin and a handbrake, run in
// 120 Hz sub-steps so it stays stable under the heavy time dilation the microsleep skip uses.
// Also owns the fatigue presentation: blinks, microsleeps, tunnel vision, darkness beyond the lights,
// the point-of-no-return crash predictor and the crash sequence itself.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "SHTypes.h"
#include "SHCarPawn.generated.h"

class UBoxComponent;
class UCameraComponent;
class USpotLightComponent;
class UPointLightComponent;
class UTextRenderComponent;
class UStaticMeshComponent;
class UPrimitiveComponent;
class USHFatigueComponent;
class USHEngineSynth;
class USHSymptoms;
class USHRain;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class ASHRoad;
class ACameraActor;
class ASHGameMode;

struct FSHDriverInput
{
	float Throttle = 0.f;
	float Brake = 0.f;
	float Steer = 0.f;
	bool bDigitalSteer = false;   // keys: the car ramps the steering in while they are held
	float Handbrake = 0.f;        // 0..1, locks the rear wheels
	float LookX = 0.f;   // deg this frame
	float LookY = 0.f;
};

UCLASS()
class SMALLHOURS_API ASHCarPawn : public APawn
{
	GENERATED_BODY()

public:
	/** A wave breaking over the road: a sheet of water across the windscreen. */
	void SplashWindscreen();
	ASHCarPawn();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	void SetRoad(ASHRoad* InRoad);
	void SetDriverInput(const FSHDriverInput& In) { Input = In; }

	// --- cabin controls
	void ToggleHighBeam() { bHighBeam = !bHighBeam; }
	bool IsHighBeam() const { return bHighBeam; }
	void ToggleHeater() { bHeaterOn = !bHeaterOn; }
	void ToggleWindow() { bWindowOpen = !bWindowOpen; }
	/** The car radio: off, then each station in turn. */
	void NextRadioStation();
	void CycleWipers();
	USHRain* GetRain() const { return Rain; }
	/** 0..1 water on the road under the car, from the weather (less grip, tyre hiss). */
	float GetRoadWet() const { return RoadWet; }
	/** 0..1 oncoming headlights in the driver's eyes this frame (from the traffic). */
	void SetGlare(float G) { Glare = G; }
	float GetDazzle() const { return Dazzle; }
	int32 GetRadioStation() const { return RadioStation; }
	float GetRadioSignal() const { return RadioSignal; }
	/** Whether a station's transmitter, far across the valley, can be seen from here. */
	static bool RadioLineOfSight(const UWorld* World, const FVector& From, int32 Station, const AActor* Ignore);
	/** Set a station directly (tests). */
	void SetRadioStation(int32 Station) { RadioStation = Station; RadioTraceTimer = 0.f; bRadioSnap = true; }
	void ToggleGearbox() { bManual = !bManual; if (Gear < 1) Gear = 1; }
	void ShiftUp() { if (bManual) Gear = Gear < 0 ? 1 : FMath::Min(Gear + 1, 5); }
	void ShiftDown() { if (bManual) Gear = Gear <= 1 ? (FMath::Abs(SpeedForward) < 1.f ? -1 : 1) : Gear - 1; }

	// --- state for the game mode / HUD
	float GetSpeedKmh() const { return FMath::Abs(SpeedForward) * 3.6f; }
	bool IsStopped() const { return GetSpeedKmh() < 1.5f; }
	const FSHRoadQuery& GetRoadInfo() const { return RoadInfo; }
	USHFatigueComponent* GetFatigue() const { return Fatigue; }
	USHEngineSynth* GetAudio() const { return Audio; }
	float GetFuel() const { return Fuel; }
	float GetOdometerKm() const { return Odometer / 1000.f; }
	bool IsHeaterOn() const { return bHeaterOn; }
	bool IsWindowOpen() const { return bWindowOpen; }
	bool IsManual() const { return bManual; }
	int32 GetGear() const { return Gear; }
	float GetRpm() const { return Rpm; }
	/** Steering input (-1..1) that asks for this road-wheel angle (deg) at the current speed. */
	float SteerForRoadWheel(float Deg) const { return (Deg - SteerAlignDeg) / FMath::Max(SteerLockDeg, 0.1f); }
	float GetSlipAngleDeg() const { return BodySlipDeg; }
	float GetYawRateDeg() const { return FMath::RadiansToDegrees(YawRate); }
	float GetRoadWheelDeg() const { return RoadWheelDeg; }
	float GetBodyRoll() const { return BodyRoll; }
	float GetLateralAccel() const { return LateralAccel; }
	int32 GetMicrosleepCount() const { return MicrosleepCount; }
	int32 GetDriftCount() const { return DriftCount; }
	void ResetStats() { MicrosleepCount = 0; DriftCount = 0; }

	// --- screen overlays for the HUD (0..1)
	float GetBlinkAmount() const { return BlinkAmount; }
	float GetBlackAmount() const { return BlackAmount; }
	float GetWhiteAmount() const { return WhiteAmount; }
	float GetTunnelAmount() const { return TunnelAmount; }
	float GetDarkness() const { return Darkness; }

	// --- for the perception slips (SHPhantoms)
	USceneComponent* GetChassis() const { return Chassis; }
	bool IsMicrosleeping() const { return Micro != EMicro::None; }
	const FSHDriverInput& GetDriverInput() const { return Input; }
	float GetLookYaw() const { return LookYaw; }
	/** The dashboard clock shows this instead of the time for a few seconds. */
	void SetClockSlip(const FString& Text, float Seconds);
	/** Tests: hold the head turned (deg, + = right), and keep microsleeps away. */
	void TestLook(float Deg) { LookYaw = Deg; LookIdle = 0.f; }
	bool bSuppressMicrosleeps = false;
	/** The car test (-shcartest): hold a look (deg), or put the camera at a place in the car's frame, showing the cockpit
	 *  and the body as asked. */
	void TestView(float InYaw, float InPitch) { LookYaw = InYaw; LookPitch = InPitch; LookIdle = -1e6f; bTestCamera = false; TestParts(true, false); }
	void TestCamera(const FVector& Loc, const FRotator& Rot, bool bInterior, bool bExterior) { bTestCamera = true; TestCamLoc = Loc; TestCamRot = Rot; TestParts(bInterior, bExterior); }
	void TestParts(bool bInterior, bool bExterior)
	{
		for (UPrimitiveComponent* C : InteriorParts) if (C) C->SetVisibility(bInterior);
		for (UPrimitiveComponent* C : ExteriorParts) if (C) C->SetVisibility(bExterior);
	}
	bool bTestCamera = false;
	FVector TestCamLoc = FVector::ZeroVector;
	FRotator TestCamRot = FRotator::ZeroRotator;

	// --- fatigue symptoms (SHSymptoms)
	USHSymptoms* GetSymptoms() const { return Symptoms; }
	/** Throw the head (impacts, rumble, snapping awake). */
	void Jolt(float Strength);
	/** The second, offset image for double vision (null when it isn't in use). */
	UTexture* GetGhostTexture() const;

	// --- crash
	bool IsCrashing() const { return bCrashing; }
	bool IsCrashFinished() const { return bCrashFinished; }

	// --- checkpoints
	FSHCarState CaptureState() const;
	void RestoreState(const FSHCarState& State);

	// --- naps / services
	void SetResting(bool bInResting);
	bool IsResting() const { return bResting; }
	void Refuel() { Fuel = TankSize; }

	/** Adjust the night exposure (brightness setting). */
	void AdjustExposure(float DeltaEV) { NightExposureEV = FMath::Clamp(NightExposureEV + DeltaEV, -3.f, 10.f); }
	float GetExposure() const { return NightExposureEV; }

	// --- -shdrifttest: handling runs with no obstacles and tarmac everywhere
	/** Zen mode: no crashes (every hit is a bump, without damage) and no fuel use. */
	bool bZen = false;
	/** Story mode: broad daylight. The headlights stay off (L puts the main beam on), the grading is neutral. */
	void SetDaylight(bool bOn) { bDaylight = bOn; }
	/** Headlights and the dash lit whatever the light outside (the midsummer night). */
	void SetLightsForced(bool bOn) { bLightsForced = bOn; }
	bool IsDaylight() const { return bDaylight; }
	static constexpr float DefaultDayExposure = 2.3f;
	static constexpr float DefaultNightExposure = 2.3f;
	bool bHandlingTest = false;
	ESHSurface TestSurface = ESHSurface::Asphalt;
	void TestPlace(const FVector& Location, float YawDeg, float SpeedKmh);
	FString TestReport() const;
	float GetHeading() const { return Yaw; }

	static constexpr float CrashKmh = 50.f;
	static constexpr float TankSize = 55.f;

private:
	void BuildCar();
	UStaticMeshComponent* Part(bool bInterior, bool bExterior, UStaticMesh* Mesh, UMaterialInterface* Mat, const FVector& Loc, const FVector& Size, const FRotator& Rot = FRotator::ZeroRotator, USceneComponent* Parent = nullptr);
	/** Text on the instrument cluster (or another frame), facing the driver. Backlit text goes dark with the engine off. */
	UTextRenderComponent* Label(USceneComponent* Parent, const FVector& Loc, float Size, const FColor& Color, const FString& Text, bool bBacklit = true);
	void BuildCockpit();
	void BuildExterior();
	void BuildDial(struct FSHMeshKit& Ticks, struct FSHMeshKit& RedTicks, const FVector& Centre, float MaxValue, float MinorStep, float MajorStep, float LabelStep, float LabelScale, float RedFrom, float NumberSize);
	USceneComponent* MakeNeedle(const FVector& Centre, float Length, float Width, UMaterialInterface* NeedleMat, UMaterialInterface* CapMat);
	void UpdateGauges(float Dt);
	void SetCockpitView(bool bCockpit);

	void SimulateStep(float H, float Throttle, float Brake, float Steer, bool bDigitalSteer);
	void FollowGround(float Dt);
	void HandleImpact(const FHitResult& Hit);
	bool PredictUnavoidableCrash(FHitResult& OutHit, float& OutTime) const;

	void UpdateMicrosleep(float GameDt, float RealDt);
	void UpdateBlinks(float RealDt);
	void UpdateVision(float RealDt);
	void UpdateHead(float RealDt);
	void UpdateDashboard();
	void UpdateAudio();
	void UpdateLights();

	void StartCrash(const FHitResult& Hit, float TimeToImpact);
	void UpdateCrash(float GameDt, float RealDt);
	void OnCrashImpact(const FHitResult& Hit);
	void ClearCrash();
	ASHGameMode* GM() const;

	// --- components
	UPROPERTY(VisibleAnywhere) TObjectPtr<UBoxComponent> Body;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Chassis;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> HeadPivot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> Camera;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> WheelPivot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> WheelSpin;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USpotLightComponent> HeadlightL;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USpotLightComponent> HeadlightR;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USpotLightComponent> TailLight;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UPointLightComponent> DashLight;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USHFatigueComponent> Fatigue;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USHEngineSynth> Audio;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USHSymptoms> Symptoms;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USHRain> Rain;
	/** The driver's eyes, in the car's frame: on the left or the right, for the side of the road (BuildCar). */
	FVector EyePos = FVector(-12.f, -38.f, 117.f);
	float RoadWet = 0.f;
	float Glare = 0.f;
	float Dazzle = 0.f;
	int32 SeenWeatherSnap = -1;
	UPROPERTY() TObjectPtr<USceneCaptureComponent2D> GhostCapture;
	UPROPERTY() TObjectPtr<UTextureRenderTarget2D> GhostTarget;
	void UpdateGhost();

	UPROPERTY() TObjectPtr<UTextRenderComponent> SpeedText;
	UPROPERTY() TObjectPtr<UTextRenderComponent> RpmText;
	UPROPERTY() TObjectPtr<UTextRenderComponent> ClockText;
	UPROPERTY() TObjectPtr<UTextRenderComponent> FuelText;
	UPROPERTY() TObjectPtr<UTextRenderComponent> OdoText;
	UPROPERTY() TObjectPtr<UTextRenderComponent> GearText;
	UPROPERTY() TObjectPtr<UTextRenderComponent> TellTales;
	UPROPERTY() TObjectPtr<UTextRenderComponent> RadioText;
	UPROPERTY() TObjectPtr<USceneComponent> ClusterFrame;
	UPROPERTY() TObjectPtr<USceneComponent> SpeedNeedle;
	UPROPERTY() TObjectPtr<USceneComponent> RpmNeedle;
	UPROPERTY() TObjectPtr<USceneComponent> FuelNeedle;
	UPROPERTY() TObjectPtr<UPrimitiveComponent> LampHighBeam;
	UPROPERTY() TObjectPtr<UPrimitiveComponent> LampHeater;
	UPROPERTY() TObjectPtr<UPrimitiveComponent> LampBattery;
	UPROPERTY() TObjectPtr<UPrimitiveComponent> LampOil;
	UPROPERTY() TObjectPtr<UPrimitiveComponent> LampFuel;
	UPROPERTY() TArray<TObjectPtr<UPrimitiveComponent>> BacklitParts;   // dark with the ignition off
	UPROPERTY() TArray<TObjectPtr<UPrimitiveComponent>> InteriorParts;
	UPROPERTY() TArray<TObjectPtr<UPrimitiveComponent>> ExteriorParts;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> HeadlightLenses;
	UPROPERTY() TObjectPtr<ACameraActor> CrashCamera;
	UPROPERTY() TArray<TObjectPtr<AActor>> Debris;

	TWeakObjectPtr<ASHRoad> Road;
	FSHRoadQuery RoadInfo;
	FSHDriverInput Input;

	// --- vehicle state (SI units)
	FVector2D Velocity = FVector2D::ZeroVector;   // m/s, world
	float SpeedForward = 0.f;                     // m/s along heading
	float Yaw = 0.f;                              // deg
	float YawRate = 0.f;                          // rad/s
	float SteerSmoothed = 0.f;                    // road-wheel angle / full lock
	float SteerCommand = 0.f;                     // -1..1, keys ramped
	float RoadWheelDeg = 0.f;                     // front wheels, deg
	float SteerLockDeg = 35.f;                    // the most lock the input can ask for at this speed
	float LateralAccel = 0.f;                     // m/s^2, + = towards the right
	float LongAccel = 0.f;                        // m/s^2, + = speeding up
	// Tyres (two-axle model): slip angles, sliding, wheelspin.
	float SteerAlignDeg = 0.f;                    // where the front wheels self-align to in a slide
	float FrontSlipDeg = 0.f, RearSlipDeg = 0.f;  // tyre slip angles
	float BodySlipDeg = 0.f;                      // heading vs direction of travel; + = nose right of travel
	float RearSpin = 0.f;                         // 0..1 rear wheels spinning under power
	float TyreSlide = 0.f;                        // 0..1 how hard the tyres are sliding (squeal)
	bool bRearLocked = false, bFrontLocked = false;
	// Sprung body on its suspension (deg, deg/s; cm, cm/s).
	float BodyRoll = 0.f, BodyRollRate = 0.f;
	float BodyPitch = 0.f, BodyPitchRate = 0.f;
	float BodyHeave = 0.f;
	int32 Gear = 1;                               // -1 reverse, 1..5
	bool bManual = false;
	float Rpm = 800.f;
	float BrakeHoldTime = 0.f;
	float ThrottleApplied = 0.f;
	float Fuel = 42.f;
	float Damage = 0.f;
	float SteeringPull = 0.f;
	bool bLeftHeadlightBroken = false;
	float Odometer = 0.f;
	float VisualPitch = 0.f, VisualRoll = 0.f;
	float GroundZ = 0.f;

	bool bHighBeam = false;
	bool bHeaterOn = true;
	bool bWindowOpen = false;
	bool bResting = false;
	void UpdateRadio(float RealDt);
	void UpdateRain(float Dt);
	int32 RadioStation = -1;
	float RadioSignal = 0.f, RadioTarget = 0.f, RadioTraceTimer = 0.f;
	bool bRadioSnap = false;   // a newly tuned station locks on at once (the dial's static covers it)
	bool bParkBrake = false;
	float HandbrakeApplied = 0.f;

	// --- microsleep
	enum class EMicro : uint8 { None, Warning, FadeOut, Black, FadeIn };
	EMicro Micro = EMicro::None;
	float MicroTimer = 0.f;
	float MicroFade = 1.f;
	float MicroLost = 0.f;
	float MicroBlackReal = 0.3f;
	float MicroCooldown = 30.f;
	bool bMicroDimming = false;
	TArray<float> WarningBlinks;
	float HeldThrottle = 0.f;
	float DriftSteer = 0.f;
	int32 MicrosleepCount = 0;
	int32 DriftCount = 0;
	bool bWasOnRumble = false;

	// --- blinks / vision
	float BlinkAmount = 0.f;
	float BlackAmount = 0.f;
	float WhiteAmount = 0.f;
	float TunnelAmount = 0.f;
	float Darkness = 0.f;
	float NextBlink = 6.f;
	float BlinkTimer = -1.f;
	float BlinkDuration = 0.5f;
	float BlinkDepth = 0.f;
	float VisionTime = 0.f;
	float AlertFlash = 0.f;     // rumble strip / near miss widening
	float NightExposureEV = 2.3f;
	bool bDaylight = false;
	bool bLightsForced = false;

	// --- head
	float LookYaw = 0.f, LookPitch = 0.f, LookIdle = 0.f;
	FString ClockSlipText;
	double ClockSlipUntil = 0.0;
	FVector JoltOffset = FVector::ZeroVector;
	FVector JoltVelocity = FVector::ZeroVector;
	FVector2D HeadSway = FVector2D::ZeroVector;     // cm: the head thrown about by the car's acceleration
	FVector2D HeadSwayVel = FVector2D::ZeroVector;
	float DashTimer = 0.f;
	float SpeedNeedleAngle = -130.f, SpeedNeedleVel = 0.f;
	float RpmNeedleAngle = -130.f, RpmNeedleVel = 0.f;
	float FuelNeedleAngle = 0.f;

	// --- crash
	bool bCrashing = false;
	bool bCrashImpacted = false;
	bool bCrashFinished = false;
	float CrashReal = 0.f;
	float CrashSlowSeconds = 3.f;
	float CrashDilation = 0.15f;
	float CrashFadeStart = 3.f;
	float LeftLightKillTime = -1.f;
	float NearMissCooldown = 0.f;
};
