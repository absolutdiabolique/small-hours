#include "SHPhantoms.h"
#include "SHCarPawn.h"
#include "SHRoad.h"
#include "SHGameMode.h"
#include "SHFatigueComponent.h"
#include "SHEngineSynth.h"
#include "SHMeshKit.h"
#include "SHAssets.h"
#include "SHTypes.h"

#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Components/PointLightComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "Misc/App.h"

namespace
{
	/** A tall, thin, faceless figure, 1.95 m. Facing +X. */
	void BuildFigure(FSHMeshKit& K)
	{
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			K.Beam(FVector(0.f, Side * 8.f, 98.f), FVector(1.f, Side * 9.f, 2.f), 6.f, 7.f, 5.f);
			K.Beam(FVector(0.f, Side * 28.f, 150.f), FVector(3.f, Side * 32.f, 76.f), 5.f, 5.5f, 4.5f);   // long arms
		}
		K.RoundedBox(FVector(0.f, 0.f, 126.f), FVector(12.f, 24.f, 31.f), 10.f);
		K.Cylinder(FVector(0.f, 0.f, 160.f), FRotator(90.f, 0, 0), 5.f, 10.f, 12);
		K.RoundedBox(FVector(0.f, 0.f, 178.f), FVector(11.5f, 10.f, 14.f), 9.f);
	}

	/** Someone sitting upright in the passenger seat, in the car's frame (seat at Y +38). */
	void BuildPassenger(FSHMeshKit& K)
	{
		const float Y = 38.f;
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			K.Beam(FVector(-52.f, Y + Side * 9.f, 66.f), FVector(-10.f, Y + Side * 9.f, 64.f), 7.f, 7.5f, 6.f);     // thighs
			K.Beam(FVector(-10.f, Y + Side * 9.f, 64.f), FVector(-4.f, Y + Side * 9.f, 18.f), 5.f, 5.5f, 4.5f);      // shins
			K.Beam(FVector(-44.f, Y + Side * 19.f, 112.f), FVector(-30.f, Y + Side * 15.f, 82.f), 4.f, 4.5f, 3.5f); // upper arms
			K.Beam(FVector(-30.f, Y + Side * 15.f, 82.f), FVector(-14.f, Y + Side * 9.f, 72.f), 3.5f, 4.f, 3.f);    // forearms on the lap
		}
		K.RoundedBox(FVector(-48.f, Y, 92.f), FVector(10.f, 19.f, 26.f), 9.f, FRotator(-6.f, 0, 0));
		K.Cylinder(FVector(-42.f, Y - 1.f, 121.f), FRotator(90.f, 0, 0), 5.f, 9.f, 12);
	}

	/** The head, leaning forward a little and turned towards the driver. */
	void BuildPassengerHead(FSHMeshKit& K)
	{
		K.RoundedBox(FVector(-38.f, 35.f, 133.f), FVector(10.f, 8.5f, 12.5f), 8.f, FRotator(-8.f, -60.f, 0));
	}

	const TCHAR* SignTexts[] = {
		TEXT("WAKE UP"),
		TEXT("YOU ARE ASLEEP"),
		TEXT("TURN BACK"),
		TEXT("TC3  THE PASS  412 km"),
		TEXT("NO EXIT"),
		TEXT("02:40"),
		TEXT("YOU WERE HERE BEFORE"),
	};
	const TCHAR* ClockTexts[] = {TEXT("03:33"), TEXT("02:40"), TEXT("00:00"), TEXT("--:--"), TEXT("88:88")};
}

ASHPhantoms::ASHPhantoms()
{
	PrimaryActorTick.bCanEverTick = true;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);
}

void ASHPhantoms::BeginPlay()
{
	Super::BeginPlay();
	Build();
	NextIn = FMath::FRandRange(25.f, 45.f);
}

ASHCarPawn* ASHPhantoms::Car() const
{
	const ASHGameMode* GM = GetWorld() ? Cast<ASHGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	return GM ? GM->GetCar() : nullptr;
}

ASHRoad* ASHPhantoms::Road() const
{
	const ASHGameMode* GM = GetWorld() ? Cast<ASHGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	return GM ? GM->GetRoad() : nullptr;
}

