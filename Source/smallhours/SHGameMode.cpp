#include "SHGameMode.h"
#include "SHRoad.h"
#include "SHZenRoad.h"
#include "SHRouteRoad.h"
#include "SHStory.h"
#include "RenderTimer.h"
#include "DynamicRHI.h"
#include "DynamicResolutionState.h"
#include "SHPhantoms.h"
#include "SHSymptoms.h"
#include "SHCarPawn.h"
#include "SHSkyDirector.h"
#include "SHFatigueComponent.h"
#include "SHEngineSynth.h"
#include "SHRadio.h"
#include "SHPlayerController.h"
#include "SHHUD.h"

#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "UnrealClient.h"
#include "SHAssets.h"
#include "SHRain.h"
#include "SHGhost.h"
#include "SHTraffic.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Scalability.h"
#include "RenderUtils.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "LandscapeProxy.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialParameterCollection.h"

namespace
{
	constexpr float NapFadeOut = 2.5f;
	constexpr float NapTick = 7.0f;
	constexpr float NapAlarm = 2.0f;
	constexpr float NapFadeIn = 2.0f;


	const TCHAR* AttendantLines[] = {
		TEXT("\"Long night?\"  The attendant slides the cup across."),
		TEXT("\"You're the third one through tonight.  Mind how you go.\""),
		TEXT("\"Fog's coming in off the marsh, they say.\""),
		TEXT("\"Milk's off.  Black it is.\""),
	};
}

namespace
{
	// Frame timing for the self-tests: where each frame's time goes (game thread, render thread, GPU).
	struct FSHFrameStats
	{
		double GT = 0.0, RT = 0.0, GPU = 0.0, Worst = 0.0, Res = 0.0;
		int32 N = 0;
		void Add(float Dt)
		{
			FDynamicResolutionStateInfos Infos;
			GEngine->GetDynamicResolutionCurrentStateInfos(Infos);
			Res += Infos.Status == EDynamicResolutionStatus::Enabled ? Infos.ResolutionFractionApproximations[GDynamicPrimaryResolutionFraction] : 0.f;
			GT += FPlatformTime::ToMilliseconds(GGameThreadTime);
			RT += FPlatformTime::ToMilliseconds(GRenderThreadTime);
			GPU += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
			Worst = FMath::Max(Worst, double(Dt) * 1000.0);
			++N;
		}
		FString Str() const
		{
			const double K = 1.0 / FMath::Max(N, 1);
			return FString::Printf(TEXT("game %.1f ms  render %.1f ms  gpu %.1f ms  res %.0f%%"), GT * K, RT * K, GPU * K, Res * K * 100.0);
		}
		void Reset() { *this = FSHFrameStats(); }
	};
	FSHFrameStats GFrameStats;
}

ASHGameMode::ASHGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	DefaultPawnClass = nullptr;
	PlayerControllerClass = ASHPlayerController::StaticClass();
	HUDClass = ASHHUD::StaticClass();
}

void ASHGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	bAutoTest = FParse::Param(FCommandLine::Get(), TEXT("shautotest"));
	bPhantomTest = FParse::Param(FCommandLine::Get(), TEXT("shphantomtest"));
	bSymptomTest = FParse::Param(FCommandLine::Get(), TEXT("shsymptomtest"));
	bRadioVideo = FParse::Param(FCommandLine::Get(), TEXT("shradiovideo"));
	bRainVideo = FParse::Param(FCommandLine::Get(), TEXT("shrainvideo"));
	bTrafficVideo = FParse::Param(FCommandLine::Get(), TEXT("shtrafficvideo"));
	bGhostTest = FParse::Param(FCommandLine::Get(), TEXT("shghosttest"));
	bTrafficTest = FParse::Param(FCommandLine::Get(), TEXT("shtraffictest"));
	bLiveTest = FParse::Param(FCommandLine::Get(), TEXT("shlivetest"));
	bSymptomVideo = FParse::Param(FCommandLine::Get(), TEXT("shsymptomvideo")) || bRadioVideo || bRainVideo || bTrafficVideo;
	bLookTest = FParse::Param(FCommandLine::Get(), TEXT("shlooktest"));
	bRadioSurvey = FParse::Param(FCommandLine::Get(), TEXT("shradiosurvey"));
	if (FParse::Param(FCommandLine::Get(), TEXT("shfog")) || FParse::Value(FCommandLine::Get(), TEXT("shfog="), ForcedFog))
	{
		if (ForcedFog < 0.f) ForcedFog = 0.85f;
		ForcedFog = FMath::Clamp(ForcedFog, 0.f, 1.f);
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("shrain")) || FParse::Value(FCommandLine::Get(), TEXT("shrain="), ForcedRain))
	{
		if (ForcedRain < 0.f) ForcedRain = 0.85f;
		ForcedRain = FMath::Clamp(ForcedRain, 0.f, 1.f);
	}
	if (!bAutoTest && !bPhantomTest && !bSymptomTest && !bSymptomVideo && !bLookTest && !bGhostTest && !bTrafficTest && !bLiveTest && !bRadioSurvey) LoadSettings();
	{
		// -shgfx=<0..4>: test a quality preset.
		int32 Gfx = -1;
		if (FParse::Value(FCommandLine::Get(), TEXT("shgfx="), Gfx) && Gfx >= 0 && Gfx <= 4)
		{
			Settings.GfxPreset = Settings.GfxShadows = Settings.GfxTrees = Settings.GfxLighting = Settings.GfxEffects = Settings.GfxPost = Gfx;
		}
		// -shgfxauto: as if detection had picked it (the road check adjusts it as it would after detecting).
		if (FParse::Param(FCommandLine::Get(), TEXT("shgfxauto"))) Settings.bGfxAuto = true;
	}
	ApplyGraphics();
	// The first run picks its graphics itself (test runs keep theirs, unless -shdetect asks).
	bDetectPending = FParse::Param(FCommandLine::Get(), TEXT("shdetect")) || (!bGfxSaved && !FString(FCommandLine::Get()).Contains(TEXT("-sh")));
	if (bSymptomVideo)
	{
		// Every frame is 1/30 s of game time however long it takes to save, so the clips play back
		// at the right speed.
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(1.0 / 30.0);
	}
	bZen = UGameplayStatics::HasOption(Options, TEXT("zen")) || (FParse::Param(FCommandLine::Get(), TEXT("shzen")) && !UGameplayStatics::HasOption(Options, TEXT("stage")));
	MasterClock = bZen ? ZenStartClock : StartClock;
	// Story mode: "?story=<route>" from the chapter menu, or -shstory=<route> on the command line.
	FString StoryRoute = UGameplayStatics::ParseOption(Options, TEXT("story"));
	if (StoryRoute.IsEmpty() && !UGameplayStatics::HasOption(Options, TEXT("stage")) && !UGameplayStatics::HasOption(Options, TEXT("zen")))
	{
		FParse::Value(FCommandLine::Get(), TEXT("shstory="), StoryRoute);
	}
	StoryChapter = StoryRoute.IsEmpty() ? INDEX_NONE : SHStory::Find(StoryRoute);
	if (StoryChapter != INDEX_NONE)
	{
		bStory = true;
		bZen = false;
		MasterClock = SHStory::Chapters()[StoryChapter].LocalHours * 3600.0;
		bRouteTest = FParse::Param(FCommandLine::Get(), TEXT("shroutetest"));
		bCarTest = FParse::Param(FCommandLine::Get(), TEXT("shcartest"));
	}
}

const FSHChapter* ASHGameMode::GetChapter() const
{
	return StoryChapter != INDEX_NONE ? &SHStory::Chapters()[StoryChapter] : nullptr;
}

ASHRouteRoad* ASHGameMode::GetRoute() const
{
	return Cast<ASHRouteRoad>(Road);
}

void ASHGameMode::EnsureWorld()
{
	UWorld* W = GetWorld();
	if (!Road)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		// Keep right, unless this chapter's country keeps left (the static outlives the last world: set it every time).
		ASHRoad::DriveSide = (bStory && SHStory::Chapters().IsValidIndex(StoryChapter) && SHStory::Chapters()[StoryChapter].bKeepLeft) ? -1.f : 1.f;
		if (FParse::Param(FCommandLine::Get(), TEXT("shkeepleft"))) ASHRoad::DriveSide = -1.f;   // testing
		if (bZen || bStory)
		{
			// The Zen and story roads make their own ground as they go: the stage's Landscape stays out of the way.
			for (TActorIterator<ALandscapeProxy> It(W); It; ++It)
			{
				It->SetActorHiddenInGame(true);
				It->SetActorEnableCollision(false);
			}
			if (bStory)
			{
				ASHRouteRoad* Route = W->SpawnActor<ASHRouteRoad>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
				const FSHChapter& Ch = SHStory::Chapters()[StoryChapter];
				Route->RouteId = Ch.Route;
				Route->Autumn = Ch.Autumn;
				FParse::Value(FCommandLine::Get(), TEXT("shautumn="), Route->Autumn);   // testing
				Route->AutumnA = Ch.AutumnA;
				Route->AutumnB = Ch.AutumnB;
				Route->Storm = Ch.Surf;
				Road = Route;
			}
			else
			{
				Road = W->SpawnActor<ASHZenRoad>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
			}
		}
		else
		{
			Road = W->SpawnActor<ASHRoad>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		}
		Road->Build();
		Sky = W->SpawnActor<ASHSkyDirector>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (!bZen && !bStory) Phantoms = W->SpawnActor<ASHPhantoms>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		if (!bZen && !bStory) Ghost = W->SpawnActor<ASHGhost>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		Traffic = W->SpawnActor<ASHTraffic>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		Traffic->SetRoad(Road);

	}
	if (!Car)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		const float StartDistance = Road->GetStartDistance() + 1500.f;
		const FVector Loc = Road->LocationAt(StartDistance, ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f) + FVector(0, 0, 80.f);
		Car = W->SpawnActor<ASHCarPawn>(Loc, FRotator(0, Road->YawAt(StartDistance), 0), SP);
		Car->SetRoad(Road);
		Car->GetFatigue()->AddDebug((bZen || bStory ? 0.f : StartFatigue) - Car->GetFatigue()->GetBase());
		if (bZen || bStory)
		{
			Car->bZen = true;
			Car->GetFatigue()->TestScale = 0.f;
			Car->RestoreState(Car->CaptureState());   // settle onto the road
		}

		if (bStory)
		{
			SetupStoryWorld();
		}
		else if (SavedExposure > -50.f)
		{
			Car->AdjustExposure(SavedExposure - Car->GetExposure());
		}
		StartCheckpoint = FSHCheckpoint();
		StartCheckpoint.bValid = true;
		StartCheckpoint.Car = Car->CaptureState();
		StartCheckpoint.Car.RoadSampleHint = -1;
		StartCheckpoint.Fatigue = Car->GetFatigue()->GetState();
		StartCheckpoint.MasterClock = bZen ? ZenStartClock : StartClock;
		StartCheckpoint.RunTime = 0.0;
		StartCheckpoint.Label = TEXT("Start");
		Checkpoint = StartCheckpoint;
	}
}

void ASHGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	EnsureWorld();
	if (NewPlayer && Car)
	{
		NewPlayer->Possess(Car);
		NewPlayer->SetViewTarget(Car);
	}
	if (bZen && Phase == ESHPhase::Intro)
	{
		Phase = ESHPhase::Driving;
		IntroFade = 0.f;
		ShowToast(TEXT("ZEN DRIVE  ·  an endless mountain road  ·  R  back on the road  ·  Esc  menu"), 6.f);
	}
}

// ---------------------------------------------------------------------------------------------

void ASHGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float RealDt = FMath::Min(float(FApp::GetDeltaTime()), 0.1f);

	ToastTimer = FMath::Max(0.f, ToastTimer - RealDt);
	if (bDetectPending && (DetectDelay -= RealDt) <= 0.f) { bDetectPending = false; DetectGraphics(); }
	if (IsDetectingGraphics()) UpdateDetect(RealDt);
	else if (Settings.bGfxAuto) UpdateGraphicsCheck(RealDt);
	TimeCardTimer = FMath::Max(0.f, TimeCardTimer - RealDt);
	ResetFade = FMath::Max(0.f, ResetFade - RealDt / 1.5f);
	if (Phase != ESHPhase::Intro) IntroFade = FMath::Min(1.f, IntroFade + RealDt / 2.5f);

	static bool bLoggedTick = false;
	if (!bLoggedTick) { bLoggedTick = true; UE_LOG(LogTemp, Log, TEXT("SmallHours: game mode ticking (autotest %d)"), bAutoTest ? 1 : 0); }
	if (bAutoTest) { if (bZen) UpdateZenTest(RealDt); else UpdateAutoTest(RealDt); }
	if (bPhantomTest) UpdatePhantomTest(RealDt);
	if (bSymptomTest) UpdateSymptomTest(RealDt);
	if (bSymptomVideo) UpdateSymptomVideo(RealDt);
	if (bLookTest) UpdateLookTest(RealDt);
	if (bGhostTest) UpdateGhostTest(RealDt);
	if (bTrafficTest) UpdateTrafficTest(RealDt);
	if (bLiveTest) UpdateLiveTest(RealDt);
	if (bRouteTest) UpdateRouteTest(RealDt);
	if (bCarTest) UpdateCarTest(RealDt);
	if (bRadioSurvey && Road && Car)
	{
		// Where each station can be heard along the stage: one character per 100 m, # clear, . blocked.
		bRadioSurvey = false;
		for (int32 S = 0; S < FSHRadio::NumStations; ++S)
		{
			FString Map;
			int32 Clear = 0, Count = 0;
			for (float D = 0.f; D < Road->GetRoadLength(); D += 10000.f, ++Count)
			{
				const bool bSee = ASHCarPawn::RadioLineOfSight(GetWorld(), Road->LocationAt(D, ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f) + FVector(0.f, 0.f, 140.f), S, Car);
				Map += bSee ? TEXT("#") : TEXT(".");
				Clear += bSee ? 1 : 0;
			}
			UE_LOG(LogTemp, Log, TEXT("SmallHours radio %s: %d%% clear  %s"), FSHRadio::Frequency(S), Count ? 100 * Clear / Count : 0, *Map);
		}
		Quit();
	}
	if (GetWorld()->IsPaused()) return;   // menus: the clock stops

	switch (Phase)
	{
	case ESHPhase::Intro:
		WorldAudioGain = 0.35f;
		break;
	case ESHPhase::Driving:
		WorldAudioGain = FMath::FInterpTo(WorldAudioGain, 1.f, RealDt, 2.f);
		MasterClock += DeltaSeconds;
		RunTime += DeltaSeconds;
		if (bZen) UpdateZen(RealDt); else if (bStory) UpdateStory(RealDt); else UpdateStage();
		if (Car && Car->IsCrashing())
		{
			Phase = ESHPhase::Crash;
			CloseMenu();
			CrashClock = float(MasterClock);
			CrashKm = Car->GetOdometerKm();
		}
		break;
	case ESHPhase::Crash:
		MasterClock += DeltaSeconds;
		RunTime += DeltaSeconds;
		if (Car && Car->IsCrashFinished())
		{
			Phase = ESHPhase::CrashScreen;
			OpenMenu(ESHMenu::Crash);
		}
		break;
	case ESHPhase::Napping:
		UpdateNap(RealDt);
		break;
	default:
		break;
	}

	UpdateWeather(DeltaSeconds);
	if (Traffic && Car)
	{
		const bool bLive = Phase == ESHPhase::Driving || Phase == ESHPhase::Napping || Phase == ESHPhase::Crash;
		Traffic->bScheduled = Settings.bTraffic && (!IsAutoPilot() || bLiveTest) && !bAutoTest;
		if (bLive) Traffic->UpdateTraffic(DeltaSeconds, Car, Phase == ESHPhase::Crash || Car->IsCrashing());
		Car->SetGlare(bLive ? Traffic->GetGlare() : 0.f);
		if (USHEngineSynth* A = Car->GetAudio())
		{
			A->TrafficLevel = bLive ? Traffic->GetPassLevel() : 0.f;
			A->TrafficPitch = Traffic->GetPassPitch();
			A->Horn = bLive && Traffic->IsHonking() ? 1.f : 0.f;
		}
	}
	if (Ghost && Car)
	{
		// Record this run; show the best one. The self-tests never touch the saved run.
		const bool bOnStage = Phase == ESHPhase::Driving || Phase == ESHPhase::Napping;
		if (bOnStage && (!IsAutoPilot() || bGhostTest) && !bAutoTest) Ghost->Record(float(RunTime), Car->GetActorLocation(), Car->GetActorRotation().Yaw);
		Ghost->UpdateGhost(float(RunTime), Car->GetActorLocation(), Car->GetActorForwardVector(), bOnStage && Settings.bGhost);
	}
	if (Sky)
	{
		Sky->SetRain(Rain);
		Sky->SetFog(FogAmount);
		// A Zen drive that lasts into the day stays in the late morning rather than turning back to night.
		const double SkyClock = bZen ? FMath::Min(MasterClock, 86400.0 + 11.0 * 3600.0) : MasterClock;
		Sky->UpdateSky(SkyClock, Car ? Car->GetDarkness() : 0.f, DeltaSeconds);
	}
}

void ASHGameMode::UpdateStage()
{
	// One stage, start to finish: a split at the lay-by, the finish at the time control on the descent.
	if (!Car || !Road) return;
	const float D = Car->GetRoadInfo().Distance;
	struct FPoint { float Distance; const TCHAR* Name; bool bFinish; };
	const FPoint Points[] = {
		{Road->GetRestStopCenter(), TEXT("Split  ·  lay-by"), false},
		{Road->GetFinishDistance(), TEXT("TC3  The Pass  ·  FINISH"), true},
	};
	if (LastRoadDistance >= 0.f && SplitsPassed < UE_ARRAY_COUNT(Points))
	{
		const FPoint& P = Points[SplitsPassed];
		if (LastRoadDistance < P.Distance && D >= P.Distance && D - LastRoadDistance < 5000.f)
		{
			SplitsPassed++;
			FSHSplit Split;
			Split.Name = P.Name;
			Split.RunTime = float(RunTime);
			Splits.Add(Split);
			if (P.bFinish)
			{
				PrevBestTime = Ghost ? Ghost->GetBestTime() : 0.f;
				bNewBest = Ghost && !IsAutoPilot() && !bAutoTest && Ghost->FinishRun(float(RunTime));
				Phase = ESHPhase::Finished;
				OpenMenu(ESHMenu::Finish);
			}
			else
			{
				TimeCardTimer = 8.f;
			}
		}
	}
	LastRoadDistance = D;
}

// ---------------------------------------------------------------------------------------------
// Naps (outline 7.2, 7.3)

void ASHGameMode::StartNap(int32 Minutes)
{
	if (Phantoms) Phantoms->Clear();
	Phase = ESHPhase::Napping;
	CloseMenu();
	NapActiveMinutes = Minutes;
	NapTimer = 0.f;
	NapClockApplied = 0.0;
	bNapApplied = false;
	NapBlack = 0.f;
	Car->SetResting(true);
	if (USHEngineSynth* A = Car->GetAudio())
	{
		A->RainOnRoof = FMath::FRand() < 0.5f ? 1.f : 0.f;
	}
}

