// Small Hours prototype - the Long Night Trial rules: master clock, run timer, laps and time controls,
// rest stop services, naps, checkpoints and resets (+10:00), crash screen, time card.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "SHTypes.h"
#include "SHGameMode.generated.h"

class ASHRoad;
class ASHCarPawn;
class ASHSkyDirector;
class ASHPhantoms;
class ASHGhost;
class ASHTraffic;
class ASHRouteRoad;
struct FSHChapter;

/** Accessibility and comfort options (outline section 15). */
USTRUCT()
struct FSHSettings
{
	GENERATED_BODY()
	UPROPERTY() float MicrosleepIntensity = 1.f;  // how dark a microsleep gets
	UPROPERTY() float TunnelIntensity = 1.f;
	UPROPERTY() float DarknessIntensity = 1.f;
	UPROPERTY() float RingingVolume = 1.f;
	UPROPERTY() float RadioVolume = 0.8f;
	UPROPERTY() bool bCameraJolts = true;
	UPROPERTY() bool bCrashFadeToBlack = false;   // photosensitivity
	UPROPERTY() bool bShortCrash = false;
	UPROPERTY() bool bHallucinations = true;      // perception slips: figures, lights, sounds
	UPROPERTY() bool bSymptoms = true;            // body symptoms: nods, heartbeat, double vision...
	UPROPERTY() int32 Weather = 0;                // 0 changing (showers and fog banks on the stage), 1 clear, 2 rain, 3 fog
	UPROPERTY() bool bGhost = true;               // the tail lights of your best run
	UPROPERTY() bool bTraffic = true;             // oncoming cars
	// Graphics (each level 0 low, 1 medium, 2 high, 3 ultra, 4 cinematic; the preset sets all five)
	UPROPERTY() int32 GfxPreset = 2;              // a level, or 5 custom
	UPROPERTY() int32 GfxResolution = 0;          // 0 automatic (holds the frame rate), 1 100%, 2 85%, 3 70%, 4 50%
	UPROPERTY() int32 GfxFrameCap = 1;            // the target frame rate: 30, 60, 90, 120, 144, 240, unlimited
	UPROPERTY() bool bVSync = false;
	UPROPERTY() bool bGfxAuto = false;            // detection picked the level, and the road check keeps adjusting it
	UPROPERTY() int32 GfxShadows = 2;
	UPROPERTY() int32 GfxTrees = 2;               // tree density, draw distance, geometry detail
	UPROPERTY() int32 GfxLighting = 2;            // global illumination and reflections (Lumen from Ultra up)
	UPROPERTY() int32 GfxEffects = 2;             // clouds, fog, shading
	UPROPERTY() int32 GfxPost = 2;                // post-processing and anti-aliasing
};

UENUM()
enum class ESHPhase : uint8
{
	Intro,
	Driving,
	Napping,
	Crash,
	CrashScreen,
	Finished
};

UENUM()
enum class ESHMenu : uint8
{
	None,
	Pause,
	Settings,
	Nap,
	Crash,
	Finish,
	Story,      // choose a story chapter
	StoryEnd,   // a chapter driven to its end
	Graphics    // graphics settings, from Settings
};