void ASHPhantoms::Build()
{
	auto NewScene = [this](USceneComponent* Parent)
	{
		USceneComponent* C = NewObject<USceneComponent>(this);
		C->SetupAttachment(Parent);
		C->SetMobility(EComponentMobility::Movable);
		C->RegisterComponent();
		AddInstanceComponent(C);
		return C;
	};
	auto Ball = [this](USceneComponent* Parent, const FVector& Loc, float Size, UMaterialInterface* Mat)
	{
		SHAssets::AddShape(this, Parent, SHAssets::Sphere(), Mat, Loc, FVector(Size));
	};
	UMaterialInterface* Shadow = SHAssets::Lit(this, FLinearColor(0.008f, 0.008f, 0.009f));   // the figures: almost black
	UMaterialInterface* Eyeshine = SHAssets::Emissive(this, FLinearColor(0.5f, 1.6f, 0.12f));
	UMaterialInterface* Lamp = SHAssets::Emissive(this, FLinearColor(160.f, 140.f, 100.f));

	// Eyes in the dark.
	for (int32 I = 0; I < 4; ++I)
	{
		FEyePair E;
		E.Root = NewScene(Root);
		for (int32 Side = -1; Side <= 1; Side += 2) Ball(E.Root, FVector(0.f, Side * 13.f, 0.f), 24.f, Eyeshine);
		Eyes.Add(E);
	}
	// The figure.
	Figure = NewScene(Root);
	{
		FSHMeshKit K;
		BuildFigure(K);
		K.Make(this, Figure, Shadow, true);
	}
	// Headlights that never get closer.
	Lights = NewScene(Root);
	for (int32 Side = -1; Side <= 1; Side += 2) Ball(Lights, FVector(0.f, Side * 70.f, 65.f), 60.f, Lamp);
	// The sign: a post, a white board, black letters.
	Sign = NewScene(Root);
	SHAssets::AddShape(this, Sign, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.5f, 0.5f, 0.48f)), FVector(-4.f, 0.f, 120.f), FVector(8.f, 8.f, 240.f));
	SHAssets::AddShape(this, Sign, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.85f, 0.85f, 0.80f)), FVector(0.f, 0.f, 250.f), FVector(4.f, 420.f, 130.f));
	SignText = NewObject<UTextRenderComponent>(this);
	SignText->SetupAttachment(Sign);
	SignText->SetRelativeLocation(FVector(3.f, 0.f, 250.f));
	SignText->SetHorizontalAlignment(EHTA_Center);
	SignText->SetVerticalAlignment(EVRTA_TextCenter);
	SignText->SetWorldSize(62.f);
	SignText->SetTextRenderColor(FColor(8, 8, 8));
	SignText->SetMaterial(0, SHAssets::UnlitText());
	SignText->RegisterComponent();
	AddInstanceComponent(SignText);
	// The passenger (attached to the car once there is one): dark clothes, a pale face, and a faint cold
	// light on them, as if from the moon, so they can be made out in the dark cabin.
	Passenger = NewScene(Root);
	{
		FSHMeshKit K, H;
		BuildPassenger(K);
		BuildPassengerHead(H);
		K.Make(this, Passenger, SHAssets::Lit(this, FLinearColor(0.03f, 0.03f, 0.035f)), false);
		H.Make(this, Passenger, SHAssets::Lit(this, FLinearColor(0.22f, 0.22f, 0.24f)), false);
		UPointLightComponent* L = NewObject<UPointLightComponent>(this);
		L->SetupAttachment(Passenger);
		L->SetRelativeLocation(FVector(10.f, 10.f, 140.f));
		L->SetIntensityUnits(ELightUnits::Candelas);
		L->SetIntensity(0.03f);
		L->SetLightColor(FLinearColor(0.55f, 0.65f, 1.f));
		L->SetAttenuationRadius(110.f);
		L->SetCastShadows(false);
		L->RegisterComponent();
		AddInstanceComponent(L);
	}

	Clear();
}

void ASHPhantoms::Clear()
{
	for (FEyePair& E : Eyes) E.Root->SetVisibility(false, true);
	Figure->SetVisibility(false, true);
	Lights->SetVisibility(false, true);
	Sign->SetVisibility(false, true);
	Passenger->SetVisibility(false, true);
	if (ASHCarPawn* C = Car())
	{
		if (USHEngineSynth* A = C->GetAudio()) A->Whisper = 0.f;
	}
	Active = ESHPhantom::None;
	Queued = ESHPhantom::None;
}

// ---------------------------------------------------------------------------------------------