void ASHGameMode::UpdateNap(float RealDt)
{
	NapTimer += RealDt;
	const float T = NapTimer;
	const float AlarmStart = NapFadeOut + NapTick;
	const float WakeEnd = AlarmStart + NapAlarm;

	if (T < NapFadeOut) NapBlack = T / NapFadeOut;
	else if (T < WakeEnd) NapBlack = 1.f;
	else NapBlack = FMath::Clamp(1.f - (T - WakeEnd) / NapFadeIn, 0.f, 1.f);

	// The dashboard clock ticks forward; the master clock (and the sky, and coffee) move with it.
	const double P = FMath::Clamp((T - NapFadeOut) / NapTick, 0.f, 1.f);
	const double Target = P * NapActiveMinutes * 60.0;
	MasterClock += Target - NapClockApplied;
	RunTime += Target - NapClockApplied;
	NapClockApplied = Target;

	USHEngineSynth* A = Car ? Car->GetAudio() : nullptr;
	if (A) A->Alarm = (T >= AlarmStart && T < WakeEnd) ? 1.f : 0.f;
	WorldAudioGain = 1.f - 0.5f * NapBlack;

	if (T >= AlarmStart && !bNapApplied)
	{
		bNapApplied = true;
		const float Rec = Car->GetFatigue()->ApplyNap(NapActiveMinutes);
		NapCount++;
		NapSeconds += NapActiveMinutes * 60.f;
		UE_LOG(LogTemp, Log, TEXT("SmallHours: napped %d min, recovered %.1f"), NapActiveMinutes, Rec);
	}
	if (T >= WakeEnd + NapFadeIn)
	{
		FinishNap();
	}
}

void ASHGameMode::FinishNap()
{
	Car->SetResting(false);
	if (USHEngineSynth* A = Car->GetAudio())
	{
		A->Alarm = 0.f;
		A->RainOnRoof = 0.f;
	}
	NapBlack = 0.f;
	bHasNappedBefore = true;
	Phase = ESHPhase::Driving;
	ShowToast(FString::Printf(TEXT("Slept %d minutes.  %s"), NapActiveMinutes, *SHTime::Clock(MasterClock)), 3.f);
}

void ASHGameMode::SkipNap()
{
	if (Phase != ESHPhase::Napping || !bHasNappedBefore) return;
	const float WakeEnd = NapFadeOut + NapTick + NapAlarm;
	if (NapTimer < WakeEnd - 0.05f) NapTimer = WakeEnd - 0.05f;
}

float ASHGameMode::GetNapProgress() const
{
	return FMath::Clamp((NapTimer - NapFadeOut) / NapTick, 0.f, 1.f);
}

bool ASHGameMode::IsNapClockVisible() const
{
	return Phase == ESHPhase::Napping && NapTimer > NapFadeOut * 0.8f && NapTimer < NapFadeOut + NapTick + NapAlarm;
}

float ASHGameMode::GetScreenBlack() const
{
	float B = FMath::Max(NapBlack, ResetFade);
	if (Phase == ESHPhase::Intro) B = 1.f;
	else B = FMath::Max(B, 1.f - IntroFade);
	return B;
}

// ---------------------------------------------------------------------------------------------
// Rest stop services and checkpoints

void ASHGameMode::BeginTrial()
{
	if (Phase != ESHPhase::Intro) return;
	Phase = ESHPhase::Driving;
	IntroFade = 0.f;
	if (bStory)
	{
		RunTime = 0.0;
		StoryTime = 0.f;
		return;
	}
	ShowToast(TEXT("LONG NIGHT TRIAL  ·  car 23  ·  start 00:30"), 5.f);
}

void ASHGameMode::EnterZen()
{
	const FString Map = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	UGameplayStatics::OpenLevel(this, FName(*Map), true, TEXT("zen"));
}

void ASHGameMode::LeaveZen()
{
	const FString Map = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	UGameplayStatics::OpenLevel(this, FName(*Map), true, TEXT("stage"));
}

// ---------------------------------------------------------------------------------------------
// Story mode

void ASHGameMode::OpenStoryMenu()
{
	if (Phase != ESHPhase::Intro && !bStory) return;
	OpenMenu(ESHMenu::Story);
	if (bStory && StoryChapter != INDEX_NONE) MenuIndex = StoryChapter;
}

void ASHGameMode::EnterStory(const FString& Route)
{
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController()) PC->SetPause(false);
	const FString Map = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	UGameplayStatics::OpenLevel(this, FName(*Map), true, FString::Printf(TEXT("story=%s"), *Route));
}

void ASHGameMode::SetupStoryWorld()
{
	const FSHChapter* C = GetChapter();
	ASHRouteRoad* Route = GetRoute();
	if (!C || !Route || !Car) return;
	// The sun where it would be over this road on that day at that time.
	float Az = 0.f, El = 45.f;
	ASHSkyDirector::SolarPosition(Route->GetOriginLat(), Route->GetOriginLon(), C->DayOfYear, C->LocalHours + C->UtcOffset, Az, El);
	// The haze lies over the water, or else a little under the lowest of the road (it thickens fast below its base).
	float Lowest = 1e9f;
	for (float D = Road->GetStartDistance(); D <= Road->GetFinishDistance(); D += 5000.f) Lowest = FMath::Min(Lowest, float(Road->LocationAt(D, 0.f).Z));
	const float Ground = Route->GetWaterLevel() > -1e8f ? FMath::Min(Route->GetWaterLevel(), Lowest - 1000.f)
		: FMath::Min(float(Road->LocationAt(Road->GetStartDistance(), 0.f).Z) - 10000.f, Lowest - 5000.f);
	if (Sky) Sky->SetDaylight(Az, El, Ground, C->Haze, C->bClouds);
	{
		// The chapter's weather; -shovercast= -shfog= -shvalley= override it for testing.
		float Overcast = C->Overcast, FogAmt = C->Fog, Valley = C->ValleyFog;
		FParse::Value(FCommandLine::Get(), TEXT("shovercast="), Overcast);
		FParse::Value(FCommandLine::Get(), TEXT("shfog="), FogAmt);
		FParse::Value(FCommandLine::Get(), TEXT("shvalley="), Valley);
		if (Sky && (Overcast > 0.f || FogAmt > 0.f || Valley > 0.f)) Sky->SetDayWeather(Overcast, FogAmt, Valley, C->ValleyFogTop * 100.f);
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours story: autumn %.2f"), Route->Autumn);
	if (C->Rain > 0.f)
	{
		// It has been raining a while: the road is soaked and the screen beaded from the start.
		Rain = C->Rain;
		RoadWetness = FMath::Min(0.6f, 0.3f + 0.5f * C->Rain);
		++WeatherSnapCount;
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours story: %s, %s  ·  sun at azimuth %.1f, elevation %.1f (day %d, %.2f h local)"), *C->Number, *C->Title, Az, El, C->DayOfYear, C->LocalHours);
	Car->SetDaylight(true);
	Car->SetLightsForced(C->bLights);
	StoryBaseEV = (Sky ? Sky->GetDayExposure() : ASHCarPawn::DefaultDayExposure) + C->ExposureOffset;
	FParse::Value(FCommandLine::Get(), TEXT("shdayev="), SavedDayOffset);   // testing: a brightness offset
	Car->AdjustExposure(StoryBaseEV + SavedDayOffset - Car->GetExposure());
	UE_LOG(LogTemp, Log, TEXT("SmallHours story: exposure %.2f EV (sun %.2f, your offset %+.2f)"), Car->GetExposure(), StoryBaseEV, SavedDayOffset);
	if (const float* B = StoryBest.Find(C->Route)) StoryPrevBest = *B;
}

void ASHGameMode::UpdateStory(float RealDt)
{
	if (!Car || !Road) return;
	USHFatigueComponent* F = Car->GetFatigue();
	if (F->GetBase() > 0.f) F->AddDebug(-F->GetBase());
	StoryTime += RealDt;
	ASHRouteRoad* Route = GetRoute();
	const FSHRoadQuery& Q = Car->GetRoadInfo();

	// The names of the places along the way, as the car reaches them.
	if (Route)
	{
		auto Offer = [&](const FString& Name, const FString& Sub)
		{
			for (const FString& Shown : ShownPlaces)
			{
				if (Shown.Contains(Name) || Name.Contains(Shown)) return;
			}
			ShownPlaces.Add(Name);
			PlaceQueue.Add(TPair<FString, FString>(Name, Sub));
		};
		for (const FSHRouteBridge& B : Route->GetBridges())
		{
			if (Q.Distance > B.D0 - 25000.f && Q.Distance < B.D0 && !B.Name.IsEmpty() && B.Name != TEXT("Bridge"))
			{
				const int32 Year = (B.Name.Contains(TEXT("Bixby")) || B.Name.Contains(TEXT("Rocky Creek"))) ? 1932 : B.Built;
				const FVector Mid = Road->LocationAt(0.5f * (B.D0 + B.D1), 0.f);
				const bool bSea = Route->WaterLevelAt(Mid.X, Mid.Y) > -1e8f && Route->DataHeight(Mid.X, Mid.Y) < Route->WaterLevelAt(Mid.X, Mid.Y);
				const FString Year_ = Year > 0 ? FString::Printf(TEXT("built %d  ·  "), Year) : FString();
				if (bSea) Offer(B.Name, FString::Printf(TEXT("%s%.0f ft long  ·  %.0f ft over the water"), *Year_, (B.D1 - B.D0) / 30.48f, (float(Road->LocationAt(0.5f * (B.D0 + B.D1), 0.f).Z) - Route->WaterLevelAt(Mid.X, Mid.Y)) / 30.48f));
				else if (B.Name.Contains(TEXT("Viaduct"))) Offer(B.Name, FString::Printf(TEXT("%s%.0f ft long, round the face of the mountain"), *Year_, (B.D1 - B.D0) / 30.48f));
				else Offer(B.Name, FString::Printf(TEXT("%s%.0f ft above the creek"), *Year_, B.Height / 30.48f));
			}
		}
		for (const FSHRouteTunnel& T : Route->GetTunnels())
		{
			if (Q.Distance > T.D0 - 15000.f && Q.Distance < T.D0) Offer(TEXT("Tunnel"), FString::Printf(TEXT("%.0f ft through the rock"), (T.D1 - T.D0) / 30.48f));
		}
		for (const FSHRoutePlace& P : Route->GetPlaces())
		{
			const bool bNear = P.Kind == TEXT("stream") || P.Kind == TEXT("viewpoint") || P.Kind == TEXT("bay") || P.Kind == TEXT("beach")
				|| P.Kind == TEXT("landmark") || (P.Kind == TEXT("glacier") && P.Offset < 400000.f)
				|| P.Kind == TEXT("bend") || P.Kind == TEXT("saddle") || P.Kind == TEXT("cliff") || (P.Kind == TEXT("tunnel") && !P.Name.IsEmpty())
				|| (P.Kind == TEXT("waterfall") && P.Offset < 80000.f)
				|| (P.Kind == TEXT("cape") && P.Offset < 150000.f) || (P.Kind == TEXT("peak") && P.Name == TEXT("Point Sur"));
			if (!bNear || Q.Distance < P.Distance - 12000.f || Q.Distance > P.Distance + 3000.f) continue;
			FString Sub;
			if (P.Kind == TEXT("stream")) Sub = TEXT("creek crossing");
			else if (P.Kind == TEXT("viewpoint")) Sub = TEXT("vista point");
			else if (P.Kind == TEXT("bay")) Sub = TEXT("on the shore below");
			else if (P.Kind == TEXT("bend")) Sub = TEXT("hairpin");
			else if (P.Kind == TEXT("landmark")) Sub = P.Name.Contains(TEXT("Vista House")) ? TEXT("Crown Point  ·  built 1918  ·  733 ft above the river") : TEXT("");
			else if (P.Kind == TEXT("glacier")) Sub = FString::Printf(TEXT("glacier  ·  %.1f mi off the road"), P.Offset / 160934.f);
			else if (P.Kind == TEXT("tunnel")) Sub = TEXT("tunnel");
			else if (P.Kind == TEXT("cliff")) Sub = P.Name.Contains(TEXT("Weeping")) ? TEXT("meltwater on the road") : TEXT("cliff");
			else if (P.Kind == TEXT("waterfall")) Sub = P.Offset < 20000.f ? TEXT("waterfall") : FString::Printf(TEXT("waterfall  ·  %.1f mi off the road"), P.Offset / 160934.f);
			else if (P.Kind == TEXT("saddle"))
			{
				const float Ft = float(Road->LocationAt(P.Distance, 0.f).Z) / 30.48f;
				Sub = FString::Printf(TEXT("elevation %s ft%s"), *FText::AsNumber(FMath::RoundToInt(Ft / 10.f) * 10).ToString(),
					P.Name.Contains(TEXT("Logan")) ? TEXT("  ·  Continental Divide") : TEXT(""));
			}
			else if (P.Kind == TEXT("cape") || P.Kind == TEXT("peak")) Sub = FString::Printf(TEXT("%.1f mi off the road"), P.Offset / 160934.f);
			Offer(P.Name, Sub);
		}
	}
	PlaceTimer = FMath::Max(0.f, PlaceTimer - RealDt);
	if (PlaceTimer <= 0.f && PlaceQueue.Num() > 0)
	{
		PlaceCaption = PlaceQueue[0].Key;
		PlaceSubtitle = PlaceQueue[0].Value;
		PlaceQueue.RemoveAt(0);
		PlaceTimer = 6.f;
	}

	// Into the water, or lost far from the road: back on the road.
	if (Route && Car->GetActorLocation().Z < Route->WaterLevelAt(Car->GetActorLocation().X, Car->GetActorLocation().Y) - 50.f)
	{
		ZenBackOnRoad();
		ShowToast(TEXT("Back on the road."), 3.f);
	}

	// The end of the drive.
	if (Q.Distance >= Road->GetFinishDistance() && FMath::Abs(Q.Lateral) < 2000.f && Phase == ESHPhase::Driving)
	{
		Phase = ESHPhase::Finished;
		const FSHChapter* C = GetChapter();
		const float T = float(RunTime);
		StoryPrevBest = C ? GetStoryBest(C->Route) : 0.f;
		bStoryNewBest = StoryPrevBest <= 0.f || T < StoryPrevBest;
		if (C && bStoryNewBest && !IsAutoPilot())
		{
			StoryBest.Add(C->Route, T);
			SaveSettings();
		}
		OpenMenu(ESHMenu::StoryEnd);
	}
}

float ASHGameMode::GetPlaceAlpha() const
{
	if (PlaceCaption.IsEmpty()) return 0.f;
	return FMath::Clamp(FMath::Min(PlaceTimer / 1.2f, (6.f - PlaceTimer) / 0.8f), 0.f, 1.f);
}

FString ASHGameMode::GetStoryResult() const
{
	const FSHChapter* C = GetChapter();
	if (!C || !Road) return FString();
	const float Miles = (Road->GetFinishDistance() - Road->GetStartDistance()) / 160934.f;
	const float T = FMath::Max(float(RunTime), 1.f);
	FString Best;
	if (bStoryNewBest && StoryPrevBest > 0.f) Best = FString::Printf(TEXT("   ·   best (was %s)"), *SHTime::Duration(StoryPrevBest));
	else if (!bStoryNewBest) Best = FString::Printf(TEXT("   ·   best %s"), *SHTime::Duration(StoryPrevBest));
	return FString::Printf(TEXT("%s  →  %s   ·   %.1f mi in %s   ·   average %.0f mph%s"), *C->From, *C->To, Miles, *SHTime::Duration(T), Miles / (T / 3600.f), *Best);
}

void ASHGameMode::UpdateRouteTest(float RealDt)
{
	// -shstory=<route> -shroutetest: stand at the start and at each named place and bridge, look around,
	// save screenshots, then drive a stretch on the autopilot and report the frame rate.
	AutoTime += RealDt;
	if (!Car || !Road) return;
	static int32 MenuShot = 0;
	if (Phase == ESHPhase::Intro && AutoTime > 1.5f && MenuShot == 0) { MenuShot = 1; OpenStoryMenu(); }
	if (Phase == ESHPhase::Intro && AutoTime > 2.2f && MenuShot == 1) { MenuShot = 2; FScreenshotRequest::RequestScreenshot(TEXT("SH_R0_menu"), true, false); }
	if (Phase == ESHPhase::Intro && AutoTime > 2.6f && MenuShot == 2) { MenuShot = 3; CloseMenu(); }
	// The graphics menu, over the view.
	if (Phase == ESHPhase::Intro && AutoTime > 2.7f && MenuShot == 3) { MenuShot = 4; OpenMenu(ESHMenu::Graphics); MenuIndex = 0; }
	if (Phase == ESHPhase::Intro && AutoTime > 3.3f && MenuShot == 4) { MenuShot = 5; FScreenshotRequest::RequestScreenshot(TEXT("SH_R0_graphics"), true, false); }
	if (Phase == ESHPhase::Intro && AutoTime > 3.6f && MenuShot == 5) { MenuShot = 6; CloseMenu(); }
	static bool bTitleShot = false;
	if (Phase == ESHPhase::Intro && AutoTime > 4.0f && !bTitleShot)
	{
		bTitleShot = true;
		FScreenshotRequest::RequestScreenshot(TEXT("SH_R0_title"), true, false);
	}
	if (Phase == ESHPhase::Intro && AutoTime > 4.6f) BeginTrial();
	if (Phase == ESHPhase::Finished)
	{
		// The last part of the survey: across the line, the end card.
		static float EndTime = 0.f;
		const float Before = EndTime;
		EndTime += RealDt;
		if (Before < 1.5f && EndTime >= 1.5f)
		{
			FScreenshotRequest::RequestScreenshot(TEXT("SH_R99_end"), true, false);
			UE_LOG(LogTemp, Log, TEXT("SmallHours routetest: finished  %s"), *GetStoryResult());
		}
		if (Before < 2.5f && EndTime >= 2.5f)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours routetest: done"));
			Quit();
		}
		return;
	}
	if (Phase != ESHPhase::Driving) return;
	struct FShot { float Distance; float Look; FString Label; float Health = -1.f, Season = -1.f; };
	static TArray<FShot> Shots;
	static int32 Index = -1;
	static float Timer = 0.f;
	static bool bShot = false;
	static float DriveStart = -1.f;
	static int32 Frames = 0;
	static float DriveTime = 0.f, Worst = 0.f;
	static bool bShotsBuilt = false;
	if (!bShotsBuilt)
	{
		bShotsBuilt = true;
		const float S0 = Road->GetStartDistance();
		Shots.Add({S0 + 1500.f, 0.f, TEXT("start")});
		Shots.Add({S0 + 1500.f, 40.f, TEXT("start_right")});
		if (ASHRouteRoad* Route = GetRoute())
		{
			for (const FSHRouteBridge& B : Route->GetBridges())
			{
				if (B.D0 < Road->GetStartDistance() || B.D0 > Road->GetFinishDistance() - 8000.f) continue;   // the run-in and run-out
				Shots.Add({B.D0 - 9000.f, 0.f, FString::Printf(TEXT("bridge_%.0f"), B.D0 / 100.f)});
				Shots.Add({B.D0 - 9000.f, 30.f, FString::Printf(TEXT("bridge_%.0f_right"), B.D0 / 100.f)});
			}
			for (const FSHRouteTunnel& T : Route->GetTunnels())
			{
				Shots.Add({T.D0 - 6000.f, 0.f, FString::Printf(TEXT("tunnel_%.0f"), T.D0 / 100.f)});
				Shots.Add({(T.D0 + T.D1) * 0.5f, 0.f, FString::Printf(TEXT("tunnel_%.0f_in"), T.D0 / 100.f)});
			}
			for (const FSHRoutePlace& P : Route->GetPlaces())
			{
				const bool bShoot = P.Kind == TEXT("viewpoint") || P.Kind == TEXT("bay") || P.Kind == TEXT("bend") || P.Kind == TEXT("cliff")
					|| P.Kind == TEXT("saddle") || P.Kind == TEXT("landmark") || P.Kind == TEXT("glacier") || (P.Kind == TEXT("waterfall") && P.Offset < 80000.f);
				if (bShoot && P.Distance > Road->GetStartDistance() && P.Distance < Road->GetFinishDistance() - 8000.f)
				{
					Shots.Add({P.Distance, 0.f, FString::Printf(TEXT("%s"), *P.Name.Replace(TEXT(" "), TEXT("")).Left(20))});
					Shots.Add({P.Distance, 42.f, FString::Printf(TEXT("%s_right"), *P.Name.Replace(TEXT(" "), TEXT("")).Left(20))});
				}
			}
		}
		Shots.Add({Road->GetFinishDistance() - 6000.f, 0.f, TEXT("finish")});
		Shots.StableSort([](const FShot& A, const FShot& B) { return A.Distance < B.Distance; });
		if (FParse::Param(FCommandLine::Get(), TEXT("shleafsweep")))
		{
			// The autumn leaves, swept at the start: the tint's strength against the scale of its patches.
			Shots.Reset();
			const float At0 = Road->GetStartDistance() + 1500.f;
			for (const FVector2f TS : {FVector2f(0.f, 1.f), FVector2f(0.6f, 1.f), FVector2f(1.f, 1.f), FVector2f(1.f, 0.1f), FVector2f(1.f, 0.01f),
				FVector2f(1.f, 0.001f), FVector2f(1.f, 10.f), FVector2f(1.4f, 1.f)})
			{
				Shots.Add({At0, 0.f, FString::Printf(TEXT("t%03d_n%g"), int32(TS.X * 100.f), TS.Y), TS.X, TS.Y});
			}
		}
		if (FParse::Param(FCommandLine::Get(), TEXT("shperf"))) Shots.Reset();   // -shperf: just the timed drive
		int32 MaxShots = 0;
		if (FParse::Value(FCommandLine::Get(), TEXT("shshots="), MaxShots) && MaxShots < Shots.Num()) Shots.SetNum(FMath::Max(MaxShots, 0));   // the first few
	}
	Timer -= RealDt;
	AutoSpeedCap = DriveStart >= 0.f ? 1e9f : 0.f;
	static float HeldLook = 0.f;
	if (DriveStart < 0.f) Car->TestLook(HeldLook);   // the view drifts back to the road when left alone
	if (DriveStart >= 0.f)
	{
		// The drive: an autopilot run over the first 3 km after the start, frame times logged.
		DriveTime += RealDt;
		++Frames;
		Worst = FMath::Max(Worst, RealDt);
		if (DriveTime > 3.f) GFrameStats.Add(RealDt);   // past the teleport hitch
		static bool bProfiled = false;
		if (!bProfiled && DriveTime > 25.f && FParse::Param(FCommandLine::Get(), TEXT("shprofilegpu")))
		{
			bProfiled = true;
			GEngine->Exec(GetWorld(), TEXT("ProfileGPU"));
		}
		if (DriveStart > 1e8f) return;   // heading for the finish line
		static float NextTrace = 0.f;
		if (DriveTime >= NextTrace)
		{
			NextTrace += 5.f;
			const FSHRoadQuery& RQ = Car->GetRoadInfo();
			UE_LOG(LogTemp, Log, TEXT("SmallHours routetest: t %.0f s  at %.0f m  lateral %.1f m  %.0f km/h  z %.1f m"), DriveTime, RQ.Distance / 100.f, RQ.Lateral / 100.f, Car->GetSpeedKmh(), Car->GetActorLocation().Z / 100.f);
		}
		if (DriveTime > 75.f || Car->GetRoadInfo().Distance > DriveStart + 300000.f)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours routetest: frame time %s"), *GFrameStats.Str());
			UE_LOG(LogTemp, Log, TEXT("SmallHours routetest: drove %.2f km in %.0f s, %.0f fps average, worst frame %.0f ms  %s"),
				(Car->GetRoadInfo().Distance - DriveStart) / 100000.f, DriveTime, Frames / FMath::Max(DriveTime, 0.01f), Worst * 1000.f,
				Cast<ASHZenRoad>(Road) ? *Cast<ASHZenRoad>(Road)->GetStats() : TEXT(""));
			// Then the finish: 250 m out, the autopilot drives across the line.
			DriveStart = 1e9f;
			AutoTeleport(Road->GetFinishDistance() - 25000.f);
		}
		return;
	}
	if (Timer > 0.f) return;
	if (Index >= 0 && Index < Shots.Num() && !bShot)
	{
		bShot = true;
		Timer = 0.3f;
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_R%d_%s_%s"), Index + 1, *GetChapter()->Route, *Shots[Index].Label), true, false);
		UE_LOG(LogTemp, Log, TEXT("SmallHours routetest: %s at %.0f m"), *Shots[Index].Label, Shots[Index].Distance / 100.f);
		return;
	}
	bShot = false;
	++Index;
	if (Index >= Shots.Num())
	{
		HeldLook = 0.f;
		Car->TestLook(0.f);
		AutoTeleport(Road->GetStartDistance() + 1500.f);
		DriveStart = Road->GetStartDistance() + 1500.f;
		return;
	}
	const FShot& S = Shots[Index];
	if (S.Health >= 0.f)
	{
		if (ASHRouteRoad* Route = GetRoute()) Route->SetLeafTint(S.Health, S.Season);
	}
	const bool bMove = Index == 0 || S.Distance != Shots[Index - 1].Distance;
	if (bMove) AutoTeleport(S.Distance);
	HeldLook = S.Look;
	Car->TestLook(S.Look);
	Timer = bMove ? 7.f : 2.5f;
}