UCLASS()
class SMALLHOURS_API ASHGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ASHGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;
	virtual void Tick(float DeltaSeconds) override;

	// --- queried by the car / HUD
	double GetClock() const { return MasterClock; }
	double GetRunTime() const { return RunTime; }
	bool IsClockRunning() const { return Phase == ESHPhase::Driving || Phase == ESHPhase::Crash; }
	bool IsDrivingAllowed() const { return Phase == ESHPhase::Driving && Menu != ESHMenu::Nap; }
	float GetWorldAudioGain() const { return WorldAudioGain; }
	/** 0..1 how hard it is raining. */
	float GetRain() const { return Rain; }
	float GetFog() const { return FogAmount; }
	ASHTraffic* GetTraffic() const { return Traffic; }
	/** 0..1 water on the road: rises with the rain, dries slowly after it. */
	float GetRoadWetness() const { return RoadWetness; }
	/** Bumped when the weather jumps (a restart, a checkpoint, a teleport) rather than coming on gradually. */
	int32 GetWeatherSnapCount() const { return WeatherSnapCount; }
	/** 0 night .. 1 morning light. */
	float GetDaylight() const;
	/** The finish card's line about the best run. */
	FString GetBestText() const;
	void ShowToast(const FString& Text, float Seconds = 4.f);
	ESHPhase GetPhase() const { return Phase; }
	ESHMenu GetMenu() const { return Menu; }
	/** The frame rate and render resolution, for the graphics menu. */
	FString GetPerfLine() const;
	/** What detection found (or how to use it), for the graphics menu. */
	FString GetGraphicsNote() const;
	/** Picks the best quality level this computer can hold at the target frame rate: times the scene on screen at each
	 *  level, from Cinematic down (a few seconds), applies the first that holds, and checks it on the road. */
	void DetectGraphics();
	bool IsDetectingGraphics() const { return DetectLevel >= 0; }
	FString GetDetectText() const;
	int32 GetMenuIndex() const { return MenuIndex; }
	TArray<FString> GetMenuItems() const;
	FString GetMenuTitle() const;
	int32 GetNapMinutes() const { return NapMinutes; }
	ASHCarPawn* GetCar() const { return Car; }
	ASHRoad* GetRoad() const { return Road; }
	/** -shautotest: drives itself through fatigue stages and a crash, saving screenshots. */
	bool IsAutoTest() const { return bAutoTest; }
	/** Zen drive: an endless generated road, no clock pressure, no fatigue, no crashes. */
	bool IsZen() const { return bZen; }
	float GetZenKm() const;
	/** Story mode: a real road by day (ASHRouteRoad), one chapter of SHStory. */
	bool IsStory() const { return bStory; }
	const FSHChapter* GetChapter() const;
	ASHRouteRoad* GetRoute() const;
	/** The name of the place the car is passing (lower left of the screen), and how visible it is. */
	FString GetPlaceCaption() const { return PlaceCaption; }
	FString GetPlaceSubtitle() const { return PlaceSubtitle; }
	float GetPlaceAlpha() const;
	/** Story finish card lines. */
	FString GetStoryResult() const;
	float GetStoryBest(const FString& Route) const { const float* B = StoryBest.Find(Route); return B ? *B : 0.f; }
	bool IsAutoPilot() const { return (bAutoTest && AutoTime < AutoCrashTime) || bPhantomTest || bSymptomTest || bSymptomVideo || bLookTest || bGhostTest || bTrafficTest || bLiveTest || bRouteTest; }
	/** -shphantomtest: drives tired and shows each perception slip in turn, saving screenshots. */
	bool IsPhantomTest() const { return bPhantomTest || bSymptomTest || bSymptomVideo || bLookTest || bGhostTest || bTrafficTest || bLiveTest; }
	/** -shroutetest: the story route survey drives itself, standing still for its photographs. */
	bool IsRouteTest() const { return bRouteTest; }
	float GetAutoSpeedCap() const { return AutoSpeedCap; }
	/** Recording (-shsymptomvideo): the caption burned into the clip. */
	const FString& GetVideoCaption() const { return VideoCaption; }
	const TArray<FSHSplit>& GetSplits() const { return Splits; }
	int32 GetNapCount() const { return NapCount; }
	float GetNapSeconds() const { return NapSeconds; }
	int32 GetResets() const { return Resets; }
	float GetScreenBlack() const;
	float GetNapProgress() const;          // for the ticking clock during a nap
	bool IsNapClockVisible() const;
	bool ShouldShowTimeCard() const { return TimeCardTimer > 0.f || Phase == ESHPhase::Finished; }
	FString GetToast() const { return ToastTimer > 0.f ? Toast : FString(); }
	float GetToastAlpha() const { return FMath::Clamp(ToastTimer, 0.f, 1.f); }
	FString GetPrompt() const;
	FString GetCrashSummary() const;
	FString GetRunBreakdown() const;
	bool HasCheckpoint() const { return Checkpoint.bValid; }
	float GetIntroAlpha() const { return Phase == ESHPhase::Intro ? 1.f : FMath::Clamp(1.f - IntroFade, 0.f, 1.f); }

	// --- player actions (from the controller)
	void BeginTrial();
	/** Reload the map as a Zen drive (from the intro), or back as the trial. */
	void EnterZen();
	void LeaveZen();
	/** From the intro: the list of story chapters. */
	void OpenStoryMenu();
	void EnterStory(const FString& Route);
	void TogglePause();
	/** Zen drive: put the car back in its lane on the nearest stretch of road, stopped. */
	void ZenBackOnRoad();
	void MenuMove(int32 Delta);
	void MenuAdjust(int32 Delta);
	void MenuConfirm();
	void MenuBack();
	void RequestNapMenu();
	void RequestCoffee();
	void RequestFuel();
	void RequestCheckpoint();
	void SkipNap();
	void DebugAdvanceClock(float Minutes) { MasterClock += Minutes * 60.0; RunTime += Minutes * 60.0; }

	UPROPERTY() FSHSettings Settings;
	bool bShowDebug = false;

	/** Penalty for resetting to a checkpoint, seconds (outline 8.3). */
	UPROPERTY(EditAnywhere, Category = "Trial") float ResetPenalty = 600.f;
	/** Stage start time on the master clock (02:40): the mountain stage comes deep into the night. */
	UPROPERTY(EditAnywhere, Category = "Trial") float StartClock = 9600.f;
	/** Fatigue at the start of the stage, after the long drive from the start of the trial (0..100). */
	UPROPERTY(EditAnywhere, Category = "Trial") float StartFatigue = 35.f;
	/** Zen drives start late in the evening (23:40). */
	UPROPERTY(EditAnywhere, Category = "Zen") float ZenStartClock = 85200.f;