bool ASHPhantoms::EyesClosed() const
{
	const ASHCarPawn* C = Car();
	return C && (C->GetBlinkAmount() > 0.75f || C->GetBlackAmount() > 0.5f);
}

float ASHPhantoms::DistToCar(const FVector& P) const
{
	const ASHCarPawn* C = Car();
	return C ? float(FVector::Dist2D(C->GetActorLocation(), P)) : 1e9f;
}

bool ASHPhantoms::CanSee(const FVector& P, float MaxAngle) const
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC || !PC->PlayerCameraManager) return false;
	const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
	const FVector Fwd = PC->PlayerCameraManager->GetCameraRotation().Vector();
	const FVector To = P - Cam;
	const float Dist = To.Size();
	if (Dist < 100.f) return false;
	if (FVector::DotProduct(To / Dist, Fwd) < FMath::Cos(FMath::DegreesToRadians(MaxAngle))) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SHPhantomSight), true, Car());
	Params.AddIgnoredActor(this);
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByChannel(Hit, Cam, P, ECC_Visibility, Params))
	{
		return Hit.Distance > Dist - 150.f;
	}
	return true;
}

float ASHPhantoms::GroundZ(const FVector& P, float Fallback) const
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SHPhantomGround), true, Car());
	Params.AddIgnoredActor(this);
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByObjectType(Hit, P + FVector(0, 0, 600.f), P - FVector(0, 0, 3000.f), FCollisionObjectQueryParams(ECC_WorldStatic), Params))
	{
		return Hit.ImpactPoint.Z;
	}
	return Fallback;
}

bool ASHPhantoms::RoadPoint(float AheadCm, float Lateral, FVector& Out) const
{
	const ASHCarPawn* C = Car();
	const ASHRoad* R = Road();
	if (!C || !R) return false;
	const float D = C->GetRoadInfo().Distance + AheadCm;
	if (D > R->GetRoadLength() - 2000.f) return false;
	const FVector OnRoad = R->LocationAt(D, Lateral);
	Out = OnRoad;
	Out.Z = GroundZ(OnRoad, OnRoad.Z);
	// Not over the drop beyond a ledge, nor up a rock cut.
	return FMath::Abs(Out.Z - OnRoad.Z) < 150.f;
}

// ---------------------------------------------------------------------------------------------

ESHPhantom ASHPhantoms::Choose(float F) const
{
	struct FW { ESHPhantom Type; float W; };
	TArray<FW> W;
	if (F < 65.f)
	{
		W = {{ESHPhantom::Eyes, 3.f}, {ESHPhantom::Figure, 1.f}, {ESHPhantom::Knock, 1.f}};
	}
	else if (F < 85.f)
	{
		W = {{ESHPhantom::Eyes, 2.f}, {ESHPhantom::Figure, 2.8f}, {ESHPhantom::Sign, 1.6f}, {ESHPhantom::Headlights, 2.4f},
			{ESHPhantom::Knock, 1.4f}, {ESHPhantom::Clock, 0.8f}};
	}
	else
	{
		W = {{ESHPhantom::Eyes, 1.f}, {ESHPhantom::Figure, 3.5f}, {ESHPhantom::Sign, 2.f}, {ESHPhantom::Headlights, 2.5f},
			{ESHPhantom::Knock, 1.5f}, {ESHPhantom::Passenger, 1.6f}, {ESHPhantom::Alarm, 1.f}, {ESHPhantom::Clock, 1.f}};
	}
	float Total = 0.f;
	for (const FW& X : W) if (X.Type != Last) Total += X.W;
	float Pick = FMath::FRand() * Total;
	for (const FW& X : W)
	{
		if (X.Type == Last) continue;
		Pick -= X.W;
		if (Pick <= 0.f) return X.Type;
	}
	return ESHPhantom::Eyes;
}