float ASHGameMode::GetZenKm() const
{
	return Car ? Car->GetOdometerKm() : 0.f;
}

void ASHGameMode::UpdateZen(float RealDt)
{
	if (!Car) return;
	// Nothing to fight: no fatigue, a full tank, no damage.
	USHFatigueComponent* F = Car->GetFatigue();
	if (F->GetBase() > 0.f) F->AddDebug(-F->GetBase());
	if (Car->GetOdometerKm() >= ZenNextKm)
	{
		ShowToast(FString::Printf(TEXT("%.0f km  ·  %s"), ZenNextKm, *SHTime::Clock(MasterClock)), 3.f);
		ZenNextKm += 10.f;
	}
}

void ASHGameMode::ZenBackOnRoad()
{
	if ((!bZen && !bStory) || !Car || !Road || (Phase != ESHPhase::Driving && Phase != ESHPhase::Crash)) return;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController()) PC->SetPause(false);
	const FSHRoadQuery Q = Road->Query(Car->GetActorLocation(), Car->GetRoadInfo().SampleIndex);
	FSHCarState S = Car->CaptureState();
	S.Location = Road->LocationAt(Q.Distance, ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f) + FVector(0, 0, 80.f);
	S.Yaw = Road->YawAt(Q.Distance);
	S.RoadSampleHint = Q.SampleIndex;
	Car->RestoreState(S);
	CloseMenu();
	ResetFade = 1.f;
}

void ASHGameMode::RequestNapMenu()
{
	if (Phase != ESHPhase::Driving || Menu != ESHMenu::None || !Car || bStory) return;
	if (!Car->IsStopped()) return;
	if (!Car->GetRoadInfo().bInRestStop)
	{
		ShowToast(TEXT("Not here.  You can only sleep at a rest stop."), 3.f);
		return;
	}
	OpenMenu(ESHMenu::Nap);
}

void ASHGameMode::RequestCoffee()
{
	if (Phase != ESHPhase::Driving || Menu != ESHMenu::None || !Car || !Car->IsStopped() || !Car->GetRoadInfo().bInRestStop) return;
	USHFatigueComponent* F = Car->GetFatigue();
	if (F->HasPendingCoffee(MasterClock) || F->IsCoffeeActive(MasterClock))
	{
		ShowToast(TEXT("\"Another?  You've barely started the last one.\""), 4.f);
		return;
	}
	F->DrinkCoffee(MasterClock);
	MasterClock += 180.0;
	RunTime += 180.0;
	ShowToast(FString::Printf(TEXT("%s   (+3 min)"), AttendantLines[FMath::RandRange(0, UE_ARRAY_COUNT(AttendantLines) - 1)]), 5.f);
}

void ASHGameMode::RequestFuel()
{
	if (Phase != ESHPhase::Driving || Menu != ESHMenu::None || !Car || !Car->IsStopped() || !Car->GetRoadInfo().bInRestStop) return;
	const float Litres = ASHCarPawn::TankSize - Car->GetFuel();
	if (Litres < 1.f)
	{
		ShowToast(TEXT("The tank is full."), 2.f);
		return;
	}
	const float Secs = 30.f + Litres * 2.f;
	MasterClock += Secs;
	RunTime += Secs;
	Car->Refuel();
	ShowToast(FString::Printf(TEXT("Filled up: %.1f L   (+%d:%02d)"), Litres, int32(Secs) / 60, int32(Secs) % 60), 4.f);
}

void ASHGameMode::RequestCheckpoint()
{
	if (Phase != ESHPhase::Driving || Menu != ESHMenu::None || !Car || bZen || bStory) return;
	if (!Car->IsStopped())
	{
		ShowToast(TEXT("Stop the car to set a checkpoint."), 2.5f);
		return;
	}
	SetCheckpoint(Car->GetRoadInfo().bInRestStop ? TEXT("Lay-by") : TEXT("Roadside"), true);
}

void ASHGameMode::SetCheckpoint(const FString& Label, bool bAnnounce)
{
	if (!Car) return;
	Checkpoint.bValid = true;
	Checkpoint.Car = Car->CaptureState();
	Checkpoint.Fatigue = Car->GetFatigue()->GetState();
	Checkpoint.MasterClock = MasterClock;
	Checkpoint.RunTime = RunTime;
	Checkpoint.SplitsPassed = SplitsPassed;
	Checkpoint.Splits = Splits;
	Checkpoint.NapCount = NapCount;
	Checkpoint.NapSeconds = NapSeconds;
	Checkpoint.Label = Label;
	if (bAnnounce)
	{
		ShowToast(FString::Printf(TEXT("Checkpoint set  ·  %s  ·  %s"), *Label, *SHTime::Clock(MasterClock)), 3.f);
	}
}

void ASHGameMode::ResetToCheckpoint()
{
	if (!Checkpoint.bValid || !Car) return;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController()) PC->SetPause(false);
	if (Phantoms) Phantoms->Clear();
	SnapWeather();
	if (Ghost) Ghost->TruncateRecording(float(Checkpoint.RunTime));
	if (Traffic) Traffic->ResetTraffic();
	Car->RestoreState(Checkpoint.Car);
	Car->GetFatigue()->SetState(Checkpoint.Fatigue);
	MasterClock = Checkpoint.MasterClock + ResetPenalty;   // the world moves on: dawn gets closer
	RunTime = Checkpoint.RunTime + ResetPenalty;
	SplitsPassed = Checkpoint.SplitsPassed;
	Splits = Checkpoint.Splits;
	NapCount = Checkpoint.NapCount;
	NapSeconds = Checkpoint.NapSeconds;
	Resets++;
	LastRoadDistance = -1.f;
	Phase = ESHPhase::Driving;
	CloseMenu();
	ResetFade = 1.f;
	ShowToast(FString::Printf(TEXT("Reset to checkpoint  ·  %s  ·  +10:00"), *Checkpoint.Label), 4.f);
}

void ASHGameMode::RestartTrial()
{
	if (!Car) return;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController()) PC->SetPause(false);
	if (Phantoms) Phantoms->Clear();
	SnapWeather();
	if (Ghost) Ghost->ResetRecording();
	if (Traffic) Traffic->ResetTraffic();
	bNewBest = false;
	Car->RestoreState(StartCheckpoint.Car);
	Car->GetFatigue()->SetState(StartCheckpoint.Fatigue);
	Car->Refuel();
	Car->ResetStats();
	MasterClock = StartClock;
	RunTime = 0.0;
	SplitsPassed = 0;
	Splits.Reset();
	NapCount = 0;
	NapSeconds = 0.f;
	Resets = 0;
	LastRoadDistance = -1.f;
	Checkpoint = StartCheckpoint;
	TimeCardTimer = 0.f;
	Phase = ESHPhase::Intro;
	IntroFade = 0.f;
	CloseMenu();
}

void ASHGameMode::Quit()
{
	UKismetSystemLibrary::QuitGame(this, GetWorld()->GetFirstPlayerController(), EQuitPreference::Quit, false);
}

void ASHGameMode::ShowToast(const FString& Text, float Seconds)
{
	Toast = Text;
	ToastTimer = Seconds;
}

// ---------------------------------------------------------------------------------------------
// Menus

void ASHGameMode::OpenMenu(ESHMenu NewMenu)
{
	Menu = NewMenu;
	MenuIndex = 0;
	const bool bPause = (NewMenu == ESHMenu::Pause || NewMenu == ESHMenu::Settings || NewMenu == ESHMenu::Graphics || NewMenu == ESHMenu::Crash) && Phase != ESHPhase::Intro;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		PC->SetPause(bPause);
	}
}

void ASHGameMode::CloseMenu()
{
	Menu = ESHMenu::None;
	MenuIndex = 0;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		PC->SetPause(false);
	}
}

void ASHGameMode::TogglePause()
{
	if (Phase == ESHPhase::CrashScreen || Phase == ESHPhase::Finished) return;
	if (Menu == ESHMenu::Story) { CloseMenu(); return; }
	if (Menu == ESHMenu::None && (Phase == ESHPhase::Driving || Phase == ESHPhase::Napping || Phase == ESHPhase::Intro)) OpenMenu(ESHMenu::Pause);
	else if (Menu == ESHMenu::Graphics) { SaveSettings(); Menu = ESHMenu::Settings; MenuIndex = 15; }
	else if (Menu == ESHMenu::Pause || Menu == ESHMenu::Settings || Menu == ESHMenu::Nap) CloseMenu();
}

FString ASHGameMode::GetMenuTitle() const
{
	switch (Menu)
	{
	case ESHMenu::Pause: return TEXT("PAUSED");
	case ESHMenu::Settings: return TEXT("SETTINGS");
	case ESHMenu::Graphics: return TEXT("GRAPHICS");
	case ESHMenu::Nap: return TEXT("SLEEP");
	case ESHMenu::Crash: return GetCrashSummary();
	case ESHMenu::Finish: return TEXT("");
	case ESHMenu::Story: return TEXT("STORY  ·  real roads by day");
	default: return TEXT("");
	}
}

TArray<FString> ASHGameMode::GetMenuItems() const
{
	auto Pct = [](float V) { return FString::Printf(TEXT("%d%%"), FMath::RoundToInt(V * 100.f)); };
	switch (Menu)
	{
	case ESHMenu::Pause:
		if (bZen)
		{
			return {TEXT("Resume"), TEXT("Back on the road  (R)"), FString::Printf(TEXT("Time of day   <  %s  >"), *SHTime::Clock(MasterClock)), TEXT("Settings"), TEXT("Leave Zen drive (back to the trial)"), TEXT("Quit")};
		}
		if (bStory)
		{
			return {TEXT("Resume"), TEXT("Back on the road  (R)"), TEXT("Restart chapter"), TEXT("Settings"), TEXT("Chapters"), TEXT("Leave story mode (back to the trial)"), TEXT("Quit")};
		}
		return {TEXT("Resume"), TEXT("Reset to checkpoint (+10:00)"), TEXT("Restart trial"), TEXT("Settings"), TEXT("Quit")};
	case ESHMenu::Settings:
		return {
			FString::Printf(TEXT("Microsleep darkness   <  %s  >"), *Pct(Settings.MicrosleepIntensity)),
			FString::Printf(TEXT("Tunnel vision   <  %s  >"), *Pct(Settings.TunnelIntensity)),
			FString::Printf(TEXT("Darkness beyond the lights   <  %s  >"), *Pct(Settings.DarknessIntensity)),
			FString::Printf(TEXT("Ringing volume   <  %s  >"), *Pct(Settings.RingingVolume)),
			FString::Printf(TEXT("Radio volume   <  %s  >"), *Pct(Settings.RadioVolume)),
			FString::Printf(TEXT("Camera jolts   <  %s  >"), Settings.bCameraJolts ? TEXT("On") : TEXT("Off")),
			FString::Printf(TEXT("Crash fade   <  %s  >"), Settings.bCrashFadeToBlack ? TEXT("Black") : TEXT("White")),
			FString::Printf(TEXT("Crash slow motion   <  %s  >"), Settings.bShortCrash ? TEXT("Short") : TEXT("Full")),
			FString::Printf(TEXT("Seeing things (figures, lights, sounds)   <  %s  >"), Settings.bHallucinations ? TEXT("On") : TEXT("Off")),
			FString::Printf(TEXT("Body symptoms (nods, heartbeat, double vision)   <  %s  >"), Settings.bSymptoms ? TEXT("On") : TEXT("Off")),
			FString::Printf(TEXT("Brightness   <  %+.2f EV  >"), Car ? Car->GetExposure() : 0.f),
			FString::Printf(TEXT("Weather   <  %s  >"), Settings.Weather == 1 ? TEXT("Clear") : Settings.Weather == 2 ? TEXT("Rain") : Settings.Weather == 3 ? TEXT("Fog") : TEXT("Changing")),
			FString::Printf(TEXT("Ghost of your best run   <  %s  >"), Settings.bGhost ? TEXT("On") : TEXT("Off")),
			FString::Printf(TEXT("Oncoming traffic   <  %s  >"), Settings.bTraffic ? TEXT("On") : TEXT("Off")),
			FString::Printf(TEXT("Fatigue speed (testing)   <  %.0fx  >"), Car ? Car->GetFatigue()->TestScale : 1.f),
			TEXT("Graphics"),
			TEXT("Back")};
	case ESHMenu::Graphics:
	{
		static const TCHAR* Levels[] = {TEXT("Low"), TEXT("Medium"), TEXT("High"), TEXT("Ultra"), TEXT("Cinematic"), TEXT("Custom")};
		static const TCHAR* Res[] = {TEXT("Automatic (holds the frame rate)"), TEXT("100%"), TEXT("85%"), TEXT("70%"), TEXT("50%")};
		static const TCHAR* Targets[] = {TEXT("30 fps"), TEXT("60 fps"), TEXT("90 fps"), TEXT("120 fps"), TEXT("144 fps"), TEXT("240 fps"), TEXT("Unlimited")};
		auto L = [](int32 V) { return Levels[FMath::Clamp(V, 0, 5)]; };
		return {
			TEXT("Detect best settings for this computer"),
			FString::Printf(TEXT("Quality   <  %s  >"), L(Settings.GfxPreset)),
			FString::Printf(TEXT("Resolution   <  %s  >"), Res[FMath::Clamp(Settings.GfxResolution, 0, 4)]),
			FString::Printf(TEXT("Target frame rate   <  %s  >"), Targets[FMath::Clamp(Settings.GfxFrameCap, 0, 6)]),
			FString::Printf(TEXT("VSync   <  %s  >"), Settings.bVSync ? TEXT("On") : TEXT("Off")),
			FString::Printf(TEXT("Shadows   <  %s  >"), L(Settings.GfxShadows)),
			FString::Printf(TEXT("Trees and draw distance   <  %s  >"), L(Settings.GfxTrees)),
			FString::Printf(TEXT("Lighting (global illumination, reflections)   <  %s  >"), L(Settings.GfxLighting)),
			FString::Printf(TEXT("Effects (clouds, fog, shading)   <  %s  >"), L(Settings.GfxEffects)),
			FString::Printf(TEXT("Post-processing and anti-aliasing   <  %s  >"), L(Settings.GfxPost)),
			TEXT("Back")};
	}
	case ESHMenu::Nap:
		return {FString::Printf(TEXT("<   %d minutes   >"), NapMinutes), TEXT("Sleep"), TEXT("Not now")};
	case ESHMenu::Crash:
		return {TEXT("Reset to checkpoint (+10:00)"), TEXT("Restart trial"), TEXT("Quit")};
	case ESHMenu::Finish:
		return {TEXT("Restart trial"), TEXT("Quit")};
	case ESHMenu::Story:
	{
		TArray<FString> Items;
		for (const FSHChapter& C : SHStory::Chapters())
		{
			const float Best = GetStoryBest(C.Route);
			Items.Add(FString::Printf(TEXT("%s  ·  %s  ·  %s  →  %s  ·  difficulty %d%s"), *C.Number, *C.Title, *C.From, *C.To, C.Difficulty,
				Best > 0.f ? *FString::Printf(TEXT("   (best %s)"), *SHTime::Duration(Best)) : TEXT("")));
		}
		Items.Add(TEXT("Back"));
		return Items;
	}
	case ESHMenu::StoryEnd:
	{
		TArray<FString> Items;
		if (StoryChapter + 1 < SHStory::Chapters().Num())
		{
			const FSHChapter& Next = SHStory::Chapters()[StoryChapter + 1];
			Items.Add(FString::Printf(TEXT("Next:  %s  ·  %s"), *Next.Number, *Next.Title));
		}
		Items.Add(TEXT("Drive it again"));
		Items.Add(TEXT("Chapters"));
		Items.Add(TEXT("Back to the night trial"));
		Items.Add(TEXT("Quit"));
		return Items;
	}
	default:
		return {};
	}
}

