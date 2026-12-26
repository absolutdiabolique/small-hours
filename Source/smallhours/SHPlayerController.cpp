#include "SHPlayerController.h"
#include "SHGameMode.h"
#include "SHCarPawn.h"
#include "SHFatigueComponent.h"
#include "SHRoad.h"
#include "SHTraffic.h"

#include "Engine/World.h"
#include "InputCoreTypes.h"
#include "Misc/App.h"

ASHPlayerController::ASHPlayerController()
{
	bShouldPerformFullTickWhenPaused = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	bShowMouseCursor = false;
}

void ASHPlayerController::BeginPlay()
{
	Super::BeginPlay();
	SetInputMode(FInputModeGameOnly());
	bShowMouseCursor = false;
}

void ASHPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);   // processes input, so key states below are fresh

	ASHGameMode* GM = GetWorld() ? Cast<ASHGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM) return;
	ASHCarPawn* Car = GM->GetCar();
	const float RealDt = FMath::Min(float(FApp::GetDeltaTime()), 0.1f);

	// Debug / testing keys (always available).
	if (Pressed(EKeys::F1)) GM->bShowDebug = !GM->bShowDebug;
	if (Car)
	{
		if (Pressed(EKeys::F2)) Car->GetFatigue()->AddDebug(10.f);
		if (Pressed(EKeys::F3)) Car->GetFatigue()->AddDebug(-10.f);
		if (Pressed(EKeys::LeftBracket)) Car->AdjustExposure(-0.25f);
		if (Pressed(EKeys::RightBracket)) Car->AdjustExposure(0.25f);
	}
	if (Pressed(EKeys::F8)) GM->DebugAdvanceClock(15.f);

	const bool bConfirm = Pressed(EKeys::Enter) || Pressed(EKeys::SpaceBar) || Pressed(EKeys::Gamepad_FaceButton_Bottom);
	const bool bBack = Pressed(EKeys::Escape) || Pressed(EKeys::Gamepad_FaceButton_Right);
	const bool bPause = Pressed(EKeys::Escape) || Pressed(EKeys::P) || Pressed(EKeys::Gamepad_Special_Right);

	// --- menus
	if (GM->GetMenu() != ESHMenu::None)
	{
		int32 Move = 0, Adjust = 0;
		if (Pressed(EKeys::Up) || Pressed(EKeys::W) || Pressed(EKeys::Gamepad_DPad_Up)) Move = -1;
		if (Pressed(EKeys::Down) || Pressed(EKeys::S) || Pressed(EKeys::Gamepad_DPad_Down)) Move = 1;
		if (Pressed(EKeys::Left) || Pressed(EKeys::A) || Pressed(EKeys::Gamepad_DPad_Left)) Adjust = -1;
		if (Pressed(EKeys::Right) || Pressed(EKeys::D) || Pressed(EKeys::Gamepad_DPad_Right)) Adjust = 1;
		// left stick, with repeat
		const float SY = Axis(EKeys::Gamepad_LeftY), SX = Axis(EKeys::Gamepad_LeftX);
		StickRepeat -= RealDt;
		if (StickRepeat <= 0.f)
		{
			if (SY > 0.6f) { Move = -1; StickRepeat = 0.25f; }
			else if (SY < -0.6f) { Move = 1; StickRepeat = 0.25f; }
			else if (SX > 0.6f) { Adjust = 1; StickRepeat = 0.25f; }
			else if (SX < -0.6f) { Adjust = -1; StickRepeat = 0.25f; }
		}
		if (FMath::Abs(SY) < 0.3f && FMath::Abs(SX) < 0.3f) StickRepeat = 0.f;

		if (Move) GM->MenuMove(Move);
		if (Adjust) GM->MenuAdjust(Adjust);
		if (bConfirm) GM->MenuConfirm();
		else if (bBack || Pressed(EKeys::P) || Pressed(EKeys::Gamepad_Special_Right)) GM->MenuBack();
		if (Car) Car->SetDriverInput(FSHDriverInput());
		return;
	}

	if (bPause)
	{
		GM->TogglePause();
		return;
	}

	switch (GM->GetPhase())
	{
	case ESHPhase::Intro:
		if (FParse::Param(FCommandLine::Get(), TEXT("shdrifttest"))) GM->BeginTrial();
		if (!GM->IsStory() && (Pressed(EKeys::Z) || Pressed(EKeys::Gamepad_FaceButton_Top)))
		{
			GM->EnterZen();
			return;
		}
		if (!GM->IsStory() && (Pressed(EKeys::S) || Pressed(EKeys::Gamepad_FaceButton_Left)))
		{
			GM->OpenStoryMenu();
			return;
		}
		if (bConfirm || Pressed(EKeys::W) || Pressed(EKeys::Up) || Pressed(EKeys::Gamepad_RightTrigger))
		{
			GM->BeginTrial();
		}
		if (Car) Car->SetDriverInput(FSHDriverInput());
		return;
	case ESHPhase::Napping:
		if (bConfirm) GM->SkipNap();
		if (Car) Car->SetDriverInput(FSHDriverInput());
		return;
	default:
		break;
	}
	if (!Car) return;

	// --- -shdrifttest: scripted handling manoeuvres on open ground, logged every 0.1 s
	static const bool bDriftTest = FParse::Param(FCommandLine::Get(), TEXT("shdrifttest"));
	if (bDriftTest && GM->GetRoad())
	{
		RunDriftTest(Car, GM, RealDt);
		return;
	}

	// --- self-test autopilot: keep the left lane at ~85 km/h, then steer off the road
	if (GM->IsAutoTest() || GM->IsPhantomTest() || GM->IsRouteTest())
	{
		FSHDriverInput In;
		if (GM->GetRoad())
		{
			// Lane keeping. After the autopilot phase it keeps going, a little faster, without ever
			// braking: the game mode drops a fallen tree across the road ahead.
			// It slows for the bends; the look-ahead shortens in the tight ones so it doesn't cut across.
			const FSHRoadQuery& Q = Car->GetRoadInfo();
			const ASHRoad* Road = GM->GetRoad();
			const float Look = FMath::Clamp(Car->GetSpeedKmh() / 3.6f * 100.f, 900.f, 2500.f);
			float LaneLat = ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f;
			if (const ASHTraffic* T = GM->GetTraffic())
			{
				// Give a broken-down car on the verge some room.
				const float ToBroken = T->GetBrokenDownDistance() - (Q.Distance + Look);
				if (T->GetBrokenDownDistance() >= 0.f && ToBroken > -1500.f && ToBroken < 12000.f) LaneLat -= ASHRoad::DriveSide * 90.f;
			}
			const FVector Target = Road->LocationAt(Q.Distance + Look, LaneLat);
			const FVector To = (Target - Car->GetActorLocation()).GetSafeNormal2D();
			const float Err = FMath::FindDeltaAngleDegrees(Car->GetActorRotation().Yaw, To.Rotation().Yaw);
			// Pure pursuit: the front-wheel angle that arcs the car onto the target point.
			const float WheelDeg = FMath::RadiansToDegrees(FMath::Atan(2.f * 2.62f * FMath::Sin(FMath::DegreesToRadians(Err)) / (Look / 100.f)));
			In.Steer = FMath::Clamp(Car->SteerForRoadWheel(WheelDeg), -1.f, 1.f);
			const float Want = FMath::Min(GM->IsAutoPilot() ? FMath::Min(85.f, Road->AdvisorySpeedKmh(Q.Distance)) : 100.f, GM->GetAutoSpeedCap());
			In.Throttle = Car->GetSpeedKmh() < Want ? 1.f : 0.f;
			In.Brake = Car->GetSpeedKmh() > Want + 6.f ? FMath::Clamp((Car->GetSpeedKmh() - Want) / 20.f, 0.2f, 1.f) : 0.f;
		}
		Car->SetDriverInput(In);
		return;
	}

	// --- driving
	FSHDriverInput In;
	const float DeadZone = 0.12f;
	auto Dz = [DeadZone](float V) { return FMath::Abs(V) < DeadZone ? 0.f : (V - FMath::Sign(V) * DeadZone) / (1.f - DeadZone); };
	In.Throttle = FMath::Max(Down(EKeys::W) || Down(EKeys::Up) ? 1.f : 0.f, Axis(EKeys::Gamepad_RightTriggerAxis));
	In.Brake = FMath::Max(Down(EKeys::S) || Down(EKeys::Down) ? 1.f : 0.f, Axis(EKeys::Gamepad_LeftTriggerAxis));
	float Steer = (Down(EKeys::D) || Down(EKeys::Right) ? 1.f : 0.f) - (Down(EKeys::A) || Down(EKeys::Left) ? 1.f : 0.f);
	const float Stick = Dz(Axis(EKeys::Gamepad_LeftX));
	In.bDigitalSteer = true;   // keys (or nothing held); the stick below is analogue
	if (FMath::Abs(Stick) > FMath::Abs(Steer))
	{
		Steer = Stick * FMath::Abs(Stick) * 0.4f + Stick * 0.6f;
		In.bDigitalSteer = false;
	}
	In.Steer = FMath::Clamp(Steer, -1.f, 1.f);
	In.Handbrake = (Down(EKeys::SpaceBar) || Down(EKeys::Gamepad_FaceButton_Right)) ? 1.f : 0.f;

	float MX = 0.f, MY = 0.f;
	GetInputMouseDelta(MX, MY);
	In.LookX = MX * 0.6f + Dz(Axis(EKeys::Gamepad_RightX)) * 140.f * RealDt;
	In.LookY = MY * 0.6f + Dz(Axis(EKeys::Gamepad_RightY)) * 100.f * RealDt;
	Car->SetDriverInput(In);

	// Cabin controls.
	if (Pressed(EKeys::L) || Pressed(EKeys::Gamepad_DPad_Up)) Car->ToggleHighBeam();
	if (Pressed(EKeys::H) || Pressed(EKeys::Gamepad_DPad_Left)) Car->ToggleHeater();
	if (Pressed(EKeys::O) || Pressed(EKeys::Gamepad_DPad_Right)) Car->ToggleWindow();
	if (Pressed(EKeys::M)) Car->ToggleGearbox();
	if (Pressed(EKeys::T) || Pressed(EKeys::Gamepad_DPad_Down)) Car->NextRadioStation();
	if (Pressed(EKeys::I) || Pressed(EKeys::Gamepad_LeftThumbstick)) Car->CycleWipers();
	if (Pressed(EKeys::E) || Pressed(EKeys::Gamepad_RightShoulder)) Car->ShiftUp();
	if (Pressed(EKeys::Q) || Pressed(EKeys::Gamepad_LeftShoulder)) Car->ShiftDown();

	// Rest stop and checkpoints.
	if (Pressed(EKeys::N) || Pressed(EKeys::Gamepad_FaceButton_Top)) GM->RequestNapMenu();
	if (Pressed(EKeys::C)) GM->RequestCoffee();
	if (Pressed(EKeys::F)) GM->RequestFuel();
	if (GM->IsZen() || GM->IsStory())
	{
		if (Pressed(EKeys::R) || Pressed(EKeys::Gamepad_FaceButton_Left)) GM->ZenBackOnRoad();
	}
	else if (Pressed(EKeys::K) || Pressed(EKeys::Gamepad_FaceButton_Left)) GM->RequestCheckpoint();
}