bool ASHPhantoms::Trigger(ESHPhantom Type, int32 Count)
{
	ASHCarPawn* C = Car();
	ASHRoad* R = Road();
	if (!C || !R || Active != ESHPhantom::None) return false;
	const float Speed = C->GetSpeedKmh() / 3.6f;   // m/s
	const float CarD = C->GetRoadInfo().Distance;
	const float CarYaw = C->GetActorRotation().Yaw;
	const float F = C->GetFatigue()->GetEffective();
	FVector P;
	bool bOk = false;

	switch (Type)
	{
	case ESHPhantom::Eyes:
	{
		int32 Placed = 0;
		for (int32 I = 0; I < Eyes.Num(); ++I)
		{
			FEyePair& E = Eyes[I];
			E.Root->SetVisibility(false, true);
			if (I > 0 && FMath::FRand() < 0.4f) continue;
			for (int32 Try = 0; Try < 6; ++Try)
			{
				const float Side = FMath::FRand() < 0.5f ? -1.f : 1.f;
				if (RoadPoint(FMath::FRandRange(5000.f, 7000.f), Side * FMath::FRandRange(1200.f, 1800.f), P))
				{
					P.Z += FMath::FRandRange(60.f, 160.f);
					if (!CanSee(P, 22.f)) continue;
					const FVector ToCar = C->GetActorLocation() - P;
					E.Root->SetWorldLocationAndRotation(P, FRotator(0.f, ToCar.Rotation().Yaw, 0.f));
					E.Root->SetVisibility(true, true);
					E.BlinkIn = FMath::FRandRange(0.8f, 2.5f);
					E.Closed = 0.f;
					Placed++;
					break;
				}
			}
		}
		if (Placed == 0) return false;
		AnchorDistance = CarD;
		Lifetime = 7.f;
		break;
	}
	case ESHPhantom::Figure:
	{
		// On the verge, just at the edge of the headlights; on the near side if there's ground there.
		for (float Ahead : {4400.f, 5200.f, 3800.f})
		{
			Ahead = FMath::Max(Ahead, Speed * 185.f);
			for (float Lat : {ASHRoad::DriveSide * 470.f, -ASHRoad::DriveSide * 470.f})
			{
				if (RoadPoint(Ahead, Lat, P) && CanSee(P + FVector(0, 0, 150.f), 30.f)) { bOk = true; AnchorDistance = CarD + Ahead; break; }
			}
			if (bOk) break;
		}
		if (!bOk) return false;
		Figure->SetWorldLocationAndRotation(P, FRotator(0.f, (C->GetActorLocation() - P).Rotation().Yaw, 0.f));
		Figure->SetVisibility(true, true);
		Lifetime = 7.f;
		break;
	}
	case ESHPhantom::Headlights:
	{
		// Far ahead in the other lane, keeping their distance.
		// Only where the road runs straight on ahead: the line of sight stays over the road all the way,
		// so no trees stand in between (they have no collision for the sight test to find).
		const FVector2D Eye(C->GetActorLocation());
		for (float Ahead : {25000.f, 20000.f, 16000.f, 12000.f})
		{
			bool bStraight = RoadPoint(Ahead, -ASHRoad::DriveSide * 170.f, P) && CanSee(P + FVector(0, 0, 65.f), 20.f);
			for (int32 K = 1; K < 10 && bStraight; ++K)
			{
				const FVector2D Mid(R->LocationAt(CarD + Ahead * K / 10.f, 0.f));
				const FVector2D Line = FVector2D(P) - Eye;
				const double T = FMath::Clamp(FVector2D::DotProduct(Mid - Eye, Line) / FMath::Max(Line.SizeSquared(), 1.0), 0.0, 1.0);
				bStraight = FVector2D::Distance(Mid, Eye + Line * T) < 450.0;
			}
			if (bStraight) { bOk = true; LightsAhead = Ahead; break; }
		}
		if (!bOk) return false;
		Lights->SetVisibility(true, true);
		Lifetime = FMath::FRandRange(7.f, 11.f);
		break;
	}
	case ESHPhantom::Sign:
	{
		for (float Ahead : {5500.f, 6500.f, 4500.f, 7500.f})
		{
			for (float Lat : {ASHRoad::DriveSide * 700.f, -ASHRoad::DriveSide * 700.f})
			{
				if (RoadPoint(Ahead, Lat, P) && CanSee(P + FVector(0, 0, 250.f), 30.f)) { bOk = true; AnchorDistance = CarD + Ahead; break; }
			}
			if (bOk) break;
		}
		if (!bOk) return false;
		Sign->SetWorldLocationAndRotation(P, FRotator(0.f, R->YawAt(AnchorDistance) + 180.f, 0.f));
		SignText->SetText(FText::FromString(SignTexts[FMath::RandRange(0, UE_ARRAY_COUNT(SignTexts) - 1)]));
		const float ToFinish = (R->GetFinishDistance() - AnchorDistance) / 100000.f;
		SignNormal = FMath::FRand() < 0.5f && ToFinish > 0.5f ? FString::Printf(TEXT("TC3  THE PASS  %.0f km"), FMath::Max(1.f, ToFinish)) : (FMath::FRand() < 0.5f ? TEXT("SLOW") : TEXT("BENDS"));
		bSignFlipped = false;
		Sign->SetVisibility(true, true);
		Lifetime = 20.f;
		break;
	}
	case ESHPhantom::Passenger:
	{
		if (!bPassengerAttached)
		{
			Passenger->AttachToComponent(C->GetChassis(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
			bPassengerAttached = true;
		}
		Passenger->SetVisibility(false, true);
		PassengerSeen = 0.f;
		if (USHEngineSynth* A = C->GetAudio()) A->Whisper = 1.f;
		Lifetime = 8.f;
		break;
	}
	case ESHPhantom::Knock:
		if (USHEngineSynth* A = C->GetAudio()) A->TriggerKnocks(FMath::RandRange(2, 4));
		Lifetime = 2.5f;
		break;
	case ESHPhantom::Alarm:
		if (USHEngineSynth* A = C->GetAudio()) A->TriggerPhantomAlarm();
		Lifetime = 2.5f;
		break;
	case ESHPhantom::Clock:
		C->SetClockSlip(ClockTexts[FMath::RandRange(0, UE_ARRAY_COUNT(ClockTexts) - 1)], 4.f);
		Lifetime = 4.f;
		break;
	default:
		return false;
	}

	Active = Type;
	Last = Type;
	Timer = 0.f;
	bEyesWereOpen = !EyesClosed();
	Shown++;
	UE_LOG(LogTemp, Log, TEXT("SmallHours phantom: %s (x%d) at %.0f m, fatigue %.0f, %.0f km/h"), *UEnum::GetValueAsString(Type), 1,
		Type == ESHPhantom::Headlights ? LightsAhead / 100.f : FMath::Max(0.f, (AnchorDistance - CarD) / 100.f), F, C->GetSpeedKmh());
	return true;
}

void ASHPhantoms::Vanish(const TCHAR* Why)
{
	const ASHCarPawn* C = Car();
	UE_LOG(LogTemp, Log, TEXT("SmallHours phantom: %s gone after %.1f s (%s)%s"), *UEnum::GetValueAsString(Active), Timer, Why,
		C && Active == ESHPhantom::Figure ? *FString::Printf(TEXT(", %.0f m from the car"), DistToCar(Figure->GetComponentLocation()) / 100.f) : TEXT(""));
	const ESHPhantom Was = Active;
	const ESHPhantom KeepQueued = Queued;
	Clear();
	Queued = KeepQueued;
	// Sometimes the figure is standing there again, a little further on.
	if (Was == ESHPhantom::Figure && Queued == ESHPhantom::None && FMath::FRand() < 0.4f)
	{
		Queued = ESHPhantom::Figure;
		NextIn = FMath::FRandRange(9.f, 16.f);
		Last = ESHPhantom::None;
	}
	else if (Was == Queued)
	{
		Queued = ESHPhantom::None;
	}
}

void ASHPhantoms::UpdateActive(float Dt)
{
	ASHCarPawn* C = Car();
	ASHRoad* R = Road();
	if (!C || !R) return;
	Timer += Dt;
	const float Speed = C->GetSpeedKmh() / 3.6f;
	// A blink that was already under way when the slip appeared doesn't make it vanish.
	const bool bClosed = bEyesWereOpen && EyesClosed();
	if (!EyesClosed()) bEyesWereOpen = true;

	switch (Active)
	{
	case ESHPhantom::Eyes:
	{
		float Nearest = 1e9f;
		for (FEyePair& E : Eyes)
		{
			if (!E.Root->IsVisible() && E.Closed <= 0.f) continue;
			Nearest = FMath::Min(Nearest, DistToCar(E.Root->GetComponentLocation()));
			if (E.Closed > 0.f)
			{
				E.Closed -= Dt;
				if (E.Closed <= 0.f) E.Root->SetVisibility(true, true);
			}
			else if ((E.BlinkIn -= Dt) <= 0.f)
			{
				E.Closed = 0.14f;
				E.BlinkIn = FMath::FRandRange(1.2f, 3.f);
				E.Root->SetVisibility(false, true);
			}
		}
		if (Nearest < 2400.f) Vanish(TEXT("too close"));
		else if (bClosed) Vanish(TEXT("blink"));
		else if (Timer > Lifetime) Vanish(TEXT("time"));
		break;
	}
	case ESHPhantom::Figure:
	{
		const FVector P = Figure->GetComponentLocation();
		Figure->SetWorldRotation(FRotator(0.f, (C->GetActorLocation() - P).Rotation().Yaw, 0.f));
		const float Dist = DistToCar(P);
		if (Dist < FMath::Max(2000.f, Speed * 95.f)) Vanish(TEXT("too close"));
		else if (bClosed) Vanish(TEXT("blink"));
		else if (Timer > Lifetime) Vanish(TEXT("time"));
		break;
	}
	case ESHPhantom::Headlights:
	{
		// Always the same distance ahead.
		const float D = C->GetRoadInfo().Distance + LightsAhead;
		if (D > R->GetRoadLength() - 2000.f) { Vanish(TEXT("end of road")); break; }
		const FVector P = R->LocationAt(D, -ASHRoad::DriveSide * 170.f);
		Lights->SetWorldLocationAndRotation(FVector(P.X, P.Y, GroundZ(P, P.Z)), FRotator(0.f, R->YawAt(D), 0.f));
		if (Timer > Lifetime) Vanish(TEXT("lights out"));
		break;
	}
	case ESHPhantom::Sign:
	{
		const float Ahead = AnchorDistance - C->GetRoadInfo().Distance;
		if (!bSignFlipped && (Ahead < 1200.f || bClosed))
		{
			bSignFlipped = true;
			SignText->SetText(FText::FromString(SignNormal));
			UE_LOG(LogTemp, Log, TEXT("SmallHours phantom: the sign now says %s (%.0f m ahead, %s)"), *SignNormal, Ahead / 100.f, bClosed ? TEXT("blink") : TEXT("close"));
		}
		if (Ahead < -1000.f) Vanish(TEXT("passed"));
		else if (Timer > Lifetime) Vanish(TEXT("time"));
		break;
	}
	case ESHPhantom::Passenger:
	{
		USHEngineSynth* A = C->GetAudio();
		// Only there if you look.
		const bool bLooking = C->GetLookYaw() > 55.f;
		if (bLooking && PassengerSeen <= 0.f && !bClosed)
		{
			Passenger->SetVisibility(true, true);
			PassengerSeen = 0.001f;
			UE_LOG(LogTemp, Log, TEXT("SmallHours phantom: someone in the passenger seat"));
		}
		if (PassengerSeen > 0.f)
		{
			PassengerSeen += Dt;
			if (PassengerSeen > 1.3f || bClosed) { Vanish(bClosed ? TEXT("blink") : TEXT("looked")); break; }
		}
		if (A) A->Whisper = Timer < Lifetime - 1.5f ? 1.f : 0.f;
		if (Timer > Lifetime) Vanish(TEXT("time"));
		break;
	}
	default:
		if (Timer > Lifetime) Vanish(TEXT("done"));
		break;
	}
}

void ASHPhantoms::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(float(FApp::GetDeltaTime()), 0.1f);
	ASHGameMode* GM = Cast<ASHGameMode>(GetWorld()->GetAuthGameMode());
	ASHCarPawn* C = Car();
	if (!GM || !C) return;

	const bool bAllowed = GM->Settings.bHallucinations && !GM->IsZen() && GM->GetPhase() == ESHPhase::Driving && GM->GetMenu() == ESHMenu::None
		&& !C->IsCrashing() && !C->IsResting();
	if (Active != ESHPhantom::None)
	{
		if (!bAllowed) { Vanish(TEXT("not driving")); return; }
		UpdateActive(Dt);
		return;
	}
	if (!bAllowed || !bAuto) return;

	const float F = C->GetFatigue()->GetEffective();
	if (F < 45.f || C->GetSpeedKmh() < 35.f || C->IsMicrosleeping())
	{
		NextIn = FMath::Max(NextIn, 6.f);
		return;
	}
	NextIn -= Dt;
	if (NextIn > 0.f) return;
	const ESHPhantom Type = Queued != ESHPhantom::None ? Queued : Choose(F);
	if (Trigger(Type))
	{
		// Rare at first; every half minute or so when it's critical.
		NextIn = F >= 85.f ? FMath::FRandRange(18.f, 40.f) : (F >= 65.f ? FMath::FRandRange(30.f, 60.f) : FMath::FRandRange(50.f, 100.f));
	}
	else
	{
		NextIn = 1.5f;   // nowhere to put it right now: try again shortly
	}
}