void ASHGameMode::MenuMove(int32 Delta)
{
	const int32 N = GetMenuItems().Num();
	if (N > 0) MenuIndex = (MenuIndex + Delta + N) % N;
}

void ASHGameMode::MenuAdjust(int32 Delta)
{
	if (IsDetectingGraphics()) return;   // it is trying each level in turn
	auto Step = [Delta](float& V, float Lo, float Hi, float S) { V = FMath::Clamp(V + Delta * S, Lo, Hi); };
	if (Menu == ESHMenu::Pause && bZen && MenuIndex == 2)
	{
		// Half an hour at a time, between late evening and the morning.
		const double Min = ZenStartClock - 2.0 * 3600.0, Max = 86400.0 + 10.0 * 3600.0;
		MasterClock = FMath::Clamp(FMath::RoundToDouble(MasterClock / 1800.0) * 1800.0 + Delta * 1800.0, Min, Max);
	}
	else if (Menu == ESHMenu::Nap && MenuIndex == 0)
	{
		NapMinutes = FMath::Clamp(NapMinutes + Delta * 5, 5, 30);
	}
	else if (Menu == ESHMenu::Settings)
	{
		switch (MenuIndex)
		{
		case 0: Step(Settings.MicrosleepIntensity, 0.2f, 1.f, 0.2f); break;
		case 1: Step(Settings.TunnelIntensity, 0.f, 1.f, 0.25f); break;
		case 2: Step(Settings.DarknessIntensity, 0.f, 1.f, 0.25f); break;
		case 3: Step(Settings.RingingVolume, 0.f, 1.f, 0.25f); break;
		case 4: Step(Settings.RadioVolume, 0.f, 1.f, 0.1f); break;
		case 5: Settings.bCameraJolts = !Settings.bCameraJolts; break;
		case 6: Settings.bCrashFadeToBlack = !Settings.bCrashFadeToBlack; break;
		case 7: Settings.bShortCrash = !Settings.bShortCrash; break;
		case 8: Settings.bHallucinations = !Settings.bHallucinations; break;
		case 9: Settings.bSymptoms = !Settings.bSymptoms; break;
		case 10: if (Car) Car->AdjustExposure(Delta * 0.25f); break;
		case 11: Settings.Weather = (Settings.Weather + Delta + 4) % 4; break;
		case 12: Settings.bGhost = !Settings.bGhost; break;
		case 13: Settings.bTraffic = !Settings.bTraffic; break;
		case 14:
			if (Car)
			{
				static const float Scales[] = {1.f, 2.f, 5.f, 10.f, 20.f};
				float& S = Car->GetFatigue()->TestScale;
				int32 Idx = 0;
				for (int32 I = 0; I < 5; ++I) if (FMath::IsNearlyEqual(S, Scales[I])) Idx = I;
				S = Scales[FMath::Clamp(Idx + Delta, 0, 4)];
			}
			break;
		default: break;
		}
	}
	else if (Menu == ESHMenu::Graphics)
	{
		FSHSettings& S = Settings;
		auto Level = [Delta](int32& V) { V = FMath::Clamp(V + Delta, 0, 4); };
		switch (MenuIndex)
		{
		case 1:
			S.GfxPreset = (S.GfxPreset >= 5 ? 2 : FMath::Clamp(S.GfxPreset + Delta, 0, 4));
			S.GfxShadows = S.GfxTrees = S.GfxLighting = S.GfxEffects = S.GfxPost = S.GfxPreset;
			break;
		case 2: S.GfxResolution = (S.GfxResolution + Delta + 5) % 5; break;
		case 3: S.GfxFrameCap = (S.GfxFrameCap + Delta + 7) % 7; break;
		case 4: S.bVSync = !S.bVSync; break;
		case 5: Level(S.GfxShadows); break;
		case 6: Level(S.GfxTrees); break;
		case 7: Level(S.GfxLighting); break;
		case 8: Level(S.GfxEffects); break;
		case 9: Level(S.GfxPost); break;
		default: return;
		}
		if (MenuIndex != 3 && MenuIndex != 4) S.bGfxAuto = false;   // the player's own choice from here on (a new target, detection follows)
		ResetGraphicsCheck();
		if (MenuIndex >= 5)
		{
			const bool bSame = S.GfxShadows == S.GfxTrees && S.GfxTrees == S.GfxLighting && S.GfxLighting == S.GfxEffects && S.GfxEffects == S.GfxPost;
			S.GfxPreset = bSame ? S.GfxShadows : 5;
		}
		ApplyGraphics();
	}
}

namespace
{
	// What each level costs, measured on the Mac it was tuned on (an Apple M6) in the heaviest forest (the Blue Ridge):
	// GPU ms at 1920 x 1080 = Fixed + PerPixel x the share of the pixels rendered. Detection times the scene on the
	// player's own computer; this only says how a level's time splits between the fixed part and the part that
	// shrinks with resolution, and gives the README's table. (Measured at 100% and 50% of the screen: Low 14.2 / 7.3
	// ms, Medium 19.2 / 9.3, High 23.7 / 11.7, Ultra 37.3 / 18.6, Cinematic 41.7 / 21.5.)
	struct FLevelCost { float Fixed, PerPixel; };
	constexpr FLevelCost LevelCost[] = {{5.0f, 9.2f}, {6.0f, 13.2f}, {7.7f, 16.0f}, {12.4f, 24.9f}, {14.8f, 26.9f}};
	constexpr float MeasurePct = 70.f;           // detection times each level at this resolution
	const TCHAR* LevelNames[] = {TEXT("Low"), TEXT("Medium"), TEXT("High"), TEXT("Ultra"), TEXT("Cinematic")};
	// The least of the screen a level should need to hold the target: 60% (0.36 of the pixels), or half of a 4K screen,
	// which TSR upscales well. Below that the next level down, sharper, looks better.
	float MinShareFor(float Pixels1080) { return Pixels1080 > 3.f ? 0.25f : 0.36f; }
	float ScreenPixels1080()
	{
		const FIntPoint Size = (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport) ? GEngine->GameViewport->Viewport->GetSizeXY() : FIntPoint(1920, 1080);
		return FMath::Max(0.1f, float(Size.X) * float(Size.Y) / (1920.f * 1080.f));
	}
}

void ASHGameMode::ApplyGraphics() const
{
	const FSHSettings& S = Settings;
	const int32 Sh = FMath::Clamp(S.GfxShadows, 0, 4), Tr = FMath::Clamp(S.GfxTrees, 0, 4), Lt = FMath::Clamp(S.GfxLighting, 0, 4),
		Fx = FMath::Clamp(S.GfxEffects, 0, 4), Pp = FMath::Clamp(S.GfxPost, 0, 4);
	// The engine's quality levels (0 low .. 3 epic, 4 cinematic): Low here is the engine's Medium (its Low turns the
	// sun's shadows and the clouds off), High and Ultra its Epic, Cinematic its Cinematic.
	static const int32 EngineLevel[] = {1, 2, 3, 3, 4};
	Scalability::FQualityLevels Q = Scalability::GetQualityLevels();
	const Scalability::FQualityLevels Was = Q;
	Q.ShadowQuality = EngineLevel[Sh];
	Q.FoliageQuality = Q.ViewDistanceQuality = EngineLevel[Tr];
	// (The engine's cinematic GI doubles Lumen's radiance cache for little to see on a moving road: Epic's is used.)
	Q.GlobalIlluminationQuality = FMath::Min(EngineLevel[Lt], 3);
	Q.ReflectionQuality = EngineLevel[Lt];
	Q.EffectsQuality = Q.ShadingQuality = EngineLevel[Fx];
	Q.PostProcessQuality = Q.AntiAliasingQuality = EngineLevel[Pp];
	Q.TextureQuality = 3;
	if (!(Q == Was)) Scalability::SetQualityLevels(Q);
	auto Set = [](const TCHAR* Name, float V)
	{
		if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(Name)) C->Set(V, ECVF_SetByCode);
	};
	// The sun's virtual shadow map: coarser pages cost less (1.5 was tuned for 60 fps in the forest).
	static const float VsmBias[] = {3.f, 2.f, 1.5f, 0.5f, 0.f};
	Set(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional"), VsmBias[Sh]);
	// How far out the sun's shadows reach: the clipmap's last level covers 2^n cm (18: 2.6 km, 19: 5.2 km;
	// the engine's 22 is 42 km). Past it the mountains still shade their own far sides, but cast nothing.
	static const float LastLevel[] = {18.f, 19.f, 19.f, 22.f, 22.f};
	Set(TEXT("r.Shadow.Virtual.Clipmap.LastLevel"), LastLevel[Sh]);
	// Trees: Nanite's triangle size (rasterizing the forest is the biggest cost of a frame), the share of the
	// trees planted and how far they draw. The last two take effect as new road is built.
	static const float Edge[] = {5.f, 3.f, 2.f, 1.f, 1.f};
	Set(TEXT("r.Nanite.MaxPixelsPerEdge"), Edge[Tr]);
	static const float Density[] = {0.4f, 0.7f, 1.f, 1.f, 1.f};
	static const float CullM[] = {1000.f, 2200.f, 0.f, 0.f, 0.f};
	ASHZenRoad::GTreeDensity = Density[Tr];
	ASHZenRoad::GTreeCullCm = CullM[Tr] * 100.f;
	// Lighting. Up to High: the sky light with ambient occlusion, and screen-space reflections. Ultra and Cinematic:
	// Lumen, which bounces the light and shades the sky: the forest darkens under its canopy, the cockpit is lit
	// through its windows, and the paint and glass reflect what is around them. It traces in hardware where the Mac
	// can (that sees the road and ground built at runtime, which have no distance fields). Cinematic lights each
	// reflection's hit in full (paint, glass, mirrors, wet road) instead of from Lumen's cache.
	const bool bLumen = Lt >= 3 && IsRayTracingEnabled();   // without ray tracing Lumen can't see the runtime-built ground
	Set(TEXT("r.DynamicGlobalIlluminationMethod"), bLumen ? 1.f : 0.f);
	Set(TEXT("r.ReflectionMethod"), bLumen ? 1.f : 2.f);
	Set(TEXT("r.Lumen.HardwareRayTracing"), 1.f);
	Set(TEXT("r.Lumen.HardwareRayTracing.LightingMode"), Lt >= 4 ? 2.f : 0.f);
	// Volumetric fog (the night's fog banks and the headlight shafts in them): its grid.
	static const float FogCell[] = {16.f, 16.f, 12.f, 8.f, 6.f}, FogSlices[] = {48.f, 64.f, 96.f, 128.f, 128.f};
	Set(TEXT("r.VolumetricFog.GridPixelSize"), FogCell[Fx]);
	Set(TEXT("r.VolumetricFog.GridSizeZ"), FogSlices[Fx]);
	// Frame rate and resolution. The target frame rate is held two ways: automatic resolution renders fewer pixels
	// when a frame runs long, and the frame rate is capped at it (Unlimited holds 60 and caps nothing). Each level has
	// a floor it won't go below (Low's is a third of the screen, upscaled, for slow graphics cards) and Cinematic may
	// go above the screen's resolution when there's time to spare. The route tests measure, so they run uncapped.
	const bool bMeasuring = FParse::Param(FCommandLine::Get(), TEXT("shroutetest")) || FParse::Param(FCommandLine::Get(), TEXT("shperf"))
		|| FParse::Param(FCommandLine::Get(), TEXT("shautotest"));
	const float Target = TargetFps();
	const float Cap = (bMeasuring || S.GfxFrameCap >= 6) ? 0.f : Target;
	Set(TEXT("t.MaxFPS"), Cap);
	Set(TEXT("r.VSync"), (S.bVSync && !bMeasuring) ? 1.f : 0.f);
	Set(TEXT("r.DynamicRes.FrameTimeBudget"), 1000.f / Target);
	const int32 Overall = S.GfxPreset <= 4 ? S.GfxPreset : FMath::RoundToInt((Sh + Tr + Lt + Fx + Pp) / 5.f);
	static const float MinPct[] = {33.f, 50.f, 50.f, 50.f, 60.f};
	const float MaxPct[] = {100.f, 100.f, 100.f, 100.f, FMath::Sqrt(MaxShare()) * 100.f};
	static const float Pct[] = {100.f, 100.f, 85.f, 70.f, 50.f};
	const int32 R = FMath::Clamp(S.GfxResolution, 0, 4);
	Set(TEXT("r.DynamicRes.OperationMode"), R == 0 ? 2.f : 0.f);
	Set(TEXT("r.DynamicRes.MinScreenPercentage"), MinPct[Overall]);
	Set(TEXT("r.DynamicRes.MaxScreenPercentage"), MaxPct[Overall]);
	Set(TEXT("r.ScreenPercentage"), Pct[R]);
	UE_LOG(LogTemp, Log, TEXT("SmallHours graphics: shadows %d, trees %d, lighting %d%s, effects %d, post %d, resolution %s, limit %s, vsync %s"),
		Sh, Tr, Lt, (Lt >= 3 && !bLumen) ? TEXT(" (no ray tracing: no Lumen)") : TEXT(""), Fx, Pp, R == 0 ? *FString::Printf(TEXT("auto (%.0f fps, %.0f-%.0f%%)"), Target, MinPct[Overall], MaxPct[Overall]) : *FString::Printf(TEXT("%.0f%%"), Pct[R]),
		Cap > 0.f ? *FString::Printf(TEXT("%.0f"), Cap) : TEXT("none"), S.bVSync ? TEXT("on") : TEXT("off"));
}

float ASHGameMode::TargetFps() const
{
	float Fps = 0.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("shtarget="), Fps) && Fps >= 20.f) return Fps;   // tests
	static const float Targets[] = {30.f, 60.f, 90.f, 120.f, 144.f, 240.f, 60.f};
	return Targets[FMath::Clamp(Settings.GfxFrameCap, 0, 6)];
}

float ASHGameMode::MaxShare() const
{
	// Up to 150% resolution (TSR supersampling) on screens up to 1440p, no more than a 4K frame's pixels. Automatic
	// resolution keeps its buffers at this size, so it is kept to what the fastest graphics cards can use.
	return FMath::Clamp(4.f / ScreenPixels1080(), 1.f, 2.25f);
}

void ASHGameMode::ApplyDetectLevel(int32 Level)
{
	FSHSettings& S = Settings;
	S.GfxPreset = S.GfxShadows = S.GfxTrees = S.GfxLighting = S.GfxEffects = S.GfxPost = Level;
	ApplyGraphics();
	IConsoleManager& CM = IConsoleManager::Get();
	auto Set = [&CM](const TCHAR* Name, float V) { if (IConsoleVariable* C = CM.FindConsoleVariable(Name)) C->Set(V, ECVF_SetByCode); };
	Set(TEXT("r.DynamicRes.OperationMode"), 0.f);
	Set(TEXT("r.ScreenPercentage"), MeasurePct);
	Set(TEXT("t.MaxFPS"), 0.f);
	Set(TEXT("r.VSync"), 0.f);
	DetectLevel = Level;
	DetectTimer = 0.f;
	DetectSamples.Reset();
}

void ASHGameMode::DetectGraphics()
{
	if (IsDetectingGraphics()) return;
	ApplyDetectLevel(IsRayTracingEnabled() ? 4 : 2);   // Ultra and Cinematic need ray tracing (Lumen)
	UE_LOG(LogTemp, Log, TEXT("SmallHours detect: timing the scene at %.0f fps, from %s down"), TargetFps(), LevelNames[DetectLevel]);
}