void ASHPlayerController::RunDriftTest(ASHCarPawn* Car, ASHGameMode* GM, float RealDt)
{
	struct FScenario { const TCHAR* Name; float Kmh; float Duration; };
	static const FScenario Scenarios[] = {
		{TEXT("lanekeep-100"), 100.f, 12.f},
		{TEXT("handbrake-letgo"), 70.f, 4.f},
		{TEXT("handbrake-catch"), 70.f, 4.f},
		{TEXT("brake-in-bend"), 90.f, 4.f},
		{TEXT("liftoff-in-bend"), 100.f, 4.f},
		{TEXT("power-from-15"), 15.f, 4.f},
		{TEXT("handbrake-power-drift"), 50.f, 6.f},
		{TEXT("slalom-keys-80"), 80.f, 7.f},
		{TEXT("gravel-handbrake-catch"), 60.f, 4.f},
		{TEXT("held-drift-stick"), 55.f, 7.f},
	};
	static int32 Index = -1;
	static float T = -3.f, NextLog = 0.f;
	if (Index >= int32(UE_ARRAY_COUNT(Scenarios))) return;
	const ASHRoad* Road = GM->GetRoad();
	Car->bHandlingTest = true;
	const float Dt = FMath::Min(GetWorld()->GetDeltaSeconds(), 0.05f);
	T += Dt;
	FSHDriverInput In;
	In.bDigitalSteer = true;
	if (Index < 0 && T < 0.f)
	{
		Car->GetFatigue()->AddDebug(-100.f);
		Car->SetDriverInput(In);
		return;
	}
	if (Index < 0 || T >= Scenarios[Index].Duration)
	{
		Index++;
		if (Index >= int32(UE_ARRAY_COUNT(Scenarios)))
		{
			UE_LOG(LogTemp, Log, TEXT("SHDRIFT done"));
			ConsoleCommand(TEXT("quit"));
			return;
		}
		T = 0.f;
		NextLog = 0.f;
		const float D = 150000.f;
		Car->TestPlace(Road->LocationAt(D, ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f) + FVector(0, 0, 80.f), Road->YawAt(D), Scenarios[Index].Kmh);
		Car->TestSurface = Index == 8 ? ESHSurface::Gravel : ESHSurface::Asphalt;
		UE_LOG(LogTemp, Log, TEXT("SHDRIFT ---- %s"), Scenarios[Index].Name);
	}
	const float Beta = Car->GetSlipAngleDeg();
	// A keyboard driver catching a slide: hold the key against the way the car is swinging, let go
	// once it is coming back.
	auto Catch = [&]() { const float Lead = Beta + 0.25f * Car->GetYawRateDeg(); return Lead > 4.f ? -1.f : (Lead < -4.f ? 1.f : 0.f); };
	auto LaneKeep = [&]()
	{
		const FSHRoadQuery& Q = Car->GetRoadInfo();
		const float Look = FMath::Clamp(Car->GetSpeedKmh() / 3.6f * 100.f, 900.f, 2500.f);
		const FVector Target = Road->LocationAt(Q.Distance + Look, ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f);
		const FVector To = (Target - Car->GetActorLocation()).GetSafeNormal2D();
		const float Err = FMath::FindDeltaAngleDegrees(Car->GetActorRotation().Yaw, To.Rotation().Yaw);
		const float WheelDeg = FMath::RadiansToDegrees(FMath::Atan(2.f * 2.62f * FMath::Sin(FMath::DegreesToRadians(Err)) / (Look / 100.f)));
		In.Steer = FMath::Clamp(Car->SteerForRoadWheel(WheelDeg), -1.f, 1.f);
		In.bDigitalSteer = false;
	};
	switch (Index)
	{
	case 0: LaneKeep(); In.Throttle = Car->GetSpeedKmh() < 100.f ? 1.f : 0.f; break;
	case 1: if (T < 0.5f) { In.Steer = 1.f; In.Handbrake = 1.f; } break;
	case 2: if (T < 0.5f) { In.Steer = 1.f; In.Handbrake = 1.f; } else { In.Steer = Catch(); In.Throttle = 0.3f; } break;
	case 3: In.Steer = 0.6f; In.bDigitalSteer = false; In.Throttle = T < 1.f ? 0.4f : 0.f; In.Brake = (T >= 1.f && T < 2.5f) ? 1.f : 0.f; break;
	case 4: In.Steer = 0.9f; In.bDigitalSteer = false; In.Throttle = T < 1.5f ? 1.f : 0.f; break;
	case 5: In.Steer = 1.f; In.Throttle = 1.f; break;
	case 6: if (T < 0.8f) { In.Steer = 1.f; In.Handbrake = 1.f; } else { In.Steer = Catch(); In.Throttle = 1.f; } break;
	case 7: In.Steer = (FMath::FloorToInt(T / 1.2f) % 2) ? -1.f : 1.f; In.Throttle = 0.5f; break;
	case 8: if (T < 0.8f) { In.Steer = 1.f; In.Handbrake = 1.f; } else { In.Steer = Catch(); In.Throttle = 0.3f; } break;
	case 9:
		// A driver holding about 25 deg of drift with the stick and the throttle.
		if (T < 0.6f) { In.Steer = 1.f; In.Handbrake = 1.f; }
		else
		{
			In.bDigitalSteer = false;
			In.Steer = FMath::Clamp(0.05f * (Beta - 25.f) * -1.f - 0.012f * (Car->GetYawRateDeg() - 45.f), -1.f, 1.f);
			In.Throttle = FMath::Clamp(0.55f + 0.05f * (25.f - Beta), 0.f, 1.f);
		}
		break;
	}
	Car->SetDriverInput(In);
	if (T >= NextLog)
	{
		NextLog += 0.1f;
		UE_LOG(LogTemp, Log, TEXT("SHDRIFT t=%.1f hdg=%6.0f %s"), T, Car->GetHeading(), *Car->TestReport());
	}
}