private:
	void EnsureWorld();
	void SetCheckpoint(const FString& Label, bool bAnnounce);
	void ResetToCheckpoint();
	void RestartTrial();
	void Quit();
	void OpenMenu(ESHMenu NewMenu);
	void CloseMenu();
	void StartNap(int32 Minutes);
	void UpdateNap(float RealDt);
	void FinishNap();
	void UpdateStage();

	UPROPERTY() TObjectPtr<ASHRoad> Road;
	UPROPERTY() TObjectPtr<ASHCarPawn> Car;
	UPROPERTY() TObjectPtr<ASHSkyDirector> Sky;
	UPROPERTY() TObjectPtr<ASHPhantoms> Phantoms;
	UPROPERTY() TObjectPtr<ASHGhost> Ghost;
	UPROPERTY() TObjectPtr<ASHTraffic> Traffic;
	float PrevBestTime = 0.f;
	bool bNewBest = false;

	ESHPhase Phase = ESHPhase::Intro;
	ESHMenu Menu = ESHMenu::None;
	int32 MenuIndex = 0;

	double MasterClock = 9600.0;
	double RunTime = 0.0;
	int32 SplitsPassed = 0;
	float LastRoadDistance = -1.f;
	TArray<FSHSplit> Splits;
	int32 NapCount = 0;
	float NapSeconds = 0.f;
	int32 Resets = 0;

	FSHCheckpoint Checkpoint;
	FSHCheckpoint StartCheckpoint;

	// Nap sequence
	int32 NapMinutes = 15;
	int32 NapActiveMinutes = 0;
	float NapTimer = 0.f;
	double NapClockApplied = 0.0;
	bool bNapApplied = false;
	bool bHasNappedBefore = false;
	float NapBlack = 0.f;
	float WorldAudioGain = 1.f;

	float IntroFade = 0.f;
	float ResetFade = 0.f;
	float TimeCardTimer = 0.f;
	FString Toast;
	float ToastTimer = 0.f;
	int32 CrashResets = 0;
	float CrashClock = 0.f;
	float CrashKm = 0.f;

	void UpdateAutoTest(float RealDt);
	void UpdateZen(float RealDt);
	void UpdateStory(float RealDt);
	void UpdateRouteTest(float RealDt);
	void SetupStoryWorld();
	bool bStory = false;
	bool bRouteTest = false;
	float AutoSpeedCap = 1e9f;
	int32 StoryChapter = INDEX_NONE;
	TArray<FString> ShownPlaces;
	TArray<TPair<FString, FString>> PlaceQueue;
	FString PlaceCaption, PlaceSubtitle;
	float PlaceTimer = 0.f;
	float StoryTime = 0.f;
	bool bStoryNewBest = false;
	float StoryPrevBest = 0.f;
	TMap<FString, float> StoryBest;
	float SavedDayOffset = 0.f;    // story mode brightness, relative to the exposure that suits the chapter's sun
	float StoryBaseEV = 2.3f;
	void UpdatePhantomTest(float RealDt);
	bool bPhantomTest = false;
	void UpdateSymptomTest(float RealDt);
	bool bSymptomTest = false;
	void UpdateSymptomVideo(float RealDt);
	void UpdateLookTest(float RealDt);
	void UpdateCarTest(float RealDt);
	void UpdateWeather(float Dt);
	void UpdateGhostTest(float RealDt);
	void UpdateTrafficTest(float RealDt);
	bool bTrafficTest = false;
	bool bTrafficVideo = false;
	bool bLiveTest = false;
	void UpdateLiveTest(float RealDt);
	void LoadSettings();
	/** Puts the graphics settings into effect: the engine's quality levels, and the few settings tuned for this game. */
	void ApplyGraphics() const;
	float TargetFps() const;
	/** While detection is in charge (bGfxAuto), on the road: steps the level down if it can't hold the target even at
	 *  its lowest resolution, or up if what this level costs on the road says the next would hold it. */
	void UpdateGraphicsCheck(float RealDt);
	bool bGfxSaved = false;         // the settings file had graphics in it (else detect on the first run)
	bool bDetectPending = false;
	float DetectDelay = 4.f;        // the first run waits for the world to build before timing it
	float GfxCheckTime = 0.f, GfxCheckLowRes = 0.f, GfxCheckShare = 0.f, GfxCheckGpu = 0.f;
	double GfxLastStepDown = -1e9;  // real seconds
	int32 GfxCheckFrames = 0;
	void ResetGraphicsCheck() { GfxCheckTime = GfxCheckLowRes = GfxCheckShare = GfxCheckGpu = 0.f; GfxCheckFrames = 0; }
	int32 DetectLevel = -1;         // the level being timed, or -1
	float DetectTimer = 0.f;
	TArray<float> DetectSamples;
	void UpdateDetect(float RealDt);
	/** Puts a level into effect at a fixed resolution and no frame limit, for timing it. */
	void ApplyDetectLevel(int32 Level);
	/** The share of the screen's pixels Cinematic may render, at most (above 1 is supersampling). */
	float MaxShare() const;
	void SaveSettings() const;
	float SavedExposure = -100.f;
	bool bGhostTest = false;
	float WeatherTarget() const;
	void SnapWeather() { bWeatherSnapPending = true; }
	float Rain = 0.f;
	float RoadWetness = 0.f;
	int32 WeatherSnapCount = 0;
	bool bWeatherSnapPending = true;
	float ForcedRain = -1.f;
	float SurfCooldown = 0.f;
	float ForcedFog = -1.f;
	float FogAmount = 0.f;
	float FogTarget() const;
	float StageKmNow() const;
	bool bLookTest = false;
	bool bCarTest = false;   // -shcartest (with -shstory): the cockpit from every look, and the car from outside
	bool bRadioSurvey = false;
	bool bSymptomVideo = false;
	bool bRadioVideo = false;
	bool bRainVideo = false;
	FString VideoCaption;
	void UpdateZenTest(float RealDt);
	bool bZen = false;
	float ZenNextKm = 10.f;
	void SpawnTestObstacle(float Distance);
	void AutoTeleport(float Distance);
	bool bAutoTest = false;
	float AutoTime = 0.f;
	int32 AutoStep = 0;
	float AutoCrashTime = 1e9f;
};