void ASHGameMode::UpdateDetect(float RealDt)
{
	// Let each level settle (Lumen gathers its lighting, the first frames compile), then take the GPU's time per frame
	// for a moment. The median: a hitch or two doesn't count. From that and how the level's time splits (LevelCost),
	// work out the share of the screen it can render and still hold the target with a tenth to spare.
	DetectTimer += RealDt;
	if (DetectTimer < 0.7f) return;
	float Ms = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
	if (Ms <= 0.f) Ms = FApp::GetDeltaTime() * 1000.f;   // no GPU timer: the frame time (no limit is set while timing)
	DetectSamples.Add(Ms);
	if (bRouteTest && DetectSamples.Num() == 1 && DetectLevel == 2) FScreenshotRequest::RequestScreenshot(TEXT("SH_R0_detect"), true, false);
	if (DetectTimer < 1.6f || DetectSamples.Num() < 6) return;
	DetectSamples.Sort();
	float Gpu = DetectSamples[DetectSamples.Num() / 2];
	float Scale = 1.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("shgpuscale="), Scale) && Scale > 0.f) Gpu /= Scale;   // tests: pretend to be a faster or slower GPU
	const int32 L = DetectLevel;
	const float Pixels = ScreenPixels1080(), M = FMath::Square(MeasurePct / 100.f);
	const float RefFixed = LevelCost[L].Fixed, RefPix = LevelCost[L].PerPixel * Pixels * M;
	const float Fixed = Gpu * RefFixed / (RefFixed + RefPix), PerShare = (Gpu - Fixed) / M;   // ms for the whole screen
	const float Budget = 1000.f / TargetFps() * 0.9f;
	const float Share = (Budget - Fixed) / FMath::Max(0.01f, PerShare);
	const bool bHolds = Share >= MinShareFor(Pixels);
	UE_LOG(LogTemp, Log, TEXT("SmallHours detect: %s takes %.1f ms at %.0f%% (%d frames): it could render %.0f%% of the screen at %.0f fps%s"),
		LevelNames[L], Gpu, MeasurePct, DetectSamples.Num(), FMath::Sqrt(FMath::Max(Share, 0.f)) * 100.f, TargetFps(), bHolds ? TEXT(": chosen") : TEXT(""));
	if (!bHolds && L > 0) { ApplyDetectLevel(L - 1); return; }

	FSHSettings& S = Settings;
	DetectLevel = -1;
	S.GfxPreset = S.GfxShadows = S.GfxTrees = S.GfxLighting = S.GfxEffects = S.GfxPost = L;
	S.GfxResolution = 0;
	ApplyGraphics();
	S.bGfxAuto = true;
	ResetGraphicsCheck();
	GfxLastStepDown = -1e9;
	SaveSettings();
	const float FullFps = 1000.f / FMath::Max(1.f, Fixed + PerShare * FMath::Square(0.33f));
	if (!bHolds) ShowToast(FString::Printf(TEXT("Graphics: Low. This computer holds about %.0f fps at the lowest resolution"), FMath::Min(FullFps, TargetFps())), 6.f);
	else ShowToast(FString::Printf(TEXT("Graphics: %s, holding %.0f fps"), LevelNames[L], TargetFps()));
	if (FParse::Param(FCommandLine::Get(), TEXT("shdetecttable")))
	{
		// For the README: the level and resolution a computer N times this one's speed gets at 1080p, 1440p and 4K.
		const float Speed = (LevelCost[L].Fixed + LevelCost[L].PerPixel * Pixels * M) / Gpu;
		UE_LOG(LogTemp, Log, TEXT("SmallHours detect table: this computer is %.2fx the reference"), Speed);
		for (float X : {0.15f, 0.25f, 0.33f, 0.5f, 0.75f, 1.f, 1.5f, 2.f, 3.f, 4.f, 6.f, 8.f, 12.f})
		{
			FString Row = FString::Printf(TEXT("%5.2fx:"), X);
			for (float P : {1.f, 1.7778f, 4.f})
			{
				const float B = 1000.f / TargetFps() * 0.9f * X;
				int32 Got = 0;
				float Sh2 = 0.f;
				for (int32 K = IsRayTracingEnabled() ? 4 : 2; K >= 0; --K)
				{
					Sh2 = (B - LevelCost[K].Fixed) / (LevelCost[K].PerPixel * P);
					if (K == 0 || Sh2 >= MinShareFor(P)) { Got = K; break; }
				}
				const float MaxSh = FMath::Clamp(4.f / P, 1.f, 2.25f);
				Row += FString::Printf(TEXT("  %-9s %3.0f%%"), LevelNames[Got], FMath::Sqrt(FMath::Clamp(Sh2, 0.f, Got == 4 ? MaxSh : 1.f)) * 100.f);
			}
			UE_LOG(LogTemp, Log, TEXT("SmallHours detect table %s"), *Row);
		}
	}
}

FString ASHGameMode::GetDetectText() const
{
	return IsDetectingGraphics() ? FString::Printf(TEXT("Finding the best graphics for this computer: timing %s"), LevelNames[DetectLevel]) : FString();
}

void ASHGameMode::UpdateGraphicsCheck(float RealDt)
{
	// Count frames while driving (not paused, not in a menu): the frame rate, the GPU's time per frame and the share of
	// the screen rendered. Every 12 s:
	//  - short of the target, with the resolution at its floor half the time: this level is too much here, step down;
	//  - holding the target, and what this level costs on the road (scaled by how the levels compare, LevelCost) says
	//    the next level up would hold it at the same share of the screen detection asks for: step up.
	// Detection times the scene where the player happens to be; the road has the last word, in every chapter and mode,
	// for as long as the player leaves the level to detection. No step up within 3 minutes of a step down: a heavy
	// stretch of forest doesn't send it back and forth.
	if (Phase != ESHPhase::Driving || Menu != ESHMenu::None) return;
	GfxCheckTime += RealDt;
	GfxCheckFrames++;
	GfxCheckGpu += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
	FDynamicResolutionStateInfos Infos;
	GEngine->GetDynamicResolutionCurrentStateInfos(Infos);
	const IConsoleVariable* MinPct = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.MinScreenPercentage"));
	const float Res = Infos.Status == EDynamicResolutionStatus::Enabled ? Infos.ResolutionFractionApproximations[GDynamicPrimaryResolutionFraction] : 1.f;
	if (MinPct && Res <= MinPct->GetFloat() / 100.f + 0.03f) GfxCheckLowRes += RealDt;
	GfxCheckShare += FMath::Square(Res) * RealDt;
	if (GfxCheckTime < 12.f) return;
	const float Fps = GfxCheckFrames / GfxCheckTime, GpuMs = GfxCheckGpu / FMath::Max(1, GfxCheckFrames), Target = TargetFps();
	const float Share = GfxCheckShare / GfxCheckTime, Pixels = ScreenPixels1080();
	FSHSettings& S = Settings;
	const int32 L = S.GfxPreset;
	float NextShare = 0.f;
	if (L >= 0 && L < 4 && !(L + 1 >= 3 && !IsRayTracingEnabled()) && GpuMs > 0.f)
	{
		const float Scale = GpuMs / (LevelCost[L].Fixed + LevelCost[L].PerPixel * Pixels * Share);   // this road, this GPU, vs the reference
		const float Budget = 1000.f / Target * 0.9f;
		NextShare = (Budget / Scale - LevelCost[L + 1].Fixed) / (LevelCost[L + 1].PerPixel * Pixels);
	}
	const bool bShort = Fps < Target * 0.9f && GfxCheckLowRes > GfxCheckTime * 0.5f && L > 0 && L <= 4;
	const double Now = FPlatformTime::Seconds();
	const bool bRoom = !bShort && Fps >= Target * 0.95f && NextShare >= MinShareFor(Pixels) && Now - GfxLastStepDown > 180.0;
	UE_LOG(LogTemp, Log, TEXT("SmallHours detect check: %s, %.0f fps (target %.0f), GPU %.1f ms at %.0f%% resolution (at its floor %.0f%% of the time); the next level could render %.0f%%%s"),
		L <= 4 ? LevelNames[FMath::Clamp(L, 0, 4)] : TEXT("Custom"), Fps, Target, GpuMs, FMath::Sqrt(Share) * 100.f, GfxCheckLowRes / GfxCheckTime * 100.f,
		FMath::Sqrt(FMath::Max(NextShare, 0.f)) * 100.f, bShort ? TEXT(": stepping down") : bRoom ? TEXT(": stepping up") : TEXT(""));
	ResetGraphicsCheck();
	if (L > 4 || (!bShort && !bRoom)) return;   // it holds
	const int32 Level = L + (bShort ? -1 : 1);
	if (bShort) GfxLastStepDown = Now;
	S.GfxPreset = S.GfxShadows = S.GfxTrees = S.GfxLighting = S.GfxEffects = S.GfxPost = Level;
	ApplyGraphics();
	SaveSettings();
	ShowToast(FString::Printf(TEXT("Graphics %s to %s to hold %.0f fps"), bShort ? TEXT("lowered") : TEXT("raised"), LevelNames[Level], Target));
}

FString ASHGameMode::GetGraphicsNote() const
{
	const FString RT = IsRayTracingEnabled() ? TEXT("Ultra and Cinematic light the scene with Lumen, ray traced.")
		: TEXT("This graphics card can't ray trace, so Ultra and Cinematic light the scene as High does.");
	if (Settings.bGfxAuto)
	{
		return FString::Printf(TEXT("Detected. The quality follows the road to hold the target frame rate, until you change it. %s"), *RT);
	}
	return FString::Printf(TEXT("Detect picks the best level this computer holds at the target frame rate. %s"), *RT);
}

FString ASHGameMode::GetPerfLine() const
{
	FDynamicResolutionStateInfos Infos;
	GEngine->GetDynamicResolutionCurrentStateInfos(Infos);
	const float Res = Infos.Status == EDynamicResolutionStatus::Enabled ? Infos.ResolutionFractionApproximations[GDynamicPrimaryResolutionFraction] * 100.f
		: (IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage")) ? IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"))->GetFloat() : 100.f);
	extern ENGINE_API float GAverageFPS;
	return FString::Printf(TEXT("%.0f fps   ·   rendering at %.0f%% of %d x %d"), GAverageFPS, Res,
		GEngine->GameViewport ? int32(GEngine->GameViewport->Viewport->GetSizeXY().X) : 0, GEngine->GameViewport ? int32(GEngine->GameViewport->Viewport->GetSizeXY().Y) : 0);
}

void ASHGameMode::MenuConfirm()
{
	if (IsDetectingGraphics()) return;
	switch (Menu)
	{
	case ESHMenu::Pause:
		if (bZen)
		{
			if (MenuIndex == 0) CloseMenu();
			else if (MenuIndex == 1) ZenBackOnRoad();
			else if (MenuIndex == 2) MenuAdjust(1);
			else if (MenuIndex == 3) { Menu = ESHMenu::Settings; MenuIndex = 0; }
			else if (MenuIndex == 4) LeaveZen();
			else Quit();
			break;
		}
		if (bStory)
		{
			if (MenuIndex == 0) CloseMenu();
			else if (MenuIndex == 1) ZenBackOnRoad();
			else if (MenuIndex == 2) EnterStory(SHStory::Chapters()[StoryChapter].Route);
			else if (MenuIndex == 3) { Menu = ESHMenu::Settings; MenuIndex = 0; }
			else if (MenuIndex == 4) OpenStoryMenu();
			else if (MenuIndex == 5) LeaveZen();
			else Quit();
			break;
		}
		if (MenuIndex == 0) CloseMenu();
		else if (MenuIndex == 1) ResetToCheckpoint();
		else if (MenuIndex == 2) RestartTrial();
		else if (MenuIndex == 3) { Menu = ESHMenu::Settings; MenuIndex = 0; }
		else Quit();
		break;
	case ESHMenu::Settings:
		if (MenuIndex == 15) { Menu = ESHMenu::Graphics; MenuIndex = 0; }
		else if (MenuIndex == 16) { SaveSettings(); Menu = ESHMenu::Pause; MenuIndex = 3; }
		else MenuAdjust(1);
		break;
	case ESHMenu::Graphics:
		if (MenuIndex == 0) DetectGraphics();
		else if (MenuIndex == 10) { SaveSettings(); Menu = ESHMenu::Settings; MenuIndex = 15; }
		else MenuAdjust(1);
		break;
	case ESHMenu::Nap:
		if (MenuIndex == 2) CloseMenu();
		else StartNap(NapMinutes);
		break;
	case ESHMenu::Crash:
		if (MenuIndex == 0) ResetToCheckpoint();
		else if (MenuIndex == 1) RestartTrial();
		else Quit();
		break;
	case ESHMenu::Finish:
		if (MenuIndex == 0) RestartTrial();
		else Quit();
		break;
	case ESHMenu::Story:
		if (MenuIndex < SHStory::Chapters().Num()) EnterStory(SHStory::Chapters()[MenuIndex].Route);
		else CloseMenu();
		break;
	case ESHMenu::StoryEnd:
	{
		const bool bHasNext = StoryChapter + 1 < SHStory::Chapters().Num();
		const int32 I = MenuIndex - (bHasNext ? 1 : 0);
		if (bHasNext && MenuIndex == 0) EnterStory(SHStory::Chapters()[StoryChapter + 1].Route);
		else if (I == 0) EnterStory(SHStory::Chapters()[StoryChapter].Route);
		else if (I == 1) OpenStoryMenu();
		else if (I == 2) LeaveZen();
		else Quit();
		break;
	}
	default:
		break;
	}
}

void ASHGameMode::MenuBack()
{
	if (Menu == ESHMenu::Settings) { SaveSettings(); Menu = ESHMenu::Pause; MenuIndex = 3; }
	else if (Menu == ESHMenu::Pause || Menu == ESHMenu::Nap || Menu == ESHMenu::Story) CloseMenu();
}

// ---------------------------------------------------------------------------------------------
// Text for the HUD

FString ASHGameMode::GetPrompt() const
{
	if (Phase != ESHPhase::Driving || Menu != ESHMenu::None || !Car || bZen || bStory) return FString();
	if (!Car->IsStopped())
	{
		return Car->GetRoadInfo().bInRestStop && Car->GetSpeedKmh() < 30.f ? TEXT("lay-by  ·  stop to rest") : FString();
	}
	if (Car->GetRoadInfo().bInRestStop)
	{
		return TEXT("N  sleep        C  coffee        F  fuel        K  set checkpoint");
	}
	return TEXT("K  set checkpoint");
}

FString ASHGameMode::GetCrashSummary() const
{
	return FString::Printf(TEXT("%s  —  %.0f km"), *SHTime::Clock(CrashClock), CrashKm);
}

FString ASHGameMode::GetRunBreakdown() const
{
	if (!Car) return FString();
	const int32 Drifts = Car->GetDriftCount();
	const int32 Sleeps = Car->GetMicrosleepCount();
	FString S = FString::Printf(TEXT("Drifted onto the rumble strip %d time%s.  %d microsleep%s."), Drifts, Drifts == 1 ? TEXT("") : TEXT("s"), Sleeps, Sleeps == 1 ? TEXT("") : TEXT("s"));
	if (NapCount == 0 && (Sleeps > 0 || Drifts > 3 || Resets > 0))
	{
		S += TEXT("\nA 15-minute nap at the lay-by would probably have saved time.");
	}
	return S;
}

// ---------------------------------------------------------------------------------------------
// Self-test: a scripted run that saves screenshots to Saved/Screenshots.

// ---------------------------------------------------------------------------------------------
// Weather. The trial's stage has its showers in fixed places, so every run meets the same road;
// Zen showers come and go with the kilometres.

float ASHGameMode::WeatherTarget() const
{
	if (ForcedRain >= 0.f) return ForcedRain;
	if ((IsAutoPilot() && !bLiveTest) || bRadioSurvey) return 0.f;
	if (Settings.Weather == 1 || Settings.Weather == 3) return 0.f;
	if (Settings.Weather == 2) return 0.85f;
	if (bZen)
	{
		const float Km = GetZenKm();
		const float Front = 0.5f + 0.5f * FMath::PerlinNoise1D(Km / 6.f + 3.7f);
		const float Gusts = 0.5f + 0.5f * FMath::PerlinNoise1D(Km / 1.1f + 11.f);
		return FMath::SmoothStep(0.55f, 0.75f, Front) * (0.35f + 0.65f * Gusts);
	}
	if (!Car || !Road) return 0.f;
	// Dry from the start, a drizzle before the lay-by, a downpour through the high forest, easing on
	// the climb to The Pass.
	const float Km = StageKmNow();
	static const FVector2D Profile[] = {{0.f, 0.f}, {1.5f, 0.f}, {2.3f, 0.3f}, {3.4f, 0.95f}, {4.5f, 0.8f}, {5.6f, 0.95f}, {6.8f, 0.35f}, {7.8f, 0.1f}, {8.3f, 0.f}, {100.f, 0.f}};
	for (int32 I = 1; I < int32(UE_ARRAY_COUNT(Profile)); ++I)
	{
		if (Km < Profile[I].X)
		{
			const float T = FMath::SmoothStep(0.f, 1.f, float((Km - Profile[I - 1].X) / (Profile[I].X - Profile[I - 1].X)));
			return float(FMath::Lerp(Profile[I - 1].Y, Profile[I].Y, double(T)));
		}
	}
	return 0.f;
}

// Where the car is on the stage, from its actual position: right after a teleport or a reset its
// cached road info is still a frame old, and the weather would snap to where it was.
float ASHGameMode::StageKmNow() const
{
	if (!Car || !Road) return 0.f;
	const FSHRoadQuery Q = Road->Query(Car->GetActorLocation(), Car->GetRoadInfo().SampleIndex);
	return (Q.Distance - Road->GetStartDistance()) / 100000.f;
}

float ASHGameMode::FogTarget() const
{
	if (ForcedFog >= 0.f) return ForcedFog;
	if ((IsAutoPilot() && !bLiveTest) || bRadioSurvey) return 0.f;
	if (Settings.Weather == 1) return 0.f;
	if (Settings.Weather == 2) return 0.15f;
	if (Settings.Weather == 3) return 0.85f;
	if (bZen)
	{
		const float Km = GetZenKm();
		const float Bank = 0.5f + 0.5f * FMath::PerlinNoise1D(Km / 3.f + 21.3f);
		return 0.9f * FMath::SmoothStep(0.62f, 0.8f, Bank);
	}
	if (!Car || !Road) return 0.f;
	// A thin mist in the valley near the start; hill fog over the summit as the rain eases, thick
	// most of the way up to The Pass.
	const float Km = StageKmNow();
	static const FVector2D Profile[] = {{0.f, 0.f}, {0.5f, 0.f}, {0.85f, 0.35f}, {1.3f, 0.f}, {5.7f, 0.f}, {6.1f, 0.85f}, {6.9f, 0.95f}, {7.4f, 0.4f}, {7.8f, 0.f}, {100.f, 0.f}};
	for (int32 I = 1; I < int32(UE_ARRAY_COUNT(Profile)); ++I)
	{
		if (Km < Profile[I].X)
		{
			const float T = FMath::SmoothStep(0.f, 1.f, float((Km - Profile[I - 1].X) / (Profile[I].X - Profile[I - 1].X)));
			return float(FMath::Lerp(Profile[I - 1].Y, Profile[I].Y, double(T)));
		}
	}
	return 0.f;
}

void ASHGameMode::UpdateWeather(float Dt)
{
	if (bStory)
	{
		// Story chapters are fine days; but where meltwater pours off a cliff onto the road (the Weeping Wall),
		// the windscreen gets it and the road is wet for a while after.
		// Some are wet ones (the chapter's own rain), and on the Atlantic Road the waves break over the causeways.
		const ASHRouteRoad* Route = GetRoute();
		const FSHChapter* C = GetChapter();
		const float Spray = (Route && Car) ? Route->SprayAt(Car->GetRoadInfo().Distance) : 0.f;
		const float Steady = C ? C->Rain : 0.f;
		const float Surf = (Route && Car) ? Route->SurfHitAt(Car->GetActorLocation()) : 0.f;
		if (Surf > 0.35f && SurfCooldown <= 0.f && Car)
		{
			Car->SplashWindscreen();
			SurfCooldown = 2.5f;
		}
		SurfCooldown = FMath::Max(0.f, SurfCooldown - Dt);
		FogAmount = 0.f;
		Rain = FMath::Max3(FMath::Max(Steady, Surf), 0.55f * Spray, Rain - Dt * 0.05f);   // tails off, so the wipers clear the last of it
		const float WetBase = Steady > 0.f ? FMath::Min(0.6f, 0.3f + 0.5f * Steady) : 0.f;   // wetter than this the asphalt turns into a mirror of the white sky
		RoadWetness = FMath::Max3(WetBase, Spray > 0.f ? 0.5f * Spray : 0.f, RoadWetness - Dt * 0.02f);
		SHAssets::SetRoadWetness(RoadWetness);
		return;
	}
	const float FogWant = FogTarget();
	FogAmount = bWeatherSnapPending ? FogWant : FMath::FInterpConstantTo(FogAmount, FogWant, Dt, 0.08f);
	const float Target = WeatherTarget();
	if (bWeatherSnapPending)
	{
		bWeatherSnapPending = false;
		++WeatherSnapCount;
		Rain = Target;
		RoadWetness = Target > 0.05f ? FMath::Min(1.f, 0.4f + Target) : 0.f;
	}
	else
	{
		Rain = FMath::FInterpConstantTo(Rain, Target, Dt, 0.04f);   // about 25 s from dry to a downpour
		if (Rain > 0.05f) RoadWetness = FMath::Min(1.f, RoadWetness + Dt * Rain * 0.06f);
		else RoadWetness = FMath::Max(0.f, RoadWetness - Dt * 0.004f);
	}
	SHAssets::SetRoadWetness(RoadWetness);
}

// Settings are kept in Saved/SmallHours/Settings.ini between sessions (the self-tests ignore it).
namespace
{
	FString SettingsPath() { return FPaths::ProjectSavedDir() / TEXT("SmallHours") / TEXT("Settings.ini"); }
}

void ASHGameMode::SaveSettings() const
{
	if (FString(FCommandLine::Get()).Contains(TEXT(" -sh"))) return;   // test runs (graphics detection among them) leave the player's settings alone
	FString Out;
	auto F = [&Out](const TCHAR* Key, float V) { Out += FString::Printf(TEXT("%s=%g\n"), Key, V); };
	F(TEXT("MicrosleepIntensity"), Settings.MicrosleepIntensity);
	F(TEXT("TunnelIntensity"), Settings.TunnelIntensity);
	F(TEXT("DarknessIntensity"), Settings.DarknessIntensity);
	F(TEXT("RingingVolume"), Settings.RingingVolume);
	F(TEXT("RadioVolume"), Settings.RadioVolume);
	F(TEXT("CameraJolts"), Settings.bCameraJolts ? 1.f : 0.f);
	F(TEXT("CrashFadeToBlack"), Settings.bCrashFadeToBlack ? 1.f : 0.f);
	F(TEXT("ShortCrash"), Settings.bShortCrash ? 1.f : 0.f);
	F(TEXT("Hallucinations"), Settings.bHallucinations ? 1.f : 0.f);
	F(TEXT("Symptoms"), Settings.bSymptoms ? 1.f : 0.f);
	F(TEXT("Weather"), float(Settings.Weather));
	F(TEXT("Ghost"), Settings.bGhost ? 1.f : 0.f);
	F(TEXT("Traffic"), Settings.bTraffic ? 1.f : 0.f);
	F(TEXT("GfxQuality"), float(Settings.GfxPreset));   // the five-level scheme (v0.5); GfxPreset was the four-level one
	F(TEXT("GfxResolution"), float(Settings.GfxResolution));
	F(TEXT("GfxTarget"), float(Settings.GfxFrameCap));   // the target frame rate (v0.5); GfxFrameCap was the old limit
	F(TEXT("VSync"), Settings.bVSync ? 1.f : 0.f);
	F(TEXT("GfxAuto"), Settings.bGfxAuto ? 1.f : 0.f);
	F(TEXT("GfxShadows"), float(Settings.GfxShadows));
	F(TEXT("GfxTrees"), float(Settings.GfxTrees));
	F(TEXT("GfxLighting"), float(Settings.GfxLighting));
	F(TEXT("GfxEffects"), float(Settings.GfxEffects));
	F(TEXT("GfxPost"), float(Settings.GfxPost));
	if (bStory)
	{
		if (SavedExposure > -50.f) F(TEXT("Exposure"), SavedExposure);
		if (Car) F(TEXT("DayExposureOffset"), Car->GetExposure() - StoryBaseEV);
	}
	else
	{
		if (Car) F(TEXT("Exposure"), Car->GetExposure());
		F(TEXT("DayExposureOffset"), SavedDayOffset);
	}
	for (const TPair<FString, float>& B : StoryBest) F(*FString::Printf(TEXT("StoryBest_%s"), *B.Key), B.Value);
	FFileHelper::SaveStringToFile(Out, *SettingsPath());
}

void ASHGameMode::LoadSettings()
{
	FString In;
	if (!FFileHelper::LoadFileToString(In, *SettingsPath())) return;
	TArray<FString> Lines;
	In.ParseIntoArrayLines(Lines);
	bool bQualityKey = false, bLightingKey = false;
	for (const FString& Line : Lines)
	{
		FString Key, Value;
		if (!Line.Split(TEXT("="), &Key, &Value)) continue;
		const float V = FCString::Atof(*Value);
		if (Key == TEXT("MicrosleepIntensity")) Settings.MicrosleepIntensity = FMath::Clamp(V, 0.2f, 1.f);
		else if (Key == TEXT("TunnelIntensity")) Settings.TunnelIntensity = FMath::Clamp(V, 0.f, 1.f);
		else if (Key == TEXT("DarknessIntensity")) Settings.DarknessIntensity = FMath::Clamp(V, 0.f, 1.f);
		else if (Key == TEXT("RingingVolume")) Settings.RingingVolume = FMath::Clamp(V, 0.f, 1.f);
		else if (Key == TEXT("RadioVolume")) Settings.RadioVolume = FMath::Clamp(V, 0.f, 1.f);
		else if (Key == TEXT("CameraJolts")) Settings.bCameraJolts = V > 0.5f;
		else if (Key == TEXT("CrashFadeToBlack")) Settings.bCrashFadeToBlack = V > 0.5f;
		else if (Key == TEXT("ShortCrash")) Settings.bShortCrash = V > 0.5f;
		else if (Key == TEXT("Hallucinations")) Settings.bHallucinations = V > 0.5f;
		else if (Key == TEXT("Symptoms")) Settings.bSymptoms = V > 0.5f;
		else if (Key == TEXT("Weather")) Settings.Weather = FMath::Clamp(FMath::RoundToInt(V), 0, 3);
		else if (Key == TEXT("Ghost")) Settings.bGhost = V > 0.5f;
		else if (Key == TEXT("DayExposureOffset")) SavedDayOffset = FMath::Clamp(V, -3.f, 3.f);
		else if (Key.StartsWith(TEXT("StoryBest_"))) StoryBest.Add(Key.RightChop(10), V);
		else if (Key == TEXT("Traffic")) Settings.bTraffic = V > 0.5f;
		else if (Key == TEXT("GfxPreset")) { bGfxSaved = true; if (!bQualityKey) Settings.GfxPreset = FMath::RoundToInt(V) >= 4 ? 5 : FMath::Clamp(FMath::RoundToInt(V), 0, 3); }   // old saves: 4 was custom
		else if (Key == TEXT("GfxQuality")) { Settings.GfxPreset = FMath::Clamp(FMath::RoundToInt(V), 0, 5); bQualityKey = true; bGfxSaved = true; }
		else if (Key == TEXT("GfxLighting")) { Settings.GfxLighting = FMath::Clamp(FMath::RoundToInt(V), 0, 4); bLightingKey = true; }
		else if (Key == TEXT("GfxResolution")) Settings.GfxResolution = FMath::Clamp(FMath::RoundToInt(V), 0, 4);
		else if (Key == TEXT("GfxFrameCap")) { static const int32 Old[] = {0, 1, 3, 6}; Settings.GfxFrameCap = Old[FMath::Clamp(FMath::RoundToInt(V), 0, 3)]; }   // 30, 60, 120, none
		else if (Key == TEXT("GfxTarget")) Settings.GfxFrameCap = FMath::Clamp(FMath::RoundToInt(V), 0, 6);
		else if (Key == TEXT("VSync")) Settings.bVSync = V > 0.5f;
		else if (Key == TEXT("GfxAuto")) Settings.bGfxAuto = V > 0.5f;
		else if (Key == TEXT("GfxShadows")) Settings.GfxShadows = FMath::Clamp(FMath::RoundToInt(V), 0, 4);
		else if (Key == TEXT("GfxTrees")) Settings.GfxTrees = FMath::Clamp(FMath::RoundToInt(V), 0, 4);
		else if (Key == TEXT("GfxEffects")) Settings.GfxEffects = FMath::Clamp(FMath::RoundToInt(V), 0, 4);
		else if (Key == TEXT("GfxPost")) Settings.GfxPost = FMath::Clamp(FMath::RoundToInt(V), 0, 4);
		else if (Key == TEXT("Exposure")) SavedExposure = V;
	}
	// Saves from before the Lighting setting: it follows the preset (a custom mix keeps its effects level).
	if (!bLightingKey) Settings.GfxLighting = FMath::Clamp(Settings.GfxPreset <= 4 ? Settings.GfxPreset : Settings.GfxEffects, 0, 4);
	UE_LOG(LogTemp, Log, TEXT("SmallHours: settings loaded from %s"), *SettingsPath());
}

FString ASHGameMode::GetBestText() const
{
	if (bNewBest)
	{
		if (PrevBestTime > 0.f) return FString::Printf(TEXT("New best  ·  %s faster than your last best"), *SHTime::Duration(PrevBestTime - RunTime));
		return TEXT("Your first time on record.  Next run, its tail lights drive ahead of you.");
	}
	if (PrevBestTime > 0.f) return FString::Printf(TEXT("Best  %s   (+%s)"), *SHTime::Duration(PrevBestTime), *SHTime::Duration(FMath::Max(0.0, RunTime - PrevBestTime)));
	return FString();
}

// Ghost test (-shghosttest): drive the stage start on autopilot for 40 s recording, then restart with
// that recording as the best run 3 s ahead, and photograph its tail lights.
void ASHGameMode::UpdateGhostTest(float RealDt)
{
	AutoTime += RealDt;
	if (!Car || !Ghost) return;
	if (Phantoms) Phantoms->bAuto = false;
	Car->GetSymptoms()->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	Car->GetFatigue()->TestScale = 0.f;
	if (Phase == ESHPhase::Intro && AutoTime > 1.5f) BeginTrial();
	if (Phase != ESHPhase::Driving) return;
	static int32 Stage = 0;
	static float T = 0.f;
	T += RealDt;
	if (Stage == 0 && T > 40.f)
	{
		Stage = 1;
		T = 0.f;
		Ghost->UseRecordingAsBest(3.f);
		UE_LOG(LogTemp, Log, TEXT("SmallHours ghosttest: recorded %.1f s, restarting"), Ghost->GetBestTime());
		RestartTrial();
	}
	else if (Stage == 1)
	{
		static int32 Shot = 0;
		const float Times[] = {6.f, 14.f, 22.f, 30.f};
		if (Shot < 4 && T > Times[Shot])
		{
			FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_G%d_ghost"), Shot), true, false);
			UE_LOG(LogTemp, Log, TEXT("SmallHours ghosttest: shot %d, ghost %.0f m ahead, %.0f km/h"), Shot, Ghost->GetShownDistance() / 100.f, Car->GetSpeedKmh());
			++Shot;
		}
		if (T > 32.f) Quit();
	}
}

// Traffic test (-shtraffictest): on autopilot from the start; a car is sent from 400 m ahead, then a
// second with the main beam up (it flashes back), and the screenshots catch each one coming.
void ASHGameMode::UpdateTrafficTest(float RealDt)
{
	AutoTime += RealDt;
	if (!Car || !Traffic) return;
	if (Phantoms) Phantoms->bAuto = false;
	Car->GetSymptoms()->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	Car->GetFatigue()->TestScale = 0.f;
	if (Phase == ESHPhase::Intro && AutoTime > 1.5f) BeginTrial();
	if (Phase != ESHPhase::Driving) return;
	static float T = 0.f;
	static int32 Step = 0;
	static float NextLog = 0.f;
	T += RealDt;
	if (Step == 0 && T > 3.f) { Traffic->SpawnAhead(40000.f); ++Step; }
	if (Step == 1 && T > 30.f) { if (!Car->IsHighBeam()) Car->ToggleHighBeam(); Traffic->SpawnAhead(40000.f); ++Step; }
	if (Step == 2 && T > 48.f) { if (Car->IsHighBeam()) Car->ToggleHighBeam(); Traffic->PlaceBrokenDownAhead(30000.f); ++Step; }
	const float ToBroken = Traffic->GetBrokenDownDistance() - Car->GetRoadInfo().Distance;
	static float LastBrokenShot = -10.f;
	if (Step == 3 && ToBroken > -1000.f && ToBroken < 26000.f && T - LastBrokenShot > 1.5f)
	{
		static int32 BShot = 0;
		LastBrokenShot = T;
		UE_LOG(LogTemp, Log, TEXT("SmallHours traffictest: broken-down car %.0f m ahead, lateral %.0f"), ToBroken / 100.f, Car->GetRoadInfo().Lateral);
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_TB%d_brokendown"), BShot++), true, false);
	}
	if (T > NextLog)
	{
		NextLog += 0.5f;
		UE_LOG(LogTemp, Log, TEXT("SmallHours traffictest t=%.1f glare=%.2f dazzle=%.2f level=%.2f pitch=%.2f horn=%d speed=%.0f"), T, Traffic->GetGlare(), Car->GetDazzle(), Traffic->GetPassLevel(), Traffic->GetPassPitch(), Traffic->IsHonking() ? 1 : 0, Car->GetSpeedKmh());
	}
	static float LastShot = -10.f;
	if ((Traffic->GetGlare() > 0.3f || Traffic->GetPassLevel() > 0.2f) && T - LastShot > 1.2f)
	{
		static int32 Shot = 0;
		LastShot = T;
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_T%d_traffic"), Shot++), true, false);
	}
	// Last, the settings menu, to check the long list fits.
	static int32 MenuStep = 0;
	if (MenuStep == 0 && T > 69.f) { OpenMenu(ESHMenu::Settings); MenuIndex = 11; MenuStep = 1; }
	if (MenuStep == 1 && T > 70.5f) { FScreenshotRequest::RequestScreenshot(TEXT("SH_TS_settings"), true, false); MenuStep = 2; }
	if (T > 72.f) Quit();
}

// Live test (-shlivetest): the stage as a player meets it (its weather, traffic and the broken-down
// car all on), driven on autopilot, jumping to just before each of the stage's oncoming cars.
void ASHGameMode::UpdateLiveTest(float RealDt)
{
	AutoTime += RealDt;
	if (!Car || !Traffic || !Road) return;
	if (Phantoms) Phantoms->bAuto = false;
	Car->GetSymptoms()->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	Car->GetFatigue()->TestScale = 0.f;
	if (Phase == ESHPhase::Intro && AutoTime > 1.5f) BeginTrial();
	if (Phase == ESHPhase::Crash)
	{
		static bool bLogged = false;
		if (!bLogged) { bLogged = true; UE_LOG(LogTemp, Warning, TEXT("SmallHours livetest: CRASH at %.0f m"), Car->GetRoadInfo().Distance / 100.f); }
		if (AutoTime > 400.f) Quit();
		return;
	}
	if (Phase != ESHPhase::Driving) return;
	static const float JumpKm[] = {0.95f, 2.75f, 4.0f, 5.55f, 7.15f};
	static int32 Seg = -1;
	static float SegTime = 0.f;
	static float NextLog = 0.f, NextShot = 0.f;
	static int32 Shot = 0;
	SegTime += RealDt;
	if (Seg < 0 || SegTime > 24.f)
	{
		if (++Seg >= int32(UE_ARRAY_COUNT(JumpKm))) { UE_LOG(LogTemp, Log, TEXT("SmallHours livetest: done, %d cars met"), Traffic->GetSpawnCount()); Quit(); return; }
		SegTime = 0.f;
		NextLog = 0.f;
		AutoTeleport(Road->GetStartDistance() + JumpKm[Seg] * 100000.f);
		UE_LOG(LogTemp, Log, TEXT("SmallHours livetest: segment %d from %.2f km"), Seg, JumpKm[Seg]);
	}
	const float Km = (Car->GetRoadInfo().Distance - Road->GetStartDistance()) / 100000.f;
	if (SegTime >= NextLog)
	{
		NextLog = SegTime + 1.f;
		UE_LOG(LogTemp, Log, TEXT("SmallHours livetest: km=%.2f speed=%.0f lat=%.0f rain=%.2f fog=%.2f glare=%.2f level=%.2f horn=%d broken=%.0f m"), Km, Car->GetSpeedKmh(), Car->GetRoadInfo().Lateral, Rain, FogAmount,
			Traffic->GetGlare(), Traffic->GetPassLevel(), Traffic->IsHonking() ? 1 : 0, Traffic->GetBrokenDownDistance() >= 0.f ? (Traffic->GetBrokenDownDistance() - Car->GetRoadInfo().Distance) / 100.f : -1.f);
	}
	if (AutoTime > NextShot)
	{
		NextShot = AutoTime + 4.f;
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_LV%02d_live"), Shot++), true, false);
	}
}

float ASHGameMode::GetDaylight() const
{
	if (bStory) return 1.f;
	const double SkyClock = bZen ? FMath::Min(MasterClock, 86400.0 + 11.0 * 3600.0) : MasterClock;
	const float Hours = float(FMath::Fmod(SkyClock / 3600.0, 24.0));
	return Hours < 12.f ? FMath::SmoothStep(4.f, 5.f, Hours) : 0.f;
}

void ASHGameMode::AutoTeleport(float Distance)
{
	if (!Car || !Road) return;
	FSHCarState S = Car->CaptureState();
	S.Location = Road->LocationAt(Distance, ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f) + FVector(0, 0, 80.f);
	S.Yaw = Road->YawAt(Distance);
	S.RoadSampleHint = -1;
	Car->RestoreState(S);
	LastRoadDistance = -1.f;
	SnapWeather();
	if (Traffic) Traffic->ResetTraffic();
	UE_LOG(LogTemp, Log, TEXT("SmallHours autotest: teleport to %.0f m"), Distance / 100.f);
}

void ASHGameMode::SpawnTestObstacle(float D)
{
	if (!Car || !Road) return;
	const FVector Loc = Road->LocationAt(D, 0.f) + FVector(0.f, 0.f, 55.f);
	AStaticMeshActor* Log = GetWorld()->SpawnActor<AStaticMeshActor>(Loc, FRotator(90.f, Road->YawAt(D) + 90.f, 0.f));
	if (!Log) return;
	UStaticMeshComponent* C = Log->GetStaticMeshComponent();
	C->SetMobility(EComponentMobility::Movable);
	C->SetStaticMesh(SHAssets::Cylinder());
	C->SetMaterial(0, SHAssets::Lit(Log, FLinearColor(0.10f, 0.07f, 0.045f)));
	C->SetWorldScale3D(FVector(1.1f, 1.1f, 18.f));
	C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	C->SetCollisionObjectType(ECC_WorldDynamic);
	C->SetCollisionResponseToAllChannels(ECR_Block);
	UE_LOG(LogTemp, Log, TEXT("SmallHours autotest: fallen tree at %.0f m"), D / 100.f);
}

void ASHGameMode::UpdateAutoTest(float RealDt)
{
	AutoTime += RealDt;
	static float NextLog = 0.f;
	if (AutoTime > 3.f) GFrameStats.Add(RealDt);
	{
		// -shprofilegpu: a ProfileGPU breakdown in the forest (10 s) and during the crash sequence (70 s)
		static int32 Profiled = 0;
		const float At[] = {10.f, 70.f};
		if (Profiled < 2 && AutoTime > At[Profiled] && FParse::Param(FCommandLine::Get(), TEXT("shprofilegpu")))
		{
			++Profiled;
			GEngine->Exec(GetWorld(), TEXT("ProfileGPU"));
		}
	}
	if (AutoTime > NextLog)
	{
		NextLog += 2.f;
		if (GFrameStats.N > 0)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours autotest frames: %.1f fps over %d frames  %s"), GFrameStats.N / 2.f, GFrameStats.N, *GFrameStats.Str());
			GFrameStats.Reset();
		}
		UE_LOG(LogTemp, Log, TEXT("SmallHours autotest t=%.1f phase=%d dt=%.3f fps=%.1f speed=%.0f wheel=%.0f roll=%.1f lat=%.1f"), AutoTime, int32(Phase), RealDt, 1.f / FMath::Max(RealDt, 0.0001f),
			Car ? Car->GetSpeedKmh() : -1.f, Car ? Car->GetRoadWheelDeg() * 15.5f : 0.f, Car ? Car->GetBodyRoll() : 0.f, Car ? Car->GetLateralAccel() : 0.f);
	}
	auto Shot = [](const TCHAR* Name) { FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_%s"), Name), true, false); };
	struct FStep { float Time; int32 Id; };
	static const FStep Steps[] = {
		{1.5f, 0}, {4.f, 1}, {14.f, 2}, {15.f, 12}, {18.f, 13},
		{19.f, 14}, {27.f, 15}, {28.f, 3}, {34.f, 4}, {35.f, 5}, {41.f, 6}, {42.f, 7},
		{43.f, 16}, {51.f, 8}, {52.f, 17}, {59.f, 18}, {60.f, 10}, {68.f, 11}, {69.f, 9},
	};
	while (AutoStep < UE_ARRAY_COUNT(Steps) && AutoTime >= Steps[AutoStep].Time)
	{
		USHFatigueComponent* F = Car ? Car->GetFatigue() : nullptr;
		switch (Steps[AutoStep].Id)
		{
		case 0: Shot(TEXT("01_intro")); break;
		case 1: BeginTrial(); break;
		case 2: Shot(TEXT("02_driving")); break;
		case 3: if (F) F->AddDebug(52.f - F->GetBase()); break;
		case 4: Shot(TEXT("03_drowsy")); break;
		case 5: if (F) F->AddDebug(92.f - F->GetBase()); break;
		case 6: Shot(TEXT("04_critical")); break;
		case 7: if (F) F->AddDebug(5.f - F->GetBase()); break;
		case 8: Shot(TEXT("05_highbeam")); break;
		case 10: MasterClock = 4.0 * 3600.0 + 52.0 * 60.0; if (Car) Car->ToggleHighBeam(); AutoTeleport(548000.f); break;   // dawn on the high ledge
		case 11: Shot(TEXT("08_dawn")); break;
		case 12: if (Car) Car->ToggleHighBeam(); break;
		case 13: Shot(TEXT("02b_forest_highbeam")); break;
		case 14: AutoTeleport(222000.f); break;                                   // the first ledge
		case 15: Shot(TEXT("09_ledge")); break;
		case 16: AutoTeleport(505000.f); break;                                           // the second ledge
		case 17: AutoTeleport(Road->GetRestStopCenter() - 20000.f); break;         // approaching the lay-by
		case 18: Shot(TEXT("10_layby")); break;
		case 9:                                                                    // a fallen tree across the last straight
			AutoCrashTime = AutoTime;
			AutoTeleport(Road->GetRoadLength() - 70000.f);
			SpawnTestObstacle(Road->GetRoadLength() - 45000.f);
			break;
		}
		AutoStep++;
	}
	if (AutoTime > AutoCrashTime)
	{
		static float NextShot = 0.f;
		const float T = AutoTime - AutoCrashTime;
		if (Car && Car->IsCrashing() && T > NextShot && NextShot < 6.f)
		{
			Shot(*FString::Printf(TEXT("06_crash_%02d"), FMath::RoundToInt(NextShot * 10.f)));
			NextShot += 0.8f;
		}
		if (Phase == ESHPhase::CrashScreen && NextShot < 100.f)
		{
			Shot(TEXT("07_crashscreen"));
			NextShot = 100.f;
		}
		if (T > 25.f) Quit();
	}
}

// ---------------------------------------------------------------------------------------------
// Zen self-test (-shzen -shautotest): the autopilot drives the endless road; every so often the car
// jumps a few kilometres ahead so a few minutes cover tens of kilometres of freshly generated road.

void ASHGameMode::UpdateZenTest(float RealDt)
{
	AutoTime += RealDt;
	ASHZenRoad* Zen = Cast<ASHZenRoad>(Road);
	static float NextLog = 0.f;
	static float WorstDt = 0.f;
	WorstDt = AutoTime > 3.f ? FMath::Max(WorstDt, RealDt) : 0.f;
	if (AutoTime > 3.f) GFrameStats.Add(RealDt);
	static bool bProfiled = false;
	if (!bProfiled && AutoTime > 40.f && FParse::Param(FCommandLine::Get(), TEXT("shprofilegpu")))
	{
		bProfiled = true;
		GEngine->Exec(GetWorld(), TEXT("ProfileGPU"));
	}
	if (AutoTime > NextLog)
	{
		NextLog += 2.f;
		if (GFrameStats.N > 0)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours zentest frames: %.1f fps over %d frames  %s"), GFrameStats.N / 2.f, GFrameStats.N, *GFrameStats.Str());
			GFrameStats.Reset();
		}
		const FSHRoadQuery& Q = Car ? Car->GetRoadInfo() : FSHRoadQuery();
		UE_LOG(LogTemp, Log, TEXT("SmallHours zentest t=%.1f fps=%.1f worst=%.0fms speed=%.0f lat=%.1fm surf=%d dist=%.2fkm z=%.0fm | %s"), AutoTime, 1.f / FMath::Max(RealDt, 0.0001f), WorstDt * 1000.f,
			Car ? Car->GetSpeedKmh() : -1.f, Q.Lateral / 100.f, int32(Q.Surface), Q.Distance / 100000.f, Car ? Car->GetActorLocation().Z / 100.f : 0.f, Zen ? *Zen->GetStats() : TEXT(""));
		WorstDt = 0.f;
	}
	// The reset key: knock the car off into the trees, then put it back on the road.
	static int32 ResetTest = 0;
	if (Car && Road && ResetTest == 0 && AutoTime > 9.f)
	{
		ResetTest = 1;
		const float D = Car->GetRoadInfo().Distance;
		FSHCarState S = Car->CaptureState();
		S.Location = Road->LocationAt(D, -1500.f) + FVector(0, 0, 300.f);
		S.Yaw = Road->YawAt(D) + 70.f;
		S.RoadSampleHint = -1;
		Car->RestoreState(S);
		if (IConsoleVariable* MB = IConsoleManager::Get().FindConsoleVariable(TEXT("r.MotionBlurQuality")))
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours zentest: r.MotionBlurQuality=%d"), MB->GetInt());
		}
	}
	if (Car && ResetTest == 1 && AutoTime > 10.f)
	{
		ResetTest = 2;
		ZenBackOnRoad();
		const FSHRoadQuery Q = Road->Query(Car->GetActorLocation(), -1);
		UE_LOG(LogTemp, Log, TEXT("SmallHours zentest: back on the road  lateral %.2f m  heading error %.1f deg  speed %.0f"), Q.Lateral / 100.f,
			FMath::FindDeltaAngleDegrees(Road->YawAt(Q.Distance), Car->GetActorRotation().Yaw), Car->GetSpeedKmh());
	}
	auto Shot = [](const FString& Name) { FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_Z%s"), *Name), true, false); };
	static int32 Step = 0;
	static float NextStep = 6.f;
	if (AutoTime < NextStep || !Car) return;
	// Shots while driving, then a jump of 4 km, a dawn and a day look near the end.
	switch (Step % 3)
	{
	case 0: Shot(FString::Printf(TEXT("%02d_drive"), Step)); NextStep += 10.f; break;
	case 1: Shot(FString::Printf(TEXT("%02d_drive"), Step)); NextStep += 2.f; break;
	case 2:
		if (Step >= 17) MasterClock = 86400.0 + 4.0 * 3600.0 + 52.0 * 60.0;   // dawn
		AutoTeleport(Car->GetRoadInfo().Distance + 400000.f);
		NextStep += 12.f;
		break;
	}
	Step++;
	if (Step > 24) Quit();
}

// ---------------------------------------------------------------------------------------------
// Perception slips self-test (-shphantomtest): drive tired on autopilot (no microsleeps, so the shots
// aren't black) and show each slip in turn, with screenshots while it's there and after it has gone.

void ASHGameMode::UpdatePhantomTest(float RealDt)
{
	AutoTime += RealDt;
	if (!Car || !Phantoms) return;
	auto Shot = [](const TCHAR* Name) { FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_P%s"), Name), true, false); };
	Phantoms->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	USHFatigueComponent* F = Car->GetFatigue();
	F->TestScale = 0.f;
	if (FMath::Abs(F->GetBase() - 70.f) > 0.5f) F->AddDebug(70.f - F->GetBase());
	if (Phase == ESHPhase::Intro && AutoTime > 2.f) BeginTrial();
	if (Phase != ESHPhase::Driving) return;

	// Each step waits its time after the previous one, then starts a slip (retrying until it can be
	// placed) and/or takes a screenshot.
	struct FStep { float Wait; ESHPhantom Type; int32 Count; const TCHAR* Shot; };
	static const FStep Steps[] = {
		{7.f, ESHPhantom::Eyes, 0, nullptr}, {0.4f, ESHPhantom::None, 0, TEXT("03_eyes")},
		{6.f, ESHPhantom::Figure, 0, nullptr}, {0.3f, ESHPhantom::None, 0, TEXT("04_figure")},
		{6.f, ESHPhantom::Headlights, 0, nullptr}, {0.5f, ESHPhantom::None, 0, TEXT("05_headlights")}, {4.f, ESHPhantom::None, 0, TEXT("06_headlights_later")},
		{8.f, ESHPhantom::Sign, 0, nullptr}, {0.6f, ESHPhantom::None, 0, TEXT("07_sign_far")}, {1.0f, ESHPhantom::None, 0, TEXT("08_sign_near")},
		{6.f, ESHPhantom::Passenger, 0, nullptr},
		{7.f, ESHPhantom::Knock, 0, nullptr}, {3.f, ESHPhantom::Alarm, 0, nullptr}, {3.f, ESHPhantom::Clock, 0, nullptr}, {0.5f, ESHPhantom::None, 0, TEXT("11_clock")},
		{5.f, ESHPhantom::None, 0, nullptr},
	};
	constexpr int32 N = UE_ARRAY_COUNT(Steps);
	static int32 Index = 0;
	static float Wait = Steps[0].Wait;
	static float Retry = 0.f;
	static float LookTimer = -1.f;
	static int32 PassengerShots = 0;

	// The passenger: hear the whisper, look right a moment later.
	if (LookTimer >= 0.f)
	{
		LookTimer += RealDt;
		if (LookTimer > 1.5f && LookTimer < 3.5f) Car->TestLook(95.f);
		if (PassengerShots == 0 && LookTimer > 1.9f) { Shot(TEXT("09_passenger")); PassengerShots = 1; }
		if (PassengerShots == 1 && LookTimer > 3.4f) { Shot(TEXT("10_passenger_gone")); PassengerShots = 2; LookTimer = -1.f; }
	}

	if (Index >= N)
	{
		if (Index == N)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours phantomtest: done, %d slips shown"), Phantoms->GetShownCount());
			Index++;
			Quit();
		}
		return;
	}
	Wait -= RealDt;
	if (Wait > 0.f) return;
	const FStep& S = Steps[Index];
	if (S.Type != ESHPhantom::None)
	{
		if (Phantoms->Trigger(S.Type, S.Count))
		{
			if (S.Type == ESHPhantom::Passenger) LookTimer = 0.f;
		}
		else if ((Retry += RealDt) < 8.f)
		{
			return;   // something still showing, or nowhere visible to put it yet
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("SmallHours phantomtest: couldn't place %s"), *UEnum::GetValueAsString(S.Type));
		}
	}
	if (S.Shot) Shot(S.Shot);
	Index++;
	Retry = 0.f;
	if (Index < N) Wait = Steps[Index].Wait;
}

// ---------------------------------------------------------------------------------------------
// Fatigue symptoms self-test (-shsymptomtest): drive exhausted on autopilot (no microsleeps or slips)
// and bring on each symptom in turn, with a screenshot at its strongest; then let them come on their
// own at Critical for a while.

void ASHGameMode::UpdateSymptomTest(float RealDt)
{
	AutoTime += RealDt;
	if (!Car) return;
	USHSymptoms* Sym = Car->GetSymptoms();
	auto Shot = [](const TCHAR* Name) { FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_S%s"), Name), true, false); };
	if (Phantoms) Phantoms->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	USHFatigueComponent* F = Car->GetFatigue();
	F->TestScale = 0.f;

	struct FStep { float Wait; ESHSymptom Type; float Hold; float Fatigue; const TCHAR* Shot; };
	static const FStep Steps[] = {
		{7.f, ESHSymptom::None, 0.f, 75.f, TEXT("01_baseline")},
		{1.f, ESHSymptom::Yawn, 0.f, 75.f, nullptr}, {2.4f, ESHSymptom::None, 0, 75.f, TEXT("02_yawn")}, {1.4f, ESHSymptom::None, 0, 75.f, TEXT("03_yawn_tears")},
		{4.f, ESHSymptom::FocusNear, 6.f, 75.f, nullptr}, {2.8f, ESHSymptom::None, 0, 75.f, TEXT("04_focus_near")},
		{5.f, ESHSymptom::FocusFar, 6.f, 75.f, nullptr}, {2.8f, ESHSymptom::None, 0, 75.f, TEXT("05_focus_far")},
		{5.f, ESHSymptom::Nod, 5.f, 75.f, nullptr}, {3.5f, ESHSymptom::None, 0, 75.f, TEXT("06_nod")},
		{3.f, ESHSymptom::Jerk, 0.f, 75.f, nullptr}, {0.15f, ESHSymptom::None, 0, 75.f, TEXT("07_jerk")},
		{4.f, ESHSymptom::DoubleVision, 8.f, 75.f, nullptr}, {3.5f, ESHSymptom::None, 0, 75.f, TEXT("08_double_vision")},
		{6.f, ESHSymptom::Shadow, 0.f, 75.f, nullptr}, {0.55f, ESHSymptom::None, 0, 75.f, TEXT("09_shadow")},
		{3.f, ESHSymptom::Thought, 0.f, 75.f, nullptr}, {2.6f, ESHSymptom::None, 0, 75.f, TEXT("10_thought")},
		{5.f, ESHSymptom::Tinnitus, 0.f, 75.f, nullptr},
		{12.f, ESHSymptom::Deafness, 3.5f, 75.f, nullptr},
		{6.f, ESHSymptom::Vertigo, 9.f, 92.f, nullptr}, {2.3f, ESHSymptom::None, 0, 92.f, TEXT("11_vertigo")},
		{9.f, ESHSymptom::None, 0, 92.f, TEXT("12_critical")},
		// Then on their own, at Critical.
		{60.f, ESHSymptom::None, 0, 92.f, nullptr},
	};
	constexpr int32 N = UE_ARRAY_COUNT(Steps);
	static int32 Index = 0;
	static float Wait = Steps[0].Wait;
	static float Retry = 0.f;
	static float HeartLog = 0.f;

	const float Want = Steps[FMath::Min(Index, N - 1)].Fatigue;
	if (FMath::Abs(F->GetBase() - Want) > 0.5f) F->AddDebug(Want - F->GetBase());
	if (Phase == ESHPhase::Intro && AutoTime > 2.f) BeginTrial();
	if (Phase != ESHPhase::Driving) return;

	// The last step leaves them to the scheduler.
	Sym->bAuto = Index >= N - 1;
	if ((HeartLog += RealDt) > 5.f)
	{
		HeartLog = 0.f;
		UE_LOG(LogTemp, Log, TEXT("SmallHours symptomtest: fatigue %.0f, heart %.0f bpm at %.0f%%, active %s"), F->GetEffective(), Sym->HeartRate,
			Sym->HeartVolume * 100.f, *UEnum::GetValueAsString(Sym->GetActive()));
	}

	if (Index >= N)
	{
		if (Index == N)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours symptomtest: done, %d symptoms shown"), Sym->GetShownCount());
			Index++;
			Quit();
		}
		return;
	}
	Wait -= RealDt;
	if (Wait > 0.f) return;
	const FStep& St = Steps[Index];
	if (St.Type != ESHSymptom::None)
	{
		Sym->SetTestDuration(St.Hold);
		if (!Sym->Trigger(St.Type))
		{
			if ((Retry += RealDt) < 8.f) return;
			UE_LOG(LogTemp, Warning, TEXT("SmallHours symptomtest: couldn't start %s"), *UEnum::GetValueAsString(St.Type));
		}
		Sym->SetTestDuration(0.f);
	}
	if (St.Shot) Shot(St.Shot);
	Index++;
	Retry = 0.f;
	if (Index < N) Wait = Steps[Index].Wait;
}

// ---------------------------------------------------------------------------------------------
// Symptom clips (-shsymptomvideo): one short clip per symptom, recorded frame by frame at a fixed
// 30 fps (SHV_<clip>_<frame>.png in the screenshot folder) with the synth rendered offline in step
// with the frames (Saved/SymptomVideo/<clip>.wav), ready to be put together into videos.

namespace
{
	void SaveWav(const FString& Path, const TArray<int16>& Samples, int32 SampleRate)
	{
		TArray<uint8> Bytes;
		auto U32 = [&Bytes](uint32 V) { for (int32 I = 0; I < 4; ++I) Bytes.Add(uint8(V >> (8 * I))); };
		auto U16 = [&Bytes](uint16 V) { Bytes.Add(uint8(V)); Bytes.Add(uint8(V >> 8)); };
		const uint32 DataBytes = Samples.Num() * 2;
		Bytes.Append((const uint8*)"RIFF", 4); U32(36 + DataBytes); Bytes.Append((const uint8*)"WAVE", 4);
		Bytes.Append((const uint8*)"fmt ", 4); U32(16); U16(1); U16(1); U32(SampleRate); U32(SampleRate * 2); U16(2); U16(16);
		Bytes.Append((const uint8*)"data", 4); U32(DataBytes);
		Bytes.Append((const uint8*)Samples.GetData(), DataBytes);
		FFileHelper::SaveArrayToFile(Bytes, *Path);
	}
}

void ASHGameMode::UpdateSymptomVideo(float RealDt)
{
	AutoTime += RealDt;
	if (!Car) return;
	USHSymptoms* Sym = Car->GetSymptoms();
	USHEngineSynth* Synth = Car->GetAudio();
	if (Phantoms) Phantoms->bAuto = false;
	Sym->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	USHFatigueComponent* F = Car->GetFatigue();
	F->TestScale = 0.f;

	struct FClip
	{
		const TCHAR* Name; const TCHAR* Caption; ESHSymptom Type; float Fatigue; float Hold; float Lead; float Length; float Again;
		int32 Station = -2;        // radio: -2 leave it, -1 off
		float Distance = -1.f;     // where on the stage to start (cm), or < 0 to carry on
		bool bTuneSweep = false;   // radio: step through the dial every 4 s
		float Rain = -1.f;         // weather for the clip, or < 0 to leave it
		int32 Wipers = -1;         // ESHWiperMode at the start
		float WipersAutoAt = -1.f; // switch the wipers to auto this far in
		float TrafficAt = -1.f;    // send an oncoming car this far in...
		float TrafficAhead = 35000.f; // ...from this far ahead (cm)
		int32 HighBeam = -1;       // -1 leave, 0 dipped, 1 main beam
		float BrokenAhead = -1.f;  // a broken-down car this far past the clip's start (cm)
		float Fog = -1.f;          // fog for the clip, or < 0 to leave it
		float HighBeamAt = -1.f;   // main beam on this far in, and off again 3.5 s later
	};
	static const FClip SymptomClips[] = {
		{TEXT("01_yawn"), TEXT("Yawn  ·  from Tired (25)"), ESHSymptom::Yawn, 75.f, 0.f, 1.f, 8.5f, 0.f},
		{TEXT("02_ringing"), TEXT("Ringing in the ears  ·  from 35"), ESHSymptom::Tinnitus, 75.f, 7.f, 1.f, 9.f, 0.f},
		{TEXT("03_focus_gauges"), TEXT("Eyes won't focus: the gauges  ·  from Drowsy (45)"), ESHSymptom::FocusNear, 75.f, 6.f, 1.f, 8.f, 0.f},
		{TEXT("04_focus_road"), TEXT("Eyes won't focus: the road  ·  from 52"), ESHSymptom::FocusFar, 75.f, 6.f, 1.f, 8.f, 0.f},
		{TEXT("05_hypnic_jerk"), TEXT("Hypnic jerk  ·  from Drowsy (45)"), ESHSymptom::Jerk, 75.f, 0.f, 1.5f, 5.f, 0.f},
		{TEXT("06_edge_shadow"), TEXT("A shadow at the edge of vision  ·  from 55"), ESHSymptom::Shadow, 75.f, 0.f, 1.f, 6.f, 3.5f},
		{TEXT("07_double_vision"), TEXT("Double vision  ·  from 62"), ESHSymptom::DoubleVision, 75.f, 8.f, 1.f, 10.f, 0.f},
		{TEXT("08_head_nod"), TEXT("Head nod  ·  from Exhausted (65)"), ESHSymptom::Nod, 75.f, 5.5f, 1.f, 8.5f, 0.f},
		{TEXT("09_hearing_dropout"), TEXT("Hearing drops out  ·  from 66"), ESHSymptom::Deafness, 75.f, 4.5f, 1.f, 7.f, 0.f},
		{TEXT("10_intrusive_thought"), TEXT("Intrusive thought  ·  from 68"), ESHSymptom::Thought, 75.f, 0.f, 1.f, 7.5f, 0.f},
		{TEXT("11_road_breathes"), TEXT("The road breathes  ·  from 80"), ESHSymptom::Vertigo, 92.f, 9.f, 1.f, 11.f, 0.f},
	};
	static const FClip RadioClips[] = {
		{TEXT("R1_overnight"), TEXT("94.2 Overnight  ·  ambient piano"), ESHSymptom::None, 38.f, 0.f, 0.f, 16.f, 0.f, 0, 10000.f},
		{TEXT("R2_late_jazz"), TEXT("97.6 Late jazz"), ESHSymptom::None, 38.f, 0.f, 0.f, 16.f, 0.f, 1, 350000.f},
		{TEXT("R3_night_talk"), TEXT("103.1 Night talk  ·  a phone-in"), ESHSymptom::None, 38.f, 0.f, 0.f, 14.f, 0.f, 2, 780000.f},
		{TEXT("R4_out_of_range"), TEXT("Driving out of range: a spur cuts off 94.2"), ESHSymptom::None, 38.f, 0.f, 0.f, 16.f, 0.f, 0, 200000.f},
		{TEXT("R5_tuning"), TEXT("Turning the dial (T)"), ESHSymptom::None, 38.f, 0.f, 0.f, 17.f, 0.f, -1, 70000.f, true},
	};
	static const FClip RainClips[] = {
		{TEXT("W1_downpour"), TEXT("Rain  ·  a downpour in the high forest"), ESHSymptom::None, 38.f, 0.f, 0.f, 14.f, 0.f, -1, 350000.f, false, 0.95f, int32(ESHWiperMode::Auto)},
		{TEXT("W2_wipers_off"), TEXT("Wipers off (I): the screen beads over"), ESHSymptom::None, 38.f, 0.f, 0.f, 13.f, 0.f, -1, 420000.f, false, 0.8f, int32(ESHWiperMode::Off), 7.f},
		{TEXT("W3_drizzle"), TEXT("Drizzle  ·  intermittent wipers"), ESHSymptom::None, 38.f, 0.f, 0.f, 14.f, 0.f, -1, 610000.f, false, 0.22f, int32(ESHWiperMode::Auto)},
	};
	static const FClip TrafficClips[] = {
		{TEXT("T1_oncoming"), TEXT("Oncoming traffic  ·  its lights come round the bend first"), ESHSymptom::None, 38.f, 0.f, 0.f, 14.f, 0.f, -1, 300000.f, false, 0.f, int32(ESHWiperMode::Auto), -1.f, 0.5f, 38000.f, 0},
		{TEXT("T2_main_beam"), TEXT("Main beam up: it flashes you, and the dazzle lingers"), ESHSymptom::None, 70.f, 0.f, 0.f, 15.f, 0.f, -1, 520000.f, false, 0.f, int32(ESHWiperMode::Auto), -1.f, 0.5f, 38000.f, 1},
		{TEXT("T3_wet_glare"), TEXT("Headlights through a wet screen"), ESHSymptom::None, 38.f, 0.f, 0.f, 14.f, 0.f, -1, 390000.f, false, 0.6f, int32(ESHWiperMode::Auto), -1.f, 0.5f, 38000.f, 0},
		{TEXT("T4_broken_down"), TEXT("A car broken down on the verge, hazards flashing"), ESHSymptom::None, 38.f, 0.f, 0.f, 14.f, 0.f, -1, 300000.f, false, 0.35f, int32(ESHWiperMode::Auto), -1.f, -1.f, 38000.f, 0, 24000.f, 0.f},
		{TEXT("T5_fog_bank"), TEXT("Fog on the Pass: main beam comes back as a white wall"), ESHSymptom::None, 38.f, 0.f, 0.f, 15.f, 0.f, -1, 650000.f, false, 0.f, int32(ESHWiperMode::Auto), -1.f, 0.5f, 30000.f, 0, -1.f, 0.85f, 2.f},
	};
	const FClip* Clips = bTrafficVideo ? TrafficClips : bRainVideo ? RainClips : bRadioVideo ? RadioClips : SymptomClips;
	const int32 N = bTrafficVideo ? int32(UE_ARRAY_COUNT(TrafficClips)) : bRainVideo ? int32(UE_ARRAY_COUNT(RainClips)) : bRadioVideo ? int32(UE_ARRAY_COUNT(RadioClips)) : int32(UE_ARRAY_COUNT(SymptomClips));
	static int32 Index = -1;          // -1: getting up to speed
	static float ClipTime = 0.f;
	static float Gap = 10.f;          // unrecorded time before the next clip
	static int32 Frame = 0;
	static bool bTriggered = false, bAgain = false;
	static bool bAudioOffline = false;
	static double AudioTime = 0.0;
	static int64 SamplesMade = 0;
	static TArray<int16> Recorded;
	static TArray<float> RadioOnly;
	static TArray<float> Block;

	const float Want = Clips[FMath::Clamp(Index, 0, N - 1)].Fatigue;   // during a gap, Index is already the next clip
	if (FMath::Abs(F->GetBase() - Want) > 0.5f) F->AddDebug(Want - F->GetBase());
	if (Phase == ESHPhase::Intro && AutoTime > 2.f) BeginTrial();
	if (Phase != ESHPhase::Driving || !Synth) return;

	// The synth renders here, in step with the frames, not to the audio device.
	if (!bAudioOffline)
	{
		Synth->Stop();
		bAudioOffline = true;
		AudioTime = 0.0;
		SamplesMade = 0;
	}
	const float SR = Synth->GetSampleRate();
	AudioTime += RealDt;
	const int64 Target = int64(AudioTime * SR);
	const int32 Count = int32(Target - SamplesMade);
	SamplesMade = Target;
	if (Count > 0)
	{
		Block.SetNumUninitialized(Count);
		RadioOnly.Reset();
		Synth->RadioTap = bRadioVideo ? &RadioOnly : nullptr;
		Synth->RenderOffline(Block.GetData(), Count);
		Synth->RadioTap = nullptr;
	}
	const bool bRecording = Index >= 0 && Index < N && Gap <= 0.f;
	if (bRecording && Count > 0)
	{
		for (float V : Block) Recorded.Add(int16(FMath::Clamp(V, -1.f, 1.f) * 32767.f));
		static TArray<int16> RadioRec;
		if (ClipTime == 0.f) RadioRec.Reset();
		for (float V : RadioOnly) RadioRec.Add(int16(FMath::Clamp(V, -1.f, 1.f) * 32767.f));
		if (bRadioVideo && ClipTime + RealDt >= Clips[Index].Length)
		{
			SaveWav(FPaths::ProjectSavedDir() / TEXT("SymptomVideo") / FString(Clips[Index].Name) + TEXT("_radio.wav"), RadioRec, int32(Synth->GetSampleRate()));
		}
	}

	if (Index >= N)
	{
		if (Index == N)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours symptomvideo: done"));
			Index++;
			Quit();
		}
		return;
	}

	if (!bRecording)
	{
		// Get into place for the next clip during the gap, so the recording starts settled.
		static int32 Prepared = -1;
		const int32 Upcoming = FMath::Max(Index, 0);
		if (Prepared != Upcoming && Upcoming < N)
		{
			Prepared = Upcoming;
			if (Clips[Upcoming].Rain >= 0.f) ForcedRain = Clips[Upcoming].Rain;
			ForcedFog = Clips[Upcoming].Fog;
			if (Clips[Upcoming].Wipers >= 0 && Car->GetRain()) Car->GetRain()->SetWiperMode(ESHWiperMode(Clips[Upcoming].Wipers));
			if (Clips[Upcoming].Distance >= 0.f) AutoTeleport(Clips[Upcoming].Distance);
			if (Clips[Upcoming].Station > -2) Car->SetRadioStation(Clips[Upcoming].Station);
			if (Clips[Upcoming].HighBeam >= 0 && Car->IsHighBeam() != (Clips[Upcoming].HighBeam == 1)) Car->ToggleHighBeam();
			if (Clips[Upcoming].BrokenAhead > 0.f && Traffic) Traffic->PlaceBrokenDownAt(Clips[Upcoming].Distance + Clips[Upcoming].BrokenAhead);
		}
		Gap -= RealDt;
		if (Gap <= 0.f)
		{
			if (Index < 0) Index = 0;
			ClipTime = 0.f;
			Frame = 0;
			bTriggered = bAgain = false;
			Recorded.Reset();
			VideoCaption = Clips[Index].Caption;
		}
		return;
	}

	const FClip& Clip = Clips[Index];
	auto Crossed = [&](float Period, float Offset) { return FMath::FloorToInt((ClipTime + Offset) / Period) != FMath::FloorToInt((ClipTime - RealDt + Offset) / Period); };
	if (Clip.bTuneSweep && ClipTime > 0.f && Crossed(4.f, 3.5f)) Car->NextRadioStation();
	if (Clip.WipersAutoAt > 0.f && ClipTime >= Clip.WipersAutoAt && ClipTime - RealDt < Clip.WipersAutoAt && Car->GetRain()) Car->GetRain()->SetWiperMode(ESHWiperMode::Auto);
	if (bRadioVideo && Crossed(1.f, 0.f))
	{
		UE_LOG(LogTemp, Log, TEXT("SmallHours radio log: %s t=%.1f station=%d signal=%.2f"), Clip.Name, ClipTime, Car->GetRadioStation(), Car->GetRadioSignal());
	}
	if (Clip.TrafficAt >= 0.f && ClipTime >= Clip.TrafficAt && ClipTime - RealDt < Clip.TrafficAt && Traffic) Traffic->SpawnAhead(Clip.TrafficAhead);
	if (Clip.HighBeamAt >= 0.f)
	{
		for (const float At : {Clip.HighBeamAt, Clip.HighBeamAt + 3.5f})
		{
			if (ClipTime >= At && ClipTime - RealDt < At) Car->ToggleHighBeam();
		}
	}
	if (bTrafficVideo && Crossed(0.5f, 0.f) && Traffic)
	{
		UE_LOG(LogTemp, Log, TEXT("SmallHours traffic log: %s t=%.1f glare=%.2f dazzle=%.2f level=%.2f"), Clip.Name, ClipTime, Traffic->GetGlare(), Car->GetDazzle(), Traffic->GetPassLevel());
	}
	if (Clip.Type == ESHSymptom::None) bTriggered = true;
	if (!bTriggered && ClipTime >= Clip.Lead)
	{
		Sym->SetTestDuration(Clip.Hold);
		bTriggered = Sym->Trigger(Clip.Type);
		Sym->SetTestDuration(0.f);
	}
	if (Clip.Again > 0.f && !bAgain && ClipTime >= Clip.Again && Sym->GetActive() == ESHSymptom::None)
	{
		bAgain = Sym->Trigger(Clip.Type);
	}
	FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SHV_%s_%05d"), Clip.Name, Frame), true, false);
	Frame++;
	ClipTime += RealDt;
	if (ClipTime >= Clip.Length)
	{
		const FString Wav = FPaths::ProjectSavedDir() / TEXT("SymptomVideo") / FString(Clip.Name) + TEXT(".wav");
		SaveWav(Wav, Recorded, int32(SR));
		UE_LOG(LogTemp, Log, TEXT("SmallHours symptomvideo: %s, %d frames, %d samples at %.0f Hz"), Clip.Name, Frame, Recorded.Num(), SR);
		Sym->Clear();
		VideoCaption.Reset();
		Index++;
		Gap = 4.f;   // lets the heart settle and the view adjust to the next clip's fatigue
	}
}

// ---------------------------------------------------------------------------------------------
// Look test (-shlooktest [-shlookname=X]): a screenshot of each part of the stage at the starting
// fatigue, then a few at higher fatigue, for comparing the look before and after a change.

void ASHGameMode::UpdateCarTest(float RealDt)
{
	// The cockpit from every way the driver can look, then the car from outside: with the body off, to see how the
	// cockpit's parts meet, and whole.
	AutoTime += RealDt;
	if (!Car || !Road) return;
	if (Phase == ESHPhase::Intro && AutoTime > 1.5f) BeginTrial();
	if (Phase != ESHPhase::Driving) return;
	Car->bSuppressMicrosleeps = true;
	struct FShot { const TCHAR* Label; float Yaw, Pitch; FVector Cam; bool bInterior, bExterior; };
	auto Look = [](const TCHAR* L, float Y, float P) { return FShot{L, Y, P, FVector::ZeroVector, true, false}; };
	auto Out = [](const TCHAR* L, const FVector& At, bool bI, bool bE) { return FShot{L, 0.f, 0.f, At, bI, bE}; };
	static const TArray<FShot> Shots = {
		Look(TEXT("ahead"), 0.f, 0.f), Look(TEXT("left60"), -60.f, -10.f), Look(TEXT("left100"), -100.f, -5.f), Look(TEXT("left110_down"), -110.f, -30.f),
		Look(TEXT("right45"), 45.f, -8.f), Look(TEXT("right80"), 80.f, -15.f), Look(TEXT("right110"), 110.f, -20.f), Look(TEXT("right110_down"), 110.f, -42.f),
		Look(TEXT("down"), 0.f, -45.f), Look(TEXT("down_centre"), 35.f, -45.f), Look(TEXT("up_left"), -35.f, 28.f), Look(TEXT("up_right"), 35.f, 28.f),
		Out(TEXT("cut_left"), FVector(10.f, -420.f, 260.f), true, false), Out(TEXT("cut_front"), FVector(380.f, 160.f, 300.f), true, false),
		Out(TEXT("cut_top"), FVector(-10.f, 0.f, 520.f), true, false), Out(TEXT("cut_rear"), FVector(-380.f, -220.f, 280.f), true, false),
		Out(TEXT("body_front"), FVector(520.f, -380.f, 170.f), false, true), Out(TEXT("body_side"), FVector(0.f, -600.f, 130.f), false, true),
		Out(TEXT("body_rear"), FVector(-520.f, 380.f, 190.f), false, true), Out(TEXT("body_high"), FVector(260.f, -330.f, 420.f), false, true),
	};
	static int32 Index = -1;
	static float Timer = 1.5f;
	static bool bShot = false;
	static FString Name;
	if (Name.IsEmpty() && !FParse::Value(FCommandLine::Get(), TEXT("shcarname="), Name)) Name = TEXT("car");
	Timer -= RealDt;
	if (Timer > 0.f) return;
	if (Index >= 0 && Index < Shots.Num() && !bShot)
	{
		bShot = true;
		Timer = 0.3f;
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_C%02d_%s_%s"), Index, Shots[Index].Label, *Name), true, false);
		return;
	}
	bShot = false;
	if (++Index >= Shots.Num())
	{
		UE_LOG(LogTemp, Log, TEXT("SmallHours cartest: done"));
		Quit();
		Index = 1 << 20;
		return;
	}
	const FShot& S = Shots[Index];
	if (S.Cam.IsZero()) Car->TestView(S.Yaw, S.Pitch);
	else
	{
		const FVector Target(-20.f, 0.f, S.bExterior ? 70.f : 95.f);
		Car->TestCamera(S.Cam, (Target - S.Cam).Rotation(), S.bInterior, S.bExterior);
	}
	Timer = 1.2f;   // the exposure, the shadows and Lumen settle
}

void ASHGameMode::UpdateLookTest(float RealDt)
{
	AutoTime += RealDt;
	if (!Car || !Road) return;
	if (Phantoms) Phantoms->bAuto = false;
	Car->GetSymptoms()->bAuto = false;
	Car->bSuppressMicrosleeps = true;
	USHFatigueComponent* F = Car->GetFatigue();
	F->TestScale = 0.f;
	if (Phase == ESHPhase::Intro && AutoTime > 1.5f) BeginTrial();
	if (Phase != ESHPhase::Driving) return;

	static FString Name;
	if (Name.IsEmpty() && !FParse::Value(FCommandLine::Get(), TEXT("shlookname="), Name)) Name = TEXT("look");
	struct FShot { float Distance; float Fatigue; bool bHigh; const TCHAR* Label; };
	static const FShot Shots[] = {
		{100000.f, 35.f, false, TEXT("forest")},
		{100000.f, 35.f, true, TEXT("forest_high")},
		{280000.f, 35.f, false, TEXT("ledge")},
		{-1.f, 35.f, false, TEXT("layby")},
		{540000.f, 35.f, false, TEXT("ledge2")},
		{750000.f, 35.f, false, TEXT("descent")},
		{750000.f, 60.f, false, TEXT("descent_f60")},
		{280000.f, 80.f, false, TEXT("ledge_f80")},
	};
	constexpr int32 N = UE_ARRAY_COUNT(Shots);
	static int32 Index = -1;
	static float Timer = 0.f;
	static bool bShotTaken = false;
	Timer -= RealDt;
	if (Timer > 0.f || Index > N) return;
	if (Index >= 0 && Index < N && !bShotTaken)
	{
		// Take the picture, and move on only once it has been drawn.
		bShotTaken = true;
		Timer = 0.25f;
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("SH_L%d_%s_%s"), Index, Shots[Index].Label, *Name), true, false);
		UE_LOG(LogTemp, Log, TEXT("SmallHours looktest: %s, fatigue %.0f, %.0f km/h"), Shots[Index].Label, F->GetEffective(), Car->GetSpeedKmh());
		return;
	}
	bShotTaken = false;
	Index++;
	if (Index >= N)
	{
		UE_LOG(LogTemp, Log, TEXT("SmallHours looktest: done"));
		Index = N + 1;
		Quit();
		return;
	}
	const FShot& S = Shots[Index];
	F->AddDebug(S.Fatigue - F->GetBase());
	if (Car->IsHighBeam() != S.bHigh) Car->ToggleHighBeam();
	const bool bMove = Index == 0 || S.Distance != Shots[Index - 1].Distance;
	if (bMove) AutoTeleport(S.Distance < 0.f ? Road->GetRestStopCenter() - 20000.f : S.Distance);
	Timer = bMove ? 6.f : 3.f;
}
