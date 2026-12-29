#include "SHCarPawn.h"
#include "SHAssets.h"
#include "SHRoad.h"
#include "SHFatigueComponent.h"
#include "SHEngineSynth.h"
#include "SHGameMode.h"
#include "SHMeshKit.h"
#include "SHSymptoms.h"
#include "SHRain.h"
#include "ProceduralMeshComponent.h"

#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/TextRenderComponent.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraActor.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"

namespace
{
	constexpr float G = 9.81f;
	constexpr float Mass = 1350.f;
	constexpr float WheelBase = 2.62f;
	constexpr float WheelRadius = 0.31f;
	constexpr float FinalDrive = 3.9f;
	constexpr float Ratios[] = {3.45f, 2.05f, 1.38f, 1.03f, 0.82f};
	constexpr float ReverseRatio = 3.3f;
	constexpr float RideHeight = 75.f;          // root (box centre) above the ground, cm
	// The driver sits on the left for keeping right (left-hand drive), on the right for keeping left.
	float DriverY() { return -38.f * ASHRoad::DriveSide; }
	// Steering: a rack of 15.5:1, 35 deg of front-wheel lock, three turns lock to lock.
	constexpr float SteeringRatio = 15.5f;
	constexpr float MaxRoadWheelDeg = 35.f;
	constexpr float MaxWheelTurnRate = 540.f;    // deg/s at the rim: brisk hand-over-hand

	float SmoothStep(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / (B - A), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	void SurfaceParams(ESHSurface S, float& Mu, float& Roll)
	{
		switch (S)
		{
		case ESHSurface::Rumble: Mu = 0.95f; Roll = 0.02f; break;
		case ESHSurface::Gravel: Mu = 0.62f; Roll = 0.05f; break;
		case ESHSurface::Grass:  Mu = 0.45f; Roll = 0.09f; break;
		default:                 Mu = 1.0f;  Roll = 0.013f; break;
		}
	}
}

ASHCarPawn::ASHCarPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;

	Body = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
	Body->SetBoxExtent(FVector(225.f, 88.f, 58.f));
	Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Body->SetCollisionObjectType(ECC_Pawn);
	Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
	Body->SetSimulatePhysics(false);
	SetRootComponent(Body);

	Chassis = CreateDefaultSubobject<USceneComponent>(TEXT("Chassis"));
	Chassis->SetupAttachment(Body);
	Chassis->SetRelativeLocation(FVector(0, 0, -RideHeight));

	HeadPivot = CreateDefaultSubobject<USceneComponent>(TEXT("HeadPivot"));
	HeadPivot->SetupAttachment(Chassis);
	HeadPivot->SetRelativeLocation(EyePos);   // (moved to the driver's side in BeginPlay)

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(HeadPivot);
	Camera->SetFieldOfView(78.f);
	Camera->bConstrainAspectRatio = false;

	WheelPivot = CreateDefaultSubobject<USceneComponent>(TEXT("WheelPivot"));
	WheelPivot->SetupAttachment(Chassis);
	WheelPivot->SetRelativeLocation(FVector(40.f, -38.f, 88.f));
	WheelPivot->SetRelativeRotation(FRotator(-24.f, 0.f, 0.f));
	WheelSpin = CreateDefaultSubobject<USceneComponent>(TEXT("WheelSpin"));
	WheelSpin->SetupAttachment(WheelPivot);

	auto MakeHeadlight = [&](const TCHAR* Name, float Y) -> USpotLightComponent*
	{
		USpotLightComponent* L = CreateDefaultSubobject<USpotLightComponent>(Name);
		L->SetupAttachment(Chassis);
		L->SetRelativeLocation(FVector(228.f, Y, 68.f));
		L->SetRelativeRotation(FRotator(-2.5f, Y > 0 ? 1.5f : -1.5f, 0.f));
		L->SetIntensityUnits(ELightUnits::Candelas);
		L->SetIntensity(16000.f);
		L->SetLightColor(FLinearColor(1.f, 0.93f, 0.80f));
		L->SetInnerConeAngle(10.f);
		L->SetOuterConeAngle(30.f);
		L->SetAttenuationRadius(12000.f);
		L->SetCastShadows(true);
		L->SetVolumetricScatteringIntensity(0.8f);
		return L;
	};
	HeadlightL = MakeHeadlight(TEXT("HeadlightL"), -62.f);
	HeadlightR = MakeHeadlight(TEXT("HeadlightR"), 62.f);
	// The two beams start 1.2 m apart and throw near-identical shadows; one shadowed light halves the cost of
	// redrawing them (they move with the car, so their shadow maps are redrawn every frame).
	HeadlightL->SetCastShadows(false);

	// A rear-facing spot so the red glow lights the road behind, not the cabin.
	TailLight = CreateDefaultSubobject<USpotLightComponent>(TEXT("TailLight"));
	TailLight->SetupAttachment(Chassis);
	TailLight->SetRelativeLocation(FVector(-240.f, 0.f, 80.f));
	TailLight->SetRelativeRotation(FRotator(-25.f, 180.f, 0.f));
	TailLight->SetInnerConeAngle(30.f);
	TailLight->SetOuterConeAngle(70.f);
	TailLight->SetIntensityUnits(ELightUnits::Candelas);
	TailLight->SetIntensity(15.f);
	TailLight->SetLightColor(FLinearColor(1.f, 0.05f, 0.02f));
	TailLight->SetAttenuationRadius(700.f);
	TailLight->SetCastShadows(false);

	DashLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("DashLight"));
	DashLight->SetupAttachment(Chassis);
	DashLight->SetRelativeLocation(FVector(46.f, -38.f, 86.f));
	DashLight->SetIntensityUnits(ELightUnits::Candelas);
	DashLight->SetIntensity(0.04f);
	DashLight->SetLightColor(FLinearColor(1.f, 0.65f, 0.35f));
	DashLight->SetAttenuationRadius(45.f);
	DashLight->SetCastShadows(false);

	Fatigue = CreateDefaultSubobject<USHFatigueComponent>(TEXT("Fatigue"));
	Symptoms = CreateDefaultSubobject<USHSymptoms>(TEXT("Symptoms"));
	Rain = CreateDefaultSubobject<USHRain>(TEXT("Rain"));

	// Double vision: a second, low-resolution view from the same eye, only rendered while it's needed.
	GhostCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("GhostCapture"));
	GhostCapture->SetupAttachment(Camera);
	GhostCapture->bCaptureEveryFrame = false;
	GhostCapture->bCaptureOnMovement = false;
	// Tone-mapped but still linear: the HUD canvas applies the display gamma when it draws it, so this
	// comes out matching the main view (a display-encoded capture would be brightened twice).
	GhostCapture->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
	GhostCapture->SetAutoActivate(false);
	Audio = CreateDefaultSubobject<USHEngineSynth>(TEXT("Audio"));
	Audio->SetupAttachment(Chassis);
}

void ASHCarPawn::SetRoad(ASHRoad* InRoad)
{
	Road = InRoad;
}

ASHGameMode* ASHCarPawn::GM() const
{
	return GetWorld() ? Cast<ASHGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
}

// ---------------------------------------------------------------------------------------------
// Car body and cockpit

UStaticMeshComponent* ASHCarPawn::Part(bool bInterior, bool bExterior, UStaticMesh* Mesh, UMaterialInterface* Mat, const FVector& Loc, const FVector& Size, const FRotator& Rot, USceneComponent* Parent)
{
	UStaticMeshComponent* C = SHAssets::AddShape(this, Parent ? Parent : Chassis.Get(), Mesh, Mat, Loc, Size, Rot, false);
	if (bInterior && !bExterior) InteriorParts.Add(C);
	if (bExterior && !bInterior) ExteriorParts.Add(C);
	return C;
}

UTextRenderComponent* ASHCarPawn::Label(USceneComponent* Parent, const FVector& Loc, float Size, const FColor& Color, const FString& Text, bool bBacklit)
{
	UTextRenderComponent* T = NewObject<UTextRenderComponent>(this);
	T->SetupAttachment(Parent);
	T->SetRelativeLocation(Loc);
	T->SetRelativeRotation(FRotator(0.f, 180.f, 0.f));   // the frame faces away from the driver; text faces back at them
	T->SetHorizontalAlignment(EHTA_Center);
	T->SetVerticalAlignment(EVRTA_TextCenter);
	T->SetWorldSize(Size);
	T->SetTextRenderColor(Color);
	T->SetMaterial(0, SHAssets::UnlitText());
	T->SetCastShadow(false);
	T->SetText(FText::FromString(Text));
	T->RegisterComponent();
	AddInstanceComponent(T);
	InteriorParts.Add(T);
	if (bBacklit) BacklitParts.Add(T);
	return T;
}

void ASHCarPawn::BuildCar()
{
	// Left- or right-hand drive, for the side of the road this world keeps to.
	EyePos = FVector(-12.f, DriverY(), 117.f);
	HeadPivot->SetRelativeLocation(EyePos);
	WheelPivot->SetRelativeLocation(FVector(40.f, DriverY(), 88.f));
	DashLight->SetRelativeLocation(FVector(46.f, DriverY(), 86.f));
	BuildCockpit();
	BuildExterior();

	// The bonnet, seen over the dashboard and from outside: crowned across, falling gently to the nose.
	FSHMeshKit Bonnet;
	const TArray<FVector2D> Side = {{96.f, 92.6f}, {140.f, 91.6f}, {190.f, 89.4f}, {222.f, 86.6f}, {230.f, 84.4f}, {229.f, 82.f},
		{190.f, 86.8f}, {140.f, 89.2f}, {96.f, 90.6f}};
	Bonnet.Loft(Side, 18, [](float T)
	{
		const float U = 2.f * T - 1.f;
		return FTransform(FVector(0.f, U * 85.f, 2.4f * (1.f - U * U) - 3.f * U * U * U * U));
	});
	Bonnet.Make(this, Chassis, SHAssets::Interior(this, FLinearColor(0.035f, 0.05f, 0.085f), 0.28f, 0.f, 0.5f, 0.02f));

	SetCockpitView(true);
}

void ASHCarPawn::BuildDial(FSHMeshKit& Ticks, FSHMeshKit& RedTicks, const FVector& C, float MaxValue, float MinorStep, float MajorStep, float LabelStep, float LabelScale, float RedFrom, float NumberSize)
{
	// Scale from -130 deg (lower left) clockwise to +130 deg (lower right), as the driver sees it.
	const FColor Amber(255, 160, 70);
	for (float Val = 0.f; Val <= MaxValue + 0.01f; Val += MinorStep)
	{
		const bool bMajor = FMath::IsNearlyZero(FMath::Fmod(Val + 0.01f, MajorStep), 0.05f);
		const float A = FMath::DegreesToRadians(FMath::Lerp(-130.f, 130.f, Val / MaxValue));
		const FVector D(0.f, FMath::Sin(A), FMath::Cos(A));
		FSHMeshKit& K = Val >= RedFrom ? RedTicks : Ticks;
		K.Beam(C + FVector(-0.35f, 0, 0) + D * (bMajor ? 5.55f : 6.0f), C + FVector(-0.35f, 0, 0) + D * 6.6f, bMajor ? 0.17f : 0.09f, 0.05f, 0.04f, FVector(-1, 0, 0), 1);
		if (FMath::IsNearlyZero(FMath::Fmod(Val + 0.01f, LabelStep), 0.05f))
		{
			Label(ClusterFrame, C + FVector(-0.45f, 0, 0) + D * 4.55f, NumberSize, Val >= RedFrom ? FColor(255, 60, 30) : Amber,
				FString::Printf(TEXT("%d"), FMath::RoundToInt(Val * LabelScale)));
		}
	}
}

USceneComponent* ASHCarPawn::MakeNeedle(const FVector& Centre, float Length, float Width, UMaterialInterface* NeedleMat, UMaterialInterface* CapMat)
{
	USceneComponent* Pivot = NewObject<USceneComponent>(this);
	Pivot->SetupAttachment(ClusterFrame);
	Pivot->SetRelativeLocation(Centre + FVector(-0.8f, 0, 0));
	Pivot->RegisterComponent();
	AddInstanceComponent(Pivot);
	FSHMeshKit Needle;
	Needle.Beam(FVector(0, 0, -Length * 0.18f), FVector(0, 0, Length), Width, 0.06f, 0.05f, FVector(-1, 0, 0), 1);
	if (UPrimitiveComponent* P = Needle.Make(this, Pivot, NeedleMat, false)) { InteriorParts.Add(P); BacklitParts.Add(P); }
	FSHMeshKit Cap;
	Cap.Cylinder(FVector(-0.12f, 0, 0), FRotator::ZeroRotator, FMath::Min(Length * 0.09f, 0.6f), 0.1f, 16);
	if (UPrimitiveComponent* P = Cap.Make(this, Pivot, CapMat, false)) InteriorParts.Add(P);
	return Pivot;
}

void ASHCarPawn::BuildCockpit()
{
	// Materials: dashboard vinyl, hard plastics, headlining cloth, leather rim, seat cloth, bright work, glass.
	UMaterialInterface* Vinyl = SHAssets::Interior(this, FLinearColor(0.017f, 0.016f, 0.015f), 0.78f, 0.f, 0.4f, 0.18f);
	UMaterialInterface* Plastic = SHAssets::Interior(this, FLinearColor(0.012f, 0.012f, 0.013f), 0.55f, 0.f, 0.5f, 0.06f);
	UMaterialInterface* Cloth = SHAssets::Interior(this, FLinearColor(0.055f, 0.052f, 0.047f), 0.95f, 0.f, 0.3f, 0.2f);
	UMaterialInterface* SeatCloth = SHAssets::Interior(this, FLinearColor(0.025f, 0.025f, 0.03f), 0.92f, 0.f, 0.3f, 0.25f);
	UMaterialInterface* Leather = SHAssets::Interior(this, FLinearColor(0.011f, 0.010f, 0.010f), 0.5f, 0.f, 0.5f, 0.15f);
	UMaterialInterface* Chrome = SHAssets::Interior(this, FLinearColor(0.6f, 0.6f, 0.62f), 0.18f, 1.f, 0.5f, 0.f);
	UMaterialInterface* MirrorGlass = SHAssets::Interior(this, FLinearColor(0.03f, 0.03f, 0.035f), 0.04f, 0.f, 1.f, 0.f);
	UMaterialInterface* DialFace = SHAssets::Interior(this, FLinearColor(0.006f, 0.006f, 0.007f), 0.4f, 0.f, 0.5f, 0.f);
	UMaterialInterface* Lcd = SHAssets::Interior(this, FLinearColor(0.006f, 0.007f, 0.006f), 0.5f, 0.f, 0.3f, 0.f);
	UMaterialInterface* Backlight = SHAssets::Emissive(this, FLinearColor(1.0f, 0.52f, 0.18f) * 1.4f);
	UMaterialInterface* RedBacklight = SHAssets::Emissive(this, FLinearColor(1.0f, 0.08f, 0.03f) * 1.6f);
	UMaterialInterface* NeedleMat = SHAssets::Emissive(this, FLinearColor(1.0f, 0.2f, 0.04f) * 3.f);

	UMaterialInterface* Carpet = SHAssets::Interior(this, FLinearColor(0.02f, 0.019f, 0.018f), 0.97f, 0.f, 0.2f, 0.3f);
	FSHMeshKit KVinyl, KPlastic, KCloth, KSeat, KChrome, KGlass, KCarpet;
	const float DriverY = ::DriverY();
	const float Side = ASHRoad::DriveSide;   // +1 left-hand drive
	auto Finish = [&](FSHMeshKit& K, USceneComponent* Parent, UMaterialInterface* M, bool bShadow = true)
	{
		if (UPrimitiveComponent* P = K.Make(this, Parent, M, bShadow)) InteriorParts.Add(P);
	};

	// --- dashboard, in three runs: the driver's side, the instrument cluster (lowered for the dials), the rest.
	const TArray<FVector2D> DashProfile = {{96.f, 93.f}, {82.f, 94.8f}, {70.f, 94.f}, {62.f, 92.5f}, {57.5f, 90.8f}, {55.f, 88.6f},
		{53.6f, 85.5f}, {53.4f, 82.f}, {54.5f, 75.f}, {58.f, 68.f}, {75.f, 64.f}, {96.f, 66.f}, {98.f, 80.f}};
	const TArray<FVector2D> ClusterProfile = {{96.f, 93.f}, {76.f, 95.f}, {67.f, 95.f}, {64.5f, 87.f}, {58.f, 85.6f}, {55.f, 84.6f},
		{53.6f, 82.f}, {54.5f, 75.f}, {58.f, 68.f}, {75.f, 64.f}, {96.f, 66.f}, {98.f, 80.f}};
	KVinyl.Extrude(DashProfile, -84.f, DriverY - 24.f);
	KVinyl.Extrude(ClusterProfile, DriverY - 24.f, DriverY + 24.f);
	KVinyl.Extrude(DashProfile, DriverY + 24.f, 84.f);
	// The hood over the instruments, curving down into the dash top at its ends.
	const TArray<FVector2D> Hood = {{55.4f, 105.6f}, {57.f, 107.5f}, {61.f, 108.7f}, {66.f, 108.5f}, {71.f, 106.6f}, {74.5f, 102.5f}, {76.f, 96.f},
		{74.f, 96.f}, {72.6f, 102.f}, {70.f, 105.f}, {65.5f, 106.7f}, {61.f, 106.9f}, {57.6f, 105.9f}, {56.3f, 104.9f}};
	KVinyl.Loft(Hood, 20, [DriverY](float T)
	{
		const float U = 2.f * T - 1.f;
		const float S = 0.3f + 0.7f * FMath::Sqrt(FMath::Max(0.f, 1.f - FMath::Pow(FMath::Abs(U), 9.f)));
		return FTransform(FQuat::Identity, FVector(0.f, DriverY + U * 26.f, 96.f * (1.f - S)), FVector(1.f, 1.f, S));
	});
	// Demister grille along the foot of the windscreen.
	KPlastic.RoundedBox(FVector(90.f, 0.f, 94.f), FVector(2.2f, 60.f, 0.3f), 0.25f);

	// --- centre stack: air vents, cassette radio, heater controls, hazard switch
	KPlastic.RoundedBox(FVector(53.f, 0.f, 74.f), FVector(2.4f, 13.5f, 11.5f), 1.4f);
	for (float VY : {-6.6f, 6.6f})
	{
		KPlastic.RoundedBox(FVector(50.8f, VY, 82.6f), FVector(0.9f, 5.6f, 3.1f), 0.8f);
		for (float Z : {81.3f, 82.6f, 83.9f}) KChrome.RoundedBox(FVector(50.f, VY, Z), FVector(0.35f, 4.6f, 0.12f), 0.1f, FRotator(-12.f, 0, 0), 1);
	}
	KPlastic.RoundedBox(FVector(50.4f, 0.f, 74.5f), FVector(0.6f, 9.5f, 2.8f), 0.4f);
	KGlass.RoundedBox(FVector(49.85f, -2.f, 75.1f), FVector(0.1f, 4.2f, 1.1f), 0.1f, FRotator::ZeroRotator, 1);
	for (int32 B = 0; B < 5; ++B) KPlastic.RoundedBox(FVector(49.9f, -6.f + B * 2.4f, 72.9f), FVector(0.4f, 0.9f, 0.45f), 0.2f, FRotator::ZeroRotator, 1);
	for (float KY : {-6.f, 0.f, 6.f})
	{
		KPlastic.Cylinder(FVector(50.2f, KY, 66.5f), FRotator::ZeroRotator, 1.5f, 1.6f, 20);
		KChrome.RoundedBox(FVector(49.35f, KY, 67.4f), FVector(0.1f, 0.15f, 0.6f), 0.08f, FRotator::ZeroRotator, 1);
	}
	{
		FSHMeshKit Hazard;
		Hazard.RoundedBox(FVector(50.3f, 0.f, 79.2f), FVector(0.5f, 1.3f, 0.9f), 0.3f);
		Finish(Hazard, Chassis, SHAssets::Interior(this, FLinearColor(0.12f, 0.01f, 0.01f), 0.4f));
	}
	RadioText = Label(Chassis, FVector(49.7f, -2.f, 75.1f), 1.25f, FColor(255, 150, 60), FString());

	// --- floor: carpet over the pan, the transmission tunnel and the toe board under the dashboard; sill plates
	KCarpet.RoundedBox(FVector(-35.f, 0.f, 28.f), FVector(135.f, 84.f, 3.f), 2.f);
	KCarpet.RoundedBox(FVector(10.f, 0.f, 38.f), FVector(88.f, 15.f, 11.f), 8.f);
	KCarpet.Extrude({{66.f, 30.f}, {100.f, 30.f}, {100.f, 66.f}, {92.f, 66.f}}, -83.f, 83.f);
	for (float S : {-1.f, 1.f}) KPlastic.RoundedBox(FVector(-40.f, S * 83.f, 34.f), FVector(130.f, 5.f, 5.f), 2.f);
	// Pedals (an automatic: brake and accelerator), the accelerator to the right of the brake whichever side the wheel is.
	KPlastic.Beam(FVector(84.f, DriverY - 2.f, 66.f), FVector(73.f, DriverY - 2.f, 49.f), 0.9f, 0.7f, 0.5f);
	KPlastic.RoundedBox(FVector(72.f, DriverY - 2.f, 46.f), FVector(1.2f, 5.5f, 3.6f), 1.f, FRotator(-20.f, 0.f, 0.f));
	KPlastic.Beam(FVector(84.f, DriverY + 14.f, 60.f), FVector(78.f, DriverY + 14.f, 42.f), 0.6f, 0.5f, 0.4f);
	KPlastic.RoundedBox(FVector(78.f, DriverY + 14.f, 38.f), FVector(1.f, 3.6f, 7.f), 0.8f, FRotator(-28.f, 0.f, 0.f));

	// --- console between the seats, from the centre stack back: gear selector and handbrake
	KPlastic.RoundedBox(FVector(3.f, 0.f, 56.f), FVector(48.f, 11.f, 8.f), 3.f);
	KPlastic.Beam(FVector(6.f, 0.f, 63.f), FVector(4.f, 0.f, 72.f), 0.8f, 0.8f, 0.7f, FVector(1, 0, 0));
	KPlastic.RoundedBox(FVector(4.f, 0.f, 74.f), FVector(2.4f, 3.8f, 2.2f), 1.8f);
	KPlastic.Beam(FVector(-28.f, 0.f, 64.f), FVector(-10.f, 0.f, 70.f), 1.6f, 1.6f, 1.4f);

	// --- glasshouse trim. The A-pillars lie along the windscreen's edges (the glass USHRain wets), from inside the
	// dashboard to the header rail, and reach out to the door glass; the roof's side rails run back over the doors to
	// the B-pillars and the rear quarters. Headlining, sun visors on their rods, B- and C-pillars, parcel shelf.
	const FVector GlassFoot(96.f, 0.f, 88.f), GlassUp = FVector(-60.f, 0.f, 52.f).GetSafeNormal(), GlassOut = FVector(52.f, 0.f, 60.f).GetSafeNormal();
	auto OnGlass = [&GlassFoot, &GlassUp, &GlassOut](float Y, float Along, float Out) { return GlassFoot + FVector(0.f, Y, 0.f) + GlassUp * Along + GlassOut * Out; };
	for (float S : {-1.f, 1.f})
	{
		KPlastic.Beam(OnGlass(S * 78.5f, -6.f, -3.2f), OnGlass(S * 75.f, 80.f, -3.2f), 7.f, 2.6f, 2.4f, GlassOut);
		KCloth.Beam(FVector(36.f, S * 75.f, 140.5f), FVector(-79.f, S * 79.f, 141.f), 3.5f, 3.2f, 2.8f);
		KCloth.Beam(FVector(-79.f, S * 79.f, 141.f), FVector(-160.f, S * 77.f, 139.5f), 3.5f, 3.2f, 2.8f);
		KCloth.RoundedBox(FVector(27.f, S * 38.f, 140.9f), FVector(8.f, 17.5f, 1.3f), 1.1f, FRotator(-6.f, 0, 0));
		KPlastic.Beam(FVector(28.5f, S * 56.f, 141.8f), FVector(28.5f, S * 70.f, 142.3f), 0.5f, 0.5f, 0.45f);
		KCloth.RoundedBox(FVector(-79.f, S * 82.5f, 92.f), FVector(5.f, 3.5f, 50.f), 3.f);
		KCloth.Beam(FVector(-168.f, S * 82.f, 99.f), FVector(-128.f, S * 77.f, 140.f), 9.f, 2.5f, 2.2f, FVector(0.f, S, 0.f));
	}
	KCloth.RoundedBox(FVector(35.f, 0.f, 140.8f), FVector(5.f, 74.f, 3.f), 2.5f);
	KCloth.RoundedBox(FVector(-63.f, 0.f, 145.f), FVector(100.f, 80.f, 2.5f), 2.f);
	KPlastic.RoundedBox(FVector(-172.f, 0.f, 99.f), FVector(10.f, 80.f, 1.2f), 1.f);
	// Rear-view mirror on a stalk from the header rail, angled towards the driver.
	KPlastic.Beam(FVector(35.f, 0.f, 140.f), FVector(31.5f, 0.f, 133.f), 0.7f, 0.7f, 0.6f);
	KPlastic.RoundedBox(FVector(31.f, 0.f, 130.6f), FVector(2.2f, 12.f, 3.6f), 1.8f, FRotator(0.f, -9.f * Side, 0.f));   // turned to the driver
	KGlass.RoundedBox(FVector(28.75f, -0.3f * Side, 130.6f), FVector(0.15f, 11.f, 2.9f), 0.12f, FRotator(0.f, -9.f * Side, 0.f), 1);

	// --- doors, front and rear: card, map pocket, armrest, belt capping, pull handle, window winder. The front door runs
	// forward under the A-pillar, where a black sail fills the corner of the window and carries the door mirror.
	for (float S : {-1.f, 1.f})
	{
		for (const FVector2D& Door : {FVector2D(-80.f, 84.f), FVector2D(-172.f, -82.f)})   // front, rear: X from .. to
		{
			const float X = (Door.X + Door.Y) * 0.5f, HalfX = (Door.Y - Door.X) * 0.5f;
			KVinyl.RoundedBox(FVector(X, S * 87.f, 76.f), FVector(HalfX, 2.5f, 22.f), 2.f);
			KVinyl.RoundedBox(FVector(X, S * 86.f, 46.f), FVector(HalfX, 3.5f, 8.f), 2.f);
			KPlastic.RoundedBox(FVector(X, S * 85.f, 99.f), FVector(HalfX, 4.5f, 1.8f), 1.6f);
		}
		KVinyl.RoundedBox(FVector(-30.f, S * 82.f, 84.f), FVector(19.f, 3.5f, 2.4f), 2.f);
		KVinyl.RoundedBox(FVector(-128.f, S * 82.f, 84.f), FVector(15.f, 3.5f, 2.4f), 2.f);
		KChrome.RoundedBox(FVector(8.f, S * 84.f, 89.f), FVector(4.f, 0.6f, 1.2f), 0.5f);
		KPlastic.Cylinder(FVector(-25.f, S * 84.f, 72.f), FRotator(0.f, 90.f, 0.f), 2.f, 1.f, 16);
		KPlastic.Beam(FVector(-25.f, S * 83.3f, 72.f), FVector(-19.f, S * 83.3f, 68.f), 0.5f, 0.4f, 0.35f, FVector(0, S, 0));
		KPlastic.Extrude({{63.f, 99.5f}, {82.f, 99.5f}, {63.f, 114.f}}, S > 0.f ? 83.5f : -86.5f, S > 0.f ? 86.5f : -83.5f);
		// Door mirror: arm from the sail, housing, glass facing back.
		KPlastic.Beam(FVector(70.f, S * 86.f, 102.f), FVector(65.f, S * 95.f, 103.5f), 1.2f, 1.2f, 1.f);
		KPlastic.RoundedBox(FVector(64.f, S * 100.f, 104.f), FVector(5.5f, 9.f, 6.5f), 3.f, FRotator(0.f, S * -8.f, 0.f));
		KGlass.RoundedBox(FVector(58.6f, S * 100.3f, 104.f), FVector(0.2f, 7.8f, 5.4f), 0.5f, FRotator(0.f, S * -8.f, 0.f), 2);
	}

	// --- passenger seat (seen looking round), cushion, backrest and head restraint
	KSeat.RoundedBox(FVector(-42.f, -DriverY, 52.f), FVector(25.f, 24.f, 6.f), 5.f, FRotator(4.f, 0, 0));      // the passenger seat
	KSeat.RoundedBox(FVector(-73.f, -DriverY, 86.f), FVector(6.5f, 24.f, 30.f), 5.f, FRotator(14.f, 0, 0));
	KSeat.RoundedBox(FVector(-81.f, -DriverY, 124.f), FVector(5.f, 13.f, 8.f), 4.f, FRotator(14.f, 0, 0));
	KPlastic.Beam(FVector(-80.f, -DriverY, 114.f), FVector(-78.f, -DriverY, 119.f), 6.f, 0.6f, 0.5f);   // the head restraint's stems
	KPlastic.RoundedBox(FVector(-44.f, -DriverY, 39.f), FVector(20.f, 18.f, 8.f), 3.f);                // its base, on runners
	for (float RY : {-15.f, 15.f}) KChrome.RoundedBox(FVector(-44.f, -DriverY + RY, 32.f), FVector(26.f, 1.2f, 1.2f), 0.5f);
	// --- rear bench: cushion on its base, backrest against the parcel shelf
	KSeat.RoundedBox(FVector(-122.f, 0.f, 53.f), FVector(22.f, 74.f, 7.f), 5.f, FRotator(4.f, 0, 0));
	KSeat.RoundedBox(FVector(-152.f, 0.f, 80.f), FVector(7.f, 74.f, 22.f), 5.f, FRotator(16.f, 0, 0));
	KCarpet.RoundedBox(FVector(-120.f, 0.f, 39.f), FVector(20.f, 76.f, 9.f), 3.f);

	// --- the wipers move: USHRain builds them
	Rain->Build(Chassis, Plastic, EyePos);

	Finish(KVinyl, Chassis, Vinyl);
	Finish(KPlastic, Chassis, Plastic);
	Finish(KCloth, Chassis, Cloth);
	Finish(KSeat, Chassis, SeatCloth);
	Finish(KChrome, Chassis, Chrome);
	Finish(KGlass, Chassis, MirrorGlass);
	Finish(KCarpet, Chassis, Carpet);

	// --- steering wheel: dished three-spoke with a padded boss; the rim is leather
	{
		FSHMeshKit Rim, Spokes, Badge, Column;
		Rim.Torus(FVector::ZeroVector, FRotator::ZeroRotator, 18.8f, 1.65f, 56, 12);
		for (const FVector& D : {FVector(0, 1, 0), FVector(0, -1, 0), FVector(0, 0, -1)})
		{
			Spokes.Beam(FVector(2.6f, 0, 0) + D * 5.f, FVector(0.4f, 0, 0) + D * 17.6f, 2.3f, 0.6f, 0.5f, FVector(-1, 0, 0));
		}
		Spokes.RoundedBox(FVector(2.2f, 0.f, -0.6f), FVector(2.2f, 6.8f, 5.6f), 2.1f);
		Badge.RoundedBox(FVector(-0.05f, 0.f, 0.4f), FVector(0.15f, 1.3f, 0.75f), 0.12f, FRotator::ZeroRotator, 1);
		Finish(Rim, WheelSpin, Leather);
		Finish(Spokes, WheelSpin, Plastic);
		Finish(Badge, WheelSpin, Chrome);
		// Column shroud and the indicator / wiper stalks (they don't turn with the wheel).
		Column.RoundedBox(FVector(13.f, 0.f, -1.f), FVector(9.f, 4.6f, 5.2f), 2.5f);
		for (float S : {-1.f, 1.f})
		{
			Column.Beam(FVector(8.f, S * 4.f, 1.f), FVector(6.5f, S * 15.f, 2.6f), 0.55f, 0.55f, 0.5f);
			Column.RoundedBox(FVector(6.4f, S * 15.6f, 2.7f), FVector(1.2f, 1.6f, 0.9f), 0.8f, FRotator(0.f, S * -15.f, 0.f));
		}
		Finish(Column, WheelPivot, Plastic);
	}

	// --- instrument cluster: tachometer and speedometer, fuel gauge, LCD clock and odometer, warning lamps.
	ClusterFrame = NewObject<USceneComponent>(this);
	ClusterFrame->SetupAttachment(Chassis);
	ClusterFrame->SetRelativeLocation(FVector(63.f, DriverY, 94.f));
	ClusterFrame->SetRelativeRotation(FRotator(-15.f, 0.f, 0.f));   // faces the driver's eyes
	ClusterFrame->RegisterComponent();
	AddInstanceComponent(ClusterFrame);
	{
		const FVector Tach(0.f, -11.4f, 0.8f), Speedo(0.f, 11.4f, 0.8f);
		FSHMeshKit Panel, Faces, Bezels, Ticks, RedTicks, Lcds;
		Panel.RoundedBox(FVector(0.9f, 0.f, 0.f), FVector(0.5f, 23.5f, 9.f), 0.4f);   // matt black surround
		for (const FVector& C : {Tach, Speedo})
		{
			Faces.Cylinder(C, FRotator::ZeroRotator, 7.1f, 0.6f, 40);
			Bezels.Torus(C + FVector(-0.3f, 0, 0), FRotator::ZeroRotator, 7.3f, 0.35f, 48, 8);
		}
		BuildDial(Ticks, RedTicks, Speedo, 200.f, 10.f, 20.f, 20.f, 1.f, 1e9f, 0.95f);
		BuildDial(Ticks, RedTicks, Tach, 7000.f, 500.f, 1000.f, 1000.f, 0.001f, 6000.f, 1.25f);
		Label(ClusterFrame, Speedo + FVector(-0.45f, 0, 2.3f), 0.75f, FColor(200, 130, 60), TEXT("km/h"));
		Label(ClusterFrame, Tach + FVector(-0.45f, 0, 2.3f), 0.65f, FColor(200, 130, 60), TEXT("1/min x1000"));
		// Fuel: a small scale in the foot of the tachometer.
		const FVector FuelC = Tach + FVector(0.f, 0.f, -5.2f);
		for (int32 I = 0; I <= 4; ++I)
		{
			const float A = FMath::DegreesToRadians(FMath::Lerp(-50.f, 50.f, I / 4.f));
			const FVector D(0.f, FMath::Sin(A), FMath::Cos(A));
			(I == 0 ? RedTicks : Ticks).Beam(FuelC + FVector(-0.35f, 0, 0) + D * 2.0f, FuelC + FVector(-0.35f, 0, 0) + D * 2.5f, I % 2 == 0 ? 0.12f : 0.07f, 0.05f, 0.04f, FVector(-1, 0, 0), 1);
		}
		Label(ClusterFrame, FuelC + FVector(-0.45f, -2.6f, 1.0f), 0.6f, FColor(255, 60, 30), TEXT("E"));
		Label(ClusterFrame, FuelC + FVector(-0.45f, 2.6f, 1.0f), 0.6f, FColor(255, 160, 70), TEXT("F"));
		// LCDs: clock and gear in the middle, odometer in the speedometer.
		Lcds.RoundedBox(FVector(-0.05f, 0.f, 4.6f), FVector(0.2f, 3.4f, 1.3f), 0.3f, FRotator::ZeroRotator, 1);
		Lcds.RoundedBox(FVector(-0.05f, 0.f, 1.6f), FVector(0.2f, 1.9f, 1.1f), 0.3f, FRotator::ZeroRotator, 1);
		Lcds.RoundedBox(Speedo + FVector(-0.35f, 0.f, -3.7f), FVector(0.15f, 2.9f, 0.75f), 0.2f, FRotator::ZeroRotator, 1);
		auto Mk = [&](FSHMeshKit& K, UMaterialInterface* M, bool bBacklit)
		{
			if (UPrimitiveComponent* P = K.Make(this, ClusterFrame, M, false)) { InteriorParts.Add(P); if (bBacklit) BacklitParts.Add(P); }
		};
		Mk(Panel, DialFace, false);
		Mk(Faces, DialFace, false);
		Mk(Bezels, Chrome, false);
		Mk(Ticks, Backlight, true);
		Mk(RedTicks, RedBacklight, true);
		Mk(Lcds, Lcd, false);

		ClockText = Label(ClusterFrame, FVector(-0.45f, 0.f, 4.6f), 1.7f, FColor(255, 150, 50), TEXT("--:--"), false);
		GearText = Label(ClusterFrame, FVector(-0.45f, 0.f, 1.6f), 1.5f, FColor(255, 150, 50), TEXT("D"));
		OdoText = Label(ClusterFrame, Speedo + FVector(-0.7f, 0.f, -3.7f), 0.85f, FColor(255, 150, 50), TEXT("000000"));

		SpeedNeedle = MakeNeedle(Speedo, 6.3f, 0.16f, NeedleMat, DialFace);
		RpmNeedle = MakeNeedle(Tach, 6.3f, 0.16f, NeedleMat, DialFace);
		FuelNeedle = MakeNeedle(FuelC, 2.4f, 0.1f, NeedleMat, DialFace);

		// Warning lamps down the middle: main beam, heater fan, charge, oil pressure, low fuel.
		auto Lamp = [&](const FVector& At, const FLinearColor& Color) -> UPrimitiveComponent*
		{
			FSHMeshKit K;
			K.RoundedBox(At, FVector(0.1f, 0.55f, 0.38f), 0.1f, FRotator::ZeroRotator, 1);
			UPrimitiveComponent* P = K.Make(this, ClusterFrame, SHAssets::Emissive(this, Color), false);
			InteriorParts.Add(P);
			return P;
		};
		LampHighBeam = Lamp(FVector(-0.2f, -1.1f, -1.4f), FLinearColor(0.1f, 0.3f, 1.f) * 2.f);
		LampHeater = Lamp(FVector(-0.2f, 1.1f, -1.4f), FLinearColor(0.15f, 0.9f, 0.2f) * 1.2f);   // green: fan on
		LampBattery = Lamp(FVector(-0.2f, -1.1f, -3.6f), FLinearColor(1.f, 0.05f, 0.02f) * 2.f);
		LampOil = Lamp(FVector(-0.2f, 1.1f, -3.6f), FLinearColor(1.f, 0.05f, 0.02f) * 2.f);
		LampFuel = Lamp(FVector(-0.2f, 0.f, -5.8f), FLinearColor(1.f, 0.55f, 0.1f) * 1.2f);
	}
}

void ASHCarPawn::BuildExterior()
{
	// Seen from the crash camera: an old three-box saloon. The body is one lofted shell whose top runs just under the
	// bonnet (BuildCar), so the bonnet lies on it; the glasshouse leans in from the body's shoulders to the roof, with
	// the cockpit's window lines; black liners behind the tyres read as the wheel arches.
	UMaterialInterface* Paint = SHAssets::Interior(this, FLinearColor(0.035f, 0.05f, 0.085f), 0.28f, 0.f, 0.5f, 0.02f);
	UMaterialInterface* Black = SHAssets::Interior(this, FLinearColor(0.01f, 0.01f, 0.011f), 0.6f);
	UMaterialInterface* Glass = SHAssets::Interior(this, FLinearColor(0.01f, 0.012f, 0.015f), 0.05f, 0.f, 1.f, 0.f);
	UMaterialInterface* Rubber = SHAssets::Interior(this, FLinearColor(0.008f, 0.008f, 0.008f), 0.85f);
	UMaterialInterface* Chrome = SHAssets::Interior(this, FLinearColor(0.6f, 0.6f, 0.62f), 0.2f, 1.f);

	FSHMeshKit KPaint, KBlack, KGlass, KRubber, KChrome;
	// --- the body: a rounded section (across, up) swept nose to tail; its height, width and sill follow the table.
	TArray<FVector2D> Section;
	auto Corner = [&Section](float CY, float CZ, float RY, float RZ, float A0)
	{
		for (int32 K = 0; K <= 4; ++K)
		{
			const float A = FMath::DegreesToRadians(A0 + 90.f * K / 4.f);
			Section.Add(FVector2D(CY + RY * FMath::Cos(A), CZ + RZ * FMath::Sin(A)));
		}
	};
	Corner(0.92f, 0.12f, 0.08f, 0.12f, -90.f);    // bottom right, then round anticlockwise (Y across, 0..1 up)
	Corner(0.95f, 0.92f, 0.05f, 0.08f, 0.f);      // top right
	Corner(-0.95f, 0.92f, 0.05f, 0.08f, 90.f);    // top left
	Corner(-0.92f, 0.12f, 0.08f, 0.12f, 180.f);   // bottom left
	struct FStation { float X, Bottom, Top, Half; };
	static const FStation Stations[] = {
		{228.f, 34.f, 78.5f, 82.f}, {222.f, 29.f, 80.f, 86.f}, {190.f, 28.f, 83.8f, 88.f}, {140.f, 28.f, 86.2f, 88.f}, {96.f, 28.f, 87.6f, 88.f},
		{88.f, 28.f, 89.f, 88.f}, {-176.f, 28.f, 89.f, 88.f}, {-182.f, 28.f, 91.5f, 88.f}, {-220.f, 28.f, 91.5f, 87.f}, {-226.f, 31.f, 89.5f, 85.f},
		{-229.f, 35.f, 86.f, 82.f}};
	constexpr int32 NS = UE_ARRAY_COUNT(Stations);
	auto At = [](float X) -> FStation
	{
		for (int32 I = 0; I + 1 < NS; ++I)
		{
			const FStation& A = Stations[I];
			const FStation& B = Stations[I + 1];
			if (X <= A.X && X >= B.X)
			{
				const float T = (A.X - X) / FMath::Max(1e-3f, A.X - B.X);
				return {X, FMath::Lerp(A.Bottom, B.Bottom, T), FMath::Lerp(A.Top, B.Top, T), FMath::Lerp(A.Half, B.Half, T)};
			}
		}
		return Stations[X > 0.f ? 0 : NS - 1];
	};
	KPaint.Loft(Section, 92, [&At](float T)
	{
		const FStation St = At(FMath::Lerp(228.f, -229.f, T));
		return FTransform(FRotator(0.f, 90.f, 0.f).Quaternion(), FVector(St.X, 0.f, St.Bottom), FVector(St.Half, 1.f, St.Top - St.Bottom));
	});

	// --- glasshouse: windscreen, side glass and rear window, leaning in from the shoulders (84) to the roof (76)
	const float Belt = 89.f, RoofZ = 140.5f;
	const FVector WsFoot(96.f, 84.f, Belt), WsTop(36.f, 76.f, RoofZ), RwTop(-120.f, 76.f, RoofZ), RwFoot(-176.f, 84.f, Belt);
	auto M = [](const FVector& P) { return FVector(P.X, -P.Y, P.Z); };   // the other side
	KGlass.Panel(M(WsFoot), WsFoot, WsTop, M(WsTop), 0.6f);
	KGlass.Panel(RwFoot, M(RwFoot), M(RwTop), RwTop, 0.6f);
	KGlass.Panel(WsFoot, RwFoot, RwTop, WsTop, 0.6f);
	KGlass.Panel(M(RwFoot), M(WsFoot), M(WsTop), M(RwTop), 0.6f);
	KPaint.RoundedBox(FVector(-42.f, 0.f, RoofZ + 1.2f), FVector(79.f, 77.5f, 1.8f), 1.5f);
	for (float S : {-1.f, 1.f})
	{
		const FVector Out(0.f, S, 0.f);
		KPaint.Beam(FVector(96.5f, S * 84.6f, Belt + 0.5f), FVector(36.5f, S * 76.6f, RoofZ + 0.6f), 3.2f, 1.2f, 1.f, FVector(0.5f, S * 0.6f, 0.6f));  // A-pillar
		KPaint.Beam(FVector(-40.f, S * 84.7f, Belt + 0.5f), FVector(-40.f, S * 76.7f, RoofZ + 0.6f), 3.6f, 0.9f, 0.8f, Out + FVector(0.f, 0.f, 0.15f));   // B
		KPaint.Panel(FVector(-177.f, S * 84.4f, Belt + 0.3f), FVector(-146.f, S * 84.4f, Belt + 0.3f), FVector(-110.f, S * 76.9f, RoofZ + 0.3f),
			FVector(-121.f, S * 76.9f, RoofZ + 0.3f), 1.f);   // C-pillar: the rear quarter, on the glass
		KChrome.Beam(FVector(36.f, S * 77.2f, RoofZ + 0.8f), FVector(-121.f, S * 77.2f, RoofZ + 0.8f), 0.9f, 0.9f, 0.6f);   // drip rail
		KBlack.RoundedBox(FVector(-40.f, S * 89.f, 61.f), FVector(150.f, 1.2f, 2.5f), 1.f);                                   // rubbing strip
		for (float SeamX : {92.f, -40.f, -96.f}) KBlack.Beam(FVector(SeamX, S * 88.15f, 33.f), FVector(SeamX, S * 88.15f, Belt - 1.f), 0.2f, 0.2f, 0.1f);
		for (float HandleX : {34.f, -88.f}) KChrome.RoundedBox(FVector(HandleX, S * 88.5f, 80.f), FVector(6.f, 0.7f, 1.1f), 0.6f);
		// Door mirror on the sail.
		KBlack.Beam(FVector(72.f, S * 86.f, Belt + 2.f), FVector(66.f, S * 95.f, Belt + 6.f), 1.2f, 1.2f, 1.f);
		KPaint.RoundedBox(FVector(64.f, S * 100.f, Belt + 7.f), FVector(5.5f, 9.f, 6.5f), 3.f, FRotator(0.f, S * -8.f, 0.f));
		KGlass.RoundedBox(FVector(58.6f, S * 100.3f, Belt + 7.f), FVector(0.2f, 7.8f, 5.4f), 0.5f, FRotator(0.f, S * -8.f, 0.f), 2);
	}
	// --- bumpers, grille, number plate
	KChrome.RoundedBox(FVector(229.f, 0.f, 40.f), FVector(7.f, 89.f, 7.f), 4.f);
	KChrome.RoundedBox(FVector(-229.f, 0.f, 42.f), FVector(7.f, 89.f, 7.f), 4.f);
	KBlack.RoundedBox(FVector(226.f, 0.f, 63.f), FVector(2.5f, 42.f, 7.f), 1.5f);
	KChrome.RoundedBox(FVector(227.f, 0.f, 70.5f), FVector(1.2f, 43.f, 0.6f), 0.5f);
	KChrome.RoundedBox(FVector(-230.5f, 0.f, 60.f), FVector(1.f, 26.f, 6.f), 0.8f);
	// --- wheels in their arches
	for (int32 I = 0; I < 4; ++I)
	{
		const float X = I < 2 ? 135.f : -130.f;
		const float S = (I % 2 == 0) ? -1.f : 1.f;
		KBlack.Cylinder(FVector(X, S * 88.35f, 31.f), FRotator(0.f, 90.f, 0.f), 34.f, 0.3f, 32);
		KRubber.Torus(FVector(X, S * 80.f, 31.f), FRotator(0.f, 90.f, 0.f), 22.f, 9.f, 32, 10);
		KChrome.Cylinder(FVector(X, S * 87.7f, 31.f), FRotator(0.f, 90.f, 0.f), 15.f, 3.f, 24);
	}
	auto Ext = [&](FSHMeshKit& K, UMaterialInterface* Mat) { if (UPrimitiveComponent* P = K.Make(this, Chassis, Mat)) ExteriorParts.Add(P); };
	Ext(KPaint, Paint);
	Ext(KBlack, Black);
	Ext(KGlass, Glass);
	Ext(KRubber, Rubber);
	Ext(KChrome, Chrome);

	UStaticMesh* Cube = SHAssets::Cube();
	for (float Y : {-62.f, 62.f})
	{
		UStaticMeshComponent* Lens = Part(false, true, Cube, SHAssets::Emissive(this, FLinearColor(6.f, 5.5f, 4.5f)), FVector(227.f, Y, 66.f), FVector(4.f, 30.f, 13.f));
		HeadlightLenses.Add(Lens);
		Part(false, true, Cube, SHAssets::Emissive(this, FLinearColor(3.f, 0.05f, 0.02f)), FVector(-228.f, Y * 1.05f, 76.f), FVector(4.f, 34.f, 12.f));
	}
}

void ASHCarPawn::SetCockpitView(bool bCockpit)
{
	for (UPrimitiveComponent* C : InteriorParts) if (C) C->SetVisibility(bCockpit);
	for (UPrimitiveComponent* C : ExteriorParts) if (C) C->SetVisibility(!bCockpit);
}

void ASHCarPawn::BeginPlay()
{
	Super::BeginPlay();
	BuildCar();

	Yaw = GetActorRotation().Yaw;

	FPostProcessSettings& PP = Camera->PostProcessSettings;
	PP.bOverride_AutoExposureMethod = true;
	PP.AutoExposureMethod = AEM_Manual;
	PP.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	PP.AutoExposureApplyPhysicalCameraExposure = 0;
	PP.bOverride_AutoExposureBias = true;
	PP.bOverride_ColorSaturation = true;
	PP.bOverride_ColorGainShadows = true;
	PP.bOverride_ColorCorrectionShadowsMax = true;
	PP.bOverride_ColorSaturationShadows = true;
	PP.bOverride_VignetteIntensity = true;
	PP.bOverride_SceneFringeIntensity = true;
	PP.bOverride_FilmGrainIntensity = true;
	PP.FilmGrainIntensity = 0.12f;
	PP.bOverride_BloomIntensity = true;
	PP.BloomIntensity = 0.8f;
	// The cockpit moves with the camera; motion blur would smear it.
	PP.bOverride_MotionBlurAmount = true;
	PP.MotionBlurAmount = 0.f;
	Camera->PostProcessBlendWeight = 1.f;

	if (Audio)
	{
		Audio->Start();
	}
}

// ---------------------------------------------------------------------------------------------
// Frame

void ASHCarPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float GameDt = FMath::Min(DeltaSeconds, 0.5f);
	const float RealDt = FMath::Min(float(FApp::GetDeltaTime()), 0.1f);
	ASHGameMode* Mode = GM();

	if (bCrashing)
	{
		Symptoms->Update(RealDt, false, true);
		UpdateGhost();
		UpdateCrash(GameDt, RealDt);
		UpdateRadio(RealDt);
		UpdateRain(GameDt);
		UpdateAudio();
		return;
	}

	// --- driver input, or none at all while asleep
	float Throttle = Input.Throttle, Brake = Input.Brake, Steer = Input.Steer;
	bool bDigitalSteer = Input.bDigitalSteer;
	const bool bAsleep = Micro == EMicro::Black;
	if (bAsleep)
	{
		HeldThrottle *= FMath::Exp(-GameDt / 3.f);
		DriftSteer = FMath::FInterpTo(DriftSteer, DriftSteer * 0.6f, GameDt, 0.5f);
		Throttle = HeldThrottle;
		Brake = 0.f;
		Steer = DriftSteer;
		bDigitalSteer = false;
	}
	bParkBrake = bResting || (Mode && !Mode->IsDrivingAllowed());
	HandbrakeApplied = bAsleep ? 0.f : Input.Handbrake;
	if (bParkBrake)
	{
		Throttle = 0.f;
		Brake = 1.f;
		HandbrakeApplied = 1.f;
	}

	// --- vehicle, sub-stepped so time dilation stays stable
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(GameDt / (1.f / 120.f)), 1, 40);
	const float H = GameDt / Steps;
	for (int32 I = 0; I < Steps && !bCrashing; ++I)
	{
		SimulateStep(H, Throttle, Brake, Steer, bDigitalSteer);
	}
	if (bCrashing) return;
	FollowGround(GameDt);

	// --- road state
	if (ASHRoad* R = Road.Get())
	{
		RoadInfo = R->Query(GetActorLocation(), RoadInfo.SampleIndex);
		if (bHandlingTest) { RoadInfo.Surface = TestSurface; RoadInfo.Lateral = 0.f; }
		const float OuterWheel = FMath::Abs(RoadInfo.Lateral) + 80.f;
		const bool bOnRumble = !RoadInfo.bInRestStop && OuterWheel > ASHRoad::LaneWidth && FMath::Abs(RoadInfo.Lateral) - 80.f < ASHRoad::RumbleOuter && GetSpeedKmh() > 15.f;
		if (bOnRumble && !bWasOnRumble)
		{
			DriftCount++;
			AlertFlash = 1.f;
			Fatigue->AddAdrenaline(4.f);
			Jolt(0.4f);
		}
		bWasOnRumble = bOnRumble;
	}

	// --- point of no return
	FHitResult CrashHit;
	float CrashTime = 0.f;
	if (!bHandlingTest && !bZen && GetSpeedKmh() > CrashKmh && PredictUnavoidableCrash(CrashHit, CrashTime))
	{
		StartCrash(CrashHit, CrashTime);
		return;
	}

	// --- near miss: a solid obstacle within ~1 m of the car at speed
	NearMissCooldown -= GameDt;
	if (NearMissCooldown <= 0.f && GetSpeedKmh() > 60.f)
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SHNearMiss), false, this);
		const FVector Ext = Body->GetScaledBoxExtent() + FVector(40.f, 110.f, 0.f);
		if (GetWorld()->OverlapAnyTestByObjectType(GetActorLocation(), GetActorQuat(), FCollisionObjectQueryParams(ECC_WorldDynamic), FCollisionShape::MakeBox(Ext), Params))
		{
			Fatigue->AddAdrenaline(12.f);
			AlertFlash = 1.f;
			NearMissCooldown = 8.f;
		}
	}

	// --- fatigue
	if (Mode && Mode->IsClockRunning())
	{
		FSHFatigueInputs In;
		In.ClockSeconds = Mode->GetClock();
		In.SpeedKmh = GetSpeedKmh();
		In.SteerInput = Steer;
		In.YawRateDeg = FMath::RadiansToDegrees(YawRate);
		In.bHeaterOn = bHeaterOn && !bResting;
		In.bWindowOpen = bWindowOpen;
		In.RadioStimulation = RadioStation >= 0 ? FSHRadio::Stimulation(RadioStation) * SmoothStep(0.3f, 0.7f, RadioSignal) : 0.f;
		In.Rhythm = Rain ? Rain->GetWiperRhythm() : 0.f;
		Fatigue->Step(GameDt, In);
	}

	UpdateMicrosleep(GameDt, RealDt);
	UpdateBlinks(RealDt);
	{
		const bool bSymptoms = Mode && Mode->Settings.bSymptoms && !bZen && !bResting && !bHandlingTest
			&& Mode->GetPhase() == ESHPhase::Driving && Mode->GetMenu() == ESHMenu::None;
		Symptoms->Update(RealDt, bSymptoms, !Mode || Mode->Settings.bCameraJolts);
		if (Micro != EMicro::Warning) BlinkAmount = FMath::Max(BlinkAmount, Symptoms->LidAmount);
	}
	UpdateVision(RealDt);
	UpdateHead(RealDt);
	UpdateLights();
	UpdateDashboard();
	UpdateGauges(GameDt);
	UpdateRadio(RealDt);
	UpdateRain(GameDt);
	UpdateAudio();
}

// ---------------------------------------------------------------------------------------------
// Handling

void ASHCarPawn::SimulateStep(float H, float Throttle, float Brake, float Steer, bool bDigitalSteer)
{
	float Mu, RollCoef;
	SurfaceParams(RoadInfo.Surface, Mu, RollCoef);
	Mu *= 1.f - 0.15f * Damage;
	Mu *= 1.f - 0.22f * RoadWet;   // wet tarmac

	const float YawRad = FMath::DegreesToRadians(Yaw);
	FVector2D Fwd(FMath::Cos(YawRad), FMath::Sin(YawRad));
	float VF = FVector2D::DotProduct(Velocity, Fwd);

	// --- gearbox
	float Drive = Throttle, Braking = Brake;
	if (bParkBrake)
	{
		BrakeHoldTime = 0.f;   // the handbrake never selects reverse
		Drive = 0.f;
		Braking = 1.f;
	}
	else if (!bManual)
	{
		if (Gear > 0)
		{
			BrakeHoldTime = (Brake > 0.1f && FMath::Abs(VF) < 0.4f && Throttle < 0.05f) ? BrakeHoldTime + H : 0.f;
			if (BrakeHoldTime > 0.35f) { Gear = -1; BrakeHoldTime = 0.f; }
		}
		else
		{
			BrakeHoldTime = (Throttle > 0.1f && FMath::Abs(VF) < 0.4f && Brake < 0.05f) ? BrakeHoldTime + H : 0.f;
			if (BrakeHoldTime > 0.2f) { Gear = 1; BrakeHoldTime = 0.f; }
		}
		if (Gear < 0) { Drive = Brake; Braking = Throttle; }
	}
	const bool bEngineRunning = !bResting && Fuel > 0.f;
	if (!bEngineRunning) Drive = 0.f;

	const float Ratio = Gear > 0 ? Ratios[FMath::Clamp(Gear - 1, 0, 4)] : ReverseRatio;
	const float WheelRpm = FMath::Abs(VF) / (2.f * PI * WheelRadius) * 60.f;
	const float EngineRpm = WheelRpm * Ratio * FinalDrive;
	if (!bManual && Gear > 0)
	{
		if (EngineRpm > 2600.f + 2600.f * Throttle && Gear < 5) Gear++;
		else if (EngineRpm < 1150.f + 900.f * Throttle && Gear > 1) Gear--;
	}
	const float Launch = 850.f + 1900.f * Drive * FMath::Clamp(1.f - FMath::Abs(VF) / 6.f, 0.f, 1.f);
	const float TargetRpm = bEngineRunning ? FMath::Clamp(FMath::Max(EngineRpm, Launch), 800.f, 6400.f) : 0.f;
	const float WheelSpinRpm = FMath::Clamp(RearSpin, 0.f, 1.f) * 2200.f * Drive;   // the revs flare as the tyres let go
	Rpm = FMath::FInterpTo(Rpm, bEngineRunning ? FMath::Min(TargetRpm + WheelSpinRpm, 6400.f) : 0.f, H, 10.f);

	// --- two-axle tyre model (bicycle model). The front and rear tyres each have their own grip,
	// which depends on the load on them: braking moves weight forward, accelerating moves it back. The
	// car is rear-wheel drive, so too much power spins the rear tyres, and the handbrake locks them.
	// Past its peak a tyre keeps most of its grip while it slides, so a slide can be held and caught.
	constexpr float CgToFront = 1.15f, CgToRear = 1.47f;   // 56% of the weight on the front
	constexpr float CgHeight = 0.48f;
	constexpr float YawInertia = 2300.f;                   // kg m^2
	const FVector2D Right(-Fwd.Y, Fwd.X);
	const float U = VF;
	const float V = FVector2D::DotProduct(Velocity, Right);
	const float Speed = Velocity.Size();
	const float VFront = V + CgToFront * YawRate;
	const float VRear = V - CgToRear * YawRate;
	BodySlipDeg = Speed > 1.f ? -FMath::RadiansToDegrees(FMath::Atan2(V, FMath::Abs(U))) : 0.f;

	// --- steering: the driver's hands turn the wheel, the rack turns the front wheels.
	// Full input asks for a little more lock than the tyres can use at this speed (so pushing on gives
	// understeer, not an instant spin); at speed that is a few degrees of wheel, at walking pace full lock.
	// Once the car is sliding, the castor pulls the front wheels round to point the way the car is
	// travelling - with the tail out that is opposite lock - and the input steers from there: let go
	// and the wheel winds on its own counter-steer, steer against the slide to catch it, into it to
	// keep it going. (Lined up with the car's travel, not the front tyres' own, so the front tyres
	// still push against the car swinging back and damp the fishtail.)
	{
		const float V2 = FMath::Max(U * U, 1.f);
		SteerLockDeg = FMath::Min(MaxRoadWheelDeg, FMath::RadiansToDegrees(FMath::Atan(WheelBase * 1.25f * Mu * G / V2)));
		const float SlideW = SmoothStep(3.f, 10.f, FMath::Abs(BodySlipDeg)) * SmoothStep(3.f, 6.f, U);
		SteerAlignDeg = SlideW * -BodySlipDeg;
		if (bDigitalSteer)
		{
			// Held keys wind the wheel on over about half a second; let go and it comes back faster.
			const bool bUnwind = FMath::Abs(Steer) < FMath::Abs(SteerCommand) || FMath::Sign(Steer) != FMath::Sign(SteerCommand);
			SteerCommand = FMath::FInterpConstantTo(SteerCommand, Steer, H, bUnwind ? 4.f : 1.8f);
		}
		else
		{
			SteerCommand = Steer;
		}
		const float Want = FMath::Clamp(SteerAlignDeg + SteerCommand * SteerLockDeg, -MaxRoadWheelDeg, MaxRoadWheelDeg);
		// In a slide the castor spins the wheel through the hands much faster than they would turn it.
		const float MaxStep = FMath::Lerp(MaxWheelTurnRate, 1100.f, SlideW) / SteeringRatio * H;
		RoadWheelDeg += FMath::Clamp((Want - RoadWheelDeg) * (1.f - FMath::Exp(-H * 12.f)), -MaxStep, MaxStep);
		SteerSmoothed = RoadWheelDeg / MaxRoadWheelDeg;
	}
	const float Delta = FMath::DegreesToRadians(RoadWheelDeg + SteeringPull * 1.2f);

	// Loads on each axle, with the weight shifted by the last step's acceleration.
	const float Transfer = FMath::Clamp(Mass * LongAccel * CgHeight / WheelBase, -0.3f * Mass * G, 0.3f * Mass * G);
	const float FzFront = Mass * G * CgToRear / WheelBase - Transfer;
	const float FzRear = Mass * G * CgToFront / WheelBase + Transfer;

	// Engine torque at the rear wheels, and engine braking off the throttle.
	const float Torque = FMath::Clamp(170.f * (1.f - FMath::Square((Rpm - 3600.f) / 4300.f)), 55.f, 170.f);
	const float FDrive = (EngineRpm > 6300.f) ? 0.f : Drive * Torque * Ratio * FinalDrive * 0.85f / WheelRadius;
	const float Dir = Gear > 0 ? 1.f : -1.f;
	const float FEngineBrake = (bEngineRunning && Drive < 0.05f && FMath::Abs(U) > 1.f) ? (10.f + 25.f * FMath::Min(EngineRpm, 6500.f) / 6000.f) * Ratio * FinalDrive / WheelRadius : 0.f;
	// Brakes: 70% front. A load-sensing valve keeps the footbrake well short of locking the rear wheels.
	const float FBrake = Braking * 11500.f;
	const float FBrakeFront = FBrake * 0.7f;
	const float FBrakeRear = FMath::Min(FBrake * 0.3f, 0.45f * Mu * FzRear);
	const bool bHandbrake = HandbrakeApplied > 0.3f;
	const float TyreB = Mu > 0.9f ? 1.f : (Mu > 0.55f ? 0.65f : 0.5f);   // loose surfaces let go more gently

	struct FAxle { float Fx = 0.f, Fy = 0.f, SlipDeg = 0.f, Spin = 0.f; bool bLocked = false; };
	auto Tyres = [&](float Vx, float Vy, float SteerRad, float Fz, float Fz0, float B, float DriveReq, float BrakeReq, bool bLock)
	{
		FAxle Out;
		const float C = FMath::Cos(SteerRad), S = FMath::Sin(SteerRad);
		const float Vxw = Vx * C + Vy * S, Vyw = -Vx * S + Vy * C;   // contact patch velocity, wheel frame
		// Load sensitivity: a tyre pressed harder grips less than proportionally more.
		const float Cap = Mu * FMath::Max(Fz, 0.f) * FMath::Clamp(1.f - 0.2f * (Fz / Fz0 - 1.f), 0.8f, 1.2f);
		const float SpeedW = FMath::Sqrt(Vxw * Vxw + Vyw * Vyw);
		Out.SlipDeg = FMath::RadiansToDegrees(FMath::Atan2(Vyw, FMath::Max(FMath::Abs(Vxw), 0.5f)));
		float Fxw, Fyw;
		if ((bLock || BrakeReq > Cap) && SpeedW > 0.5f)
		{
			// Locked wheels slide: friction straight against the way the tyre is moving.
			Out.bLocked = true;
			Fxw = -0.85f * Cap * Vxw / SpeedW;
			Fyw = -0.85f * Cap * Vyw / SpeedW;
		}
		else
		{
			const float RollDir = FMath::Abs(Vxw) > 0.05f ? FMath::Sign(Vxw) : 0.f;
			const float Req = DriveReq - BrakeReq * RollDir;
			const float Use = FMath::Abs(Req) / FMath::Max(Cap, 1.f);
			float LatCap;
			if (Use <= 1.f)
			{
				// Friction ellipse: grip spent driving or braking is not there for cornering.
				Fxw = Req;
				LatCap = Cap * FMath::Sqrt(FMath::Max(0.f, 1.f - 0.9f * Use * Use));
			}
			else
			{
				// Wheelspin: the tyre gives a little less drive and very little side grip.
				Out.Spin = FMath::Min((Use - 1.f) * 2.f, 1.f);
				Fxw = FMath::Sign(Req) * 0.9f * Cap;
				LatCap = Cap * 0.316f / Use;
			}
			// Simplified Pacejka curve: grip builds to a peak at 7-8 deg of slip, then eases to ~92%.
			const float Alpha = FMath::Atan2(Vyw, FMath::Max(FMath::Abs(Vxw), 2.f));
			Fyw = -LatCap * FMath::Sin(1.25f * FMath::Atan(B * Alpha));
		}
		Out.Fx = Fxw * C - Fyw * S;
		Out.Fy = Fxw * S + Fyw * C;
		return Out;
	};
	const FAxle Front = Tyres(U, VFront, Delta, FzFront, Mass * G * CgToRear / WheelBase, 16.f * TyreB, 0.f, FBrakeFront, false);
	const FAxle Rear = Tyres(U, VRear, 0.f, FzRear, Mass * G * CgToFront / WheelBase, 18.f * TyreB, FDrive * Dir - FEngineBrake * FMath::Sign(U), FBrakeRear, bHandbrake);
	FrontSlipDeg = Front.SlipDeg;
	RearSlipDeg = Rear.SlipDeg;
	bFrontLocked = Front.bLocked;
	bRearLocked = Rear.bLocked;
	RearSpin = FMath::FInterpTo(RearSpin, Rear.Spin, H, 10.f);

	const float FDrag = 0.45f * U * FMath::Abs(U);
	const float FRoll = FMath::Abs(U) > 0.05f ? RollCoef * Mass * G * FMath::Sign(U) : 0.f;
	const float FxBody = Front.Fx + Rear.Fx - FDrag - FRoll;
	const float FyBody = Front.Fy + Rear.Fy;
	const float Moment = CgToFront * Front.Fy - CgToRear * Rear.Fy;
	Velocity += (Fwd * FxBody + Right * FyBody) / Mass * H;
	YawRate += Moment / YawInertia * H;

	// Walking pace: tyre slip means little, so the car follows its wheels.
	float NewU = FVector2D::DotProduct(Velocity, Fwd);
	float NewV = FVector2D::DotProduct(Velocity, Right);
	const float Rolling = SmoothStep(1.f, 4.f, FMath::Abs(NewU));
	if (Rolling < 1.f)
	{
		const float Pull = (1.f - Rolling) * FMath::Min(1.f, H * 25.f);
		YawRate = FMath::Lerp(YawRate, NewU * FMath::Tan(Delta) / WheelBase, Pull);
		NewV *= 1.f - Pull;
	}
	if (Drive < 0.01f && (FMath::Sign(NewU) != FMath::Sign(U) || FMath::Abs(NewU) < 0.05f) && FMath::Abs(U) < 2.f) NewU = 0.f;
	Velocity = Fwd * NewU + Right * NewV;
	LongAccel = FMath::Lerp(LongAccel, (NewU - U) / H, 1.f - FMath::Exp(-H / 0.08f));
	LateralAccel = FMath::Lerp(LateralAccel, FyBody / Mass, 1.f - FMath::Exp(-H / 0.05f));
	ThrottleApplied = Drive;
	Yaw += FMath::RadiansToDegrees(YawRate * H);

	// Squeal: front or rear past their peak, locked or spinning wheels.
	const float Slide = FMath::Max(FMath::Max(SmoothStep(6.f, 14.f, FMath::Abs(FrontSlipDeg)), SmoothStep(5.f, 13.f, FMath::Abs(RearSlipDeg))),
		FMath::Max((bFrontLocked || bRearLocked) ? 1.f : 0.f, RearSpin));
	TyreSlide = Slide * SmoothStep(2.f, 8.f, Speed);

	const float VF2 = NewU;
	SpeedForward = VF2;

	// --- fuel and odometer
	const float Kmh = FMath::Abs(VF2) * 3.6f;
	if (!bZen) Fuel = FMath::Max(0.f, Fuel - (5.5f + 0.0005f * Kmh * Kmh + 4.f * Drive) / 100000.f * FMath::Abs(VF2) * H);
	Odometer += FMath::Abs(VF2) * H;

	// --- move, sweeping against obstacles (trees, buildings, poles)
	const FVector Delta3(Velocity.X * H * 100.f, Velocity.Y * H * 100.f, 0.f);
	const FRotator NewRot(VisualPitch, Yaw, VisualRoll);
	FHitResult Hit;
	SetActorLocationAndRotation(GetActorLocation() + Delta3, NewRot, !bHandlingTest, &Hit, ETeleportType::None);
	if (Hit.bBlockingHit)
	{
		HandleImpact(Hit);
	}
}

void ASHCarPawn::FollowGround(float Dt)
{
	UWorld* W = GetWorld();
	const FVector Loc = GetActorLocation();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SHGround), true, this);
	const FCollisionObjectQueryParams Obj(ECC_WorldStatic);
	auto TraceZ = [&](const FVector& P, float Fallback) -> float
	{
		FHitResult H;
		if (W->LineTraceSingleByObjectType(H, P + FVector(0, 0, 400.f), P - FVector(0, 0, 1500.f), Obj, Params))
		{
			return H.ImpactPoint.Z;
		}
		return Fallback;
	};

	const FRotator YawRot(0, Yaw, 0);
	const FVector F = YawRot.Vector();
	const FVector R = FRotationMatrix(YawRot).GetUnitAxis(EAxis::Y);
	const float ZC = TraceZ(Loc, GroundZ);
	const float ZF = TraceZ(Loc + F * 130.f, ZC);
	const float ZB = TraceZ(Loc - F * 130.f, ZC);
	const float ZL = TraceZ(Loc - R * 75.f, ZC);
	const float ZR = TraceZ(Loc + R * 75.f, ZC);
	GroundZ = (ZF + ZB + ZL + ZR) * 0.25f;

	const float TargetPitch = FMath::RadiansToDegrees(FMath::Atan2(ZF - ZB, 260.f));
	const float TargetRoll = FMath::RadiansToDegrees(FMath::Atan2(ZL - ZR, 150.f));
	VisualPitch = FMath::FInterpTo(VisualPitch, TargetPitch, Dt, 8.f);
	VisualRoll = FMath::FInterpTo(VisualRoll, TargetRoll, Dt, 8.f);

	FVector NewLoc = GetActorLocation();
	NewLoc.Z = FMath::FInterpTo(Loc.Z, GroundZ + RideHeight, Dt, 25.f);
	SetActorLocationAndRotation(NewLoc, FRotator(VisualPitch, Yaw, VisualRoll), false, nullptr, ETeleportType::TeleportPhysics);

	// The body on its springs (visual only): it rolls towards the outside of a bend (about 4.5 deg at 1 g,
	// a soft old saloon), dives under braking, squats a little accelerating, and settles with a slight
	// overshoot. Road texture shakes it more on gravel and grass.
	const float RollTarget = FMath::Clamp(-LateralAccel * 0.45f, -5.f, 5.f);
	const float PitchTarget = FMath::Clamp(LongAccel * 0.30f, -3.5f, 2.f);
	const int32 Sub = FMath::Clamp(FMath::CeilToInt(Dt * 240.f), 1, 60);
	for (int32 I = 0; I < Sub; ++I)
	{
		const float H = Dt / Sub;
		BodyRollRate += (-(BodyRoll - RollTarget) * 85.f - BodyRollRate * 8.5f) * H;    // ~1.5 Hz, lightly damped
		BodyRoll += BodyRollRate * H;
		BodyPitchRate += (-(BodyPitch - PitchTarget) * 110.f - BodyPitchRate * 11.f) * H;
		BodyPitch += BodyPitchRate * H;
	}
	float Rough = 0.25f;
	if (RoadInfo.Surface == ESHSurface::Gravel) Rough = 1.0f;
	else if (RoadInfo.Surface == ESHSurface::Grass) Rough = 1.6f;
	const float SpeedShake = FMath::Min(FMath::Abs(SpeedForward) / 15.f, 1.f);
	const float Odo = Odometer;
	BodyHeave = Rough * SpeedShake * (FMath::PerlinNoise1D(Odo / 1.9f) + 0.5f * FMath::PerlinNoise1D(Odo / 0.55f + 17.f));
	const float BumpPitch = Rough * SpeedShake * 0.25f * FMath::PerlinNoise1D(Odo / 1.3f + 5.f);
	Chassis->SetRelativeLocationAndRotation(FVector(0, 0, -RideHeight + BodyHeave), FRotator(BodyPitch + BumpPitch, 0, BodyRoll));
}

void ASHCarPawn::HandleImpact(const FHitResult& Hit)
{
	if (Hit.bStartPenetrating)
	{
		AddActorWorldOffset(FVector(Hit.Normal.X, Hit.Normal.Y, 0.f).GetSafeNormal() * (Hit.PenetrationDepth + 2.f), false, nullptr, ETeleportType::TeleportPhysics);
	}
	FVector2D N(Hit.ImpactNormal.X, Hit.ImpactNormal.Y);
	if (!N.Normalize()) return;
	const float VN = -FVector2D::DotProduct(Velocity, N);
	if (VN <= 0.f) return;

	if (bCrashing)
	{
		if (!bCrashImpacted) OnCrashImpact(Hit);
		return;
	}
	if (VN * 3.6f >= CrashKmh && !bZen)
	{
		// The predictor should have caught this; treat it as the final moment anyway.
		StartCrash(Hit, 0.f);
		OnCrashImpact(Hit);
		return;
	}

	// Minor incident: bounce off, lose speed, maybe some damage.
	Velocity += N * VN * 1.3f;
	Velocity *= 0.7f;
	SpeedForward *= 0.5f;
	YawRate += FMath::RandRange(-0.6f, 0.6f) * VN / 10.f;
	if (VN > 3.f && !bZen)
	{
		Damage = FMath::Min(1.f, Damage + VN / 60.f);
		SteeringPull = FMath::Clamp(SteeringPull + FMath::RandRange(-0.4f, 0.4f) * VN / 10.f, -1.f, 1.f);
		if (VN > 7.f && FMath::FRand() < 0.5f) bLeftHeadlightBroken = true;
	}
	Fatigue->AddAdrenaline(FMath::Min(VN * 1.5f, 15.f));
	AlertFlash = 1.f;
	Audio->TriggerImpact(FMath::Clamp(VN / 12.f, 0.2f, 1.f));
	Jolt(FMath::Clamp(VN / 8.f, 0.3f, 1.5f));
}

// ---------------------------------------------------------------------------------------------
// Point of no return (outline 9.2)
//
// Five escape plans are tried from the current state - full braking combined with no steering,
// half lock and full lock either way, all inside the tyre friction circle. If every plan meets a solid
// obstacle within the horizon at more than the crash speed, the crash is certain and the sequence
// starts. If any plan gets away (or hits slowly enough to be a minor incident), nothing happens.

bool ASHCarPawn::PredictUnavoidableCrash(FHitResult& OutHit, float& OutTime) const
{
	const float Speed = Velocity.Size();
	if (Speed * 3.6f < CrashKmh) return false;

	float Mu, RollCoef;
	SurfaceParams(RoadInfo.Surface, Mu, RollCoef);
	const float AMax = Mu * (1.f - 0.22f * RoadWet) * G;

	const float Horizon = 0.75f;
	const int32 Steps = 6;
	const float Dt = Horizon / Steps;
	const FVector Ext = Body->GetScaledBoxExtent() * FVector(0.97f, 0.92f, 0.9f);
	const FCollisionShape Shape = FCollisionShape::MakeBox(Ext);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SHCrashPredict), false, this);
	const FCollisionObjectQueryParams Obj(ECC_WorldDynamic);
	const float Z = GetActorLocation().Z;

	bool bAnyHit = false;
	float EarliestTime = 1e9f;
	const float VelYaw0 = FMath::RadiansToDegrees(FMath::Atan2(Velocity.Y, Velocity.X));
	const float BodyOffset = FMath::FindDeltaAngleDegrees(VelYaw0, Yaw);   // sliding: body not aligned with travel
	for (float Steer : {0.f, -0.5f, 0.5f, -1.f, 1.f})
	{
		FVector2D P(GetActorLocation());
		FVector2D V = Velocity;
		bool bCrashes = false;
		for (int32 K = 0; K < Steps; ++K)
		{
			const float S = V.Size();
			if (S < 0.5f) break;
			const FVector2D VHat = V / S;
			const FVector2D NHat(-VHat.Y, VHat.X);
			const float ALat = Steer * AMax;
			const float ALong = -FMath::Sqrt(FMath::Max(0.f, AMax * AMax - ALat * ALat));
			FVector2D VNew = V + (VHat * ALong + NHat * ALat) * Dt;
			if (FVector2D::DotProduct(VNew, V) < 0.f) VNew = FVector2D::ZeroVector;
			const FVector2D PNew = P + (V + VNew) * 0.5f * Dt * 100.f;

			const FQuat Rot = FRotator(0.f, FMath::RadiansToDegrees(FMath::Atan2(VHat.Y, VHat.X)) + BodyOffset, 0.f).Quaternion();
			FHitResult H;
			if (GetWorld()->SweepSingleByObjectType(H, FVector(P, Z), FVector(PNew, Z), Rot, Obj, Shape, Params))
			{
				const FVector2D VAt = FMath::Lerp(V, VNew, H.Time);
				FVector2D N(H.ImpactNormal.X, H.ImpactNormal.Y);
				N.Normalize();
				const float Into = -FVector2D::DotProduct(VAt, N);
				if (!H.bStartPenetrating && VAt.Size() * 3.6f >= CrashKmh && Into * 3.6f >= CrashKmh * 0.6f)
				{
					bCrashes = true;
					const float T = (K + H.Time) * Dt;
					if (T < EarliestTime)
					{
						EarliestTime = T;
						OutHit = H;
					}
				}
				break;
			}
			P = PNew;
			V = VNew;
		}
		if (!bCrashes) return false;   // there is a way out
		bAnyHit = true;
	}
	OutTime = EarliestTime;
	return bAnyHit;
}

// ---------------------------------------------------------------------------------------------
// Microsleep (outline 6.4)

void ASHCarPawn::UpdateMicrosleep(float GameDt, float RealDt)
{
	ASHGameMode* Mode = GM();
	const FSHSettings Settings = Mode ? Mode->Settings : FSHSettings();
	const ESHFatigueStage Stage = Fatigue->GetStage();
	const float F = Fatigue->GetEffective();
	MicroCooldown += GameDt;

	switch (Micro)
	{
	case EMicro::None:
	{
		BlackAmount = FMath::FInterpTo(BlackAmount, 0.f, RealDt, 10.f);
		if (bResting || bSuppressMicrosleeps || GetSpeedKmh() < 20.f || MicroCooldown < 20.f || Stage < ESHFatigueStage::Drowsy) break;
		float PerSecond = 0.f;
		if (Stage == ESHFatigueStage::Drowsy) PerSecond = 1.f / 70.f;
		else if (Stage == ESHFatigueStage::Exhausted) PerSecond = 1.f / 45.f;
		else PerSecond = 1.f / 22.f;
		PerSecond *= 0.6f + 0.8f * Fatigue->GetMonotony();
		if (FMath::FRand() < PerSecond * GameDt)
		{
			if (Stage == ESHFatigueStage::Drowsy) MicroLost = 0.f;
			else if (Stage == ESHFatigueStage::Exhausted) MicroLost = FMath::FRandRange(0.f, 2.f) * SmoothStep(60.f, 85.f, F + 10.f);
			else MicroLost = FMath::Lerp(2.f, 5.f, SmoothStep(85.f, 100.f, F)) * FMath::FRandRange(0.8f, 1.f);
			bMicroDimming = MicroLost < 0.1f;

			// Warning: 1-3 heavy blinks over the next couple of seconds.
			WarningBlinks.Reset();
			const int32 NB = FMath::RandRange(1, 3);
			for (int32 I = 0; I < NB; ++I) WarningBlinks.Add(0.2f + I * FMath::FRandRange(0.7f, 1.0f));
			Micro = EMicro::Warning;
			MicroTimer = 0.f;
		}
		break;
	}
	case EMicro::Warning:
	{
		MicroTimer += RealDt;
		float Lid = 0.f;
		for (float Start : WarningBlinks)
		{
			const float T = (MicroTimer - Start) / 0.75f;
			if (T > 0.f && T < 1.f)
			{
				// slow, heavy: close 30%, hold 25%, open 45%
				Lid = FMath::Max(Lid, T < 0.3f ? T / 0.3f : (T < 0.55f ? 1.f : 1.f - (T - 0.55f) / 0.45f));
			}
		}
		BlinkAmount = FMath::Max(BlinkAmount, Lid * 0.92f);
		const float WarnEnd = WarningBlinks.Num() ? WarningBlinks.Last() + 0.9f : 1.f;
		if (MicroTimer > WarnEnd)
		{
			Micro = EMicro::FadeOut;
			MicroTimer = 0.f;
			MicroFade = FMath::Lerp(1.5f, 0.6f, SmoothStep(45.f, 100.f, F));
		}
		break;
	}
	case EMicro::FadeOut:
	{
		MicroTimer += RealDt;
		const float T = FMath::Clamp(MicroTimer / MicroFade, 0.f, 1.f);
		const float Max = bMicroDimming ? 0.85f : 1.f;
		BlackAmount = T * T * Max * Settings.MicrosleepIntensity;
		if (T >= 1.f)
		{
			MicroTimer = 0.f;
			if (bMicroDimming)
			{
				Micro = EMicro::FadeIn;
			}
			else
			{
				// Lost time: keep the black short and run the world fast (implementation note in 6.4).
				const float Dilation = FMath::Clamp(MicroLost / 0.3f, 1.f, 15.f);
				MicroBlackReal = MicroLost / Dilation;
				UGameplayStatics::SetGlobalTimeDilation(this, Dilation);
				HeldThrottle = Input.Throttle * 0.85f;
				DriftSteer = Input.Steer * 0.3f + FMath::FRandRange(-0.1f, 0.1f);
				Micro = EMicro::Black;
				MicrosleepCount++;
			}
		}
		break;
	}
	case EMicro::Black:
	{
		MicroTimer += RealDt;
		BlackAmount = Settings.MicrosleepIntensity;
		if (MicroTimer >= MicroBlackReal)
		{
			// Snap back: instant cut, sharp audio, a jolt.
			UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
			BlackAmount = 0.f;
			BlinkAmount = 0.f;
			Micro = EMicro::None;
			MicroCooldown = 0.f;
			Fatigue->AddAdrenaline(5.f);
			AlertFlash = 0.6f;
			Audio->TriggerImpact(0.25f);
			Audio->TriggerBreath(1);
			Symptoms->Startle(1.f);
			Jolt(0.8f);
		}
		break;
	}
	case EMicro::FadeIn:
	{
		MicroTimer += RealDt;
		const float T = FMath::Clamp(MicroTimer / 0.7f, 0.f, 1.f);
		BlackAmount = (1.f - T) * 0.85f * Settings.MicrosleepIntensity;
		if (T >= 1.f)
		{
			Micro = EMicro::None;
			MicroCooldown = 0.f;
		}
		break;
	}
	}
}

void ASHCarPawn::UpdateBlinks(float RealDt)
{
	if (Micro == EMicro::Warning) return;   // warning blinks drive the lids

	const float F = Fatigue->GetEffective();
	const float Groggy = Fatigue->GetGrogginess();
	if (BlinkTimer >= 0.f)
	{
		BlinkTimer += RealDt;
		const float T = BlinkTimer / BlinkDuration;
		const float Lid = T < 0.3f ? T / 0.3f : (T < 0.5f ? 1.f : 1.f - (T - 0.5f) / 0.5f);
		BlinkAmount = FMath::Clamp(Lid, 0.f, 1.f) * BlinkDepth;
		if (T >= 1.f) { BlinkTimer = -1.f; BlinkAmount = 0.f; }
		return;
	}
	BlinkAmount = 0.f;
	if (F < 25.f && Groggy <= 0.f) return;

	NextBlink -= RealDt;
	if (NextBlink <= 0.f)
	{
		const float K = SmoothStep(25.f, 100.f, F);
		BlinkTimer = 0.f;
		BlinkDuration = FMath::Lerp(0.35f, 0.95f, FMath::Max(K, Groggy));
		BlinkDepth = FMath::Lerp(0.55f, 1.f, FMath::Max(K, Groggy));
		NextBlink = FMath::Lerp(10.f, 3.5f, K) * FMath::FRandRange(0.6f, 1.4f);
	}
}

// ---------------------------------------------------------------------------------------------
// Vision (outline 6.5, 6.6)

void ASHCarPawn::UpdateVision(float RealDt)
{
	ASHGameMode* Mode = GM();
	const FSHSettings Settings = Mode ? Mode->Settings : FSHSettings();
	VisionTime += RealDt;
	AlertFlash = FMath::Max(0.f, AlertFlash - RealDt / 4.f);

	const float F = Fatigue->GetEffective();
	const float Adrenaline = Fatigue->GetAdrenaline();
	const float Groggy = Fatigue->GetGrogginess();

	float Tunnel = FMath::Pow(FMath::Clamp((F - 35.f) / 58.f, 0.f, 1.f), 0.7f);
	Tunnel *= 1.f + 0.07f * FMath::Sin(VisionTime * 0.9f);             // slow breathing
	Tunnel *= 1.f - FMath::Clamp(Adrenaline / 12.f, 0.f, 0.75f);       // adrenaline widens it
	Tunnel *= 1.f - 0.6f * AlertFlash;
	Tunnel = FMath::Max(Tunnel, Groggy * 0.35f);
	TunnelAmount = FMath::FInterpTo(TunnelAmount, FMath::Clamp(Tunnel, 0.f, 1.f) * Settings.TunnelIntensity, RealDt, 3.f);

	const float DarkTarget = SmoothStep(32.f, 100.f, F) * (1.f - 0.4f * AlertFlash) * Settings.DarknessIntensity;
	Darkness = FMath::FInterpTo(Darkness, DarkTarget, RealDt, 1.5f);

	FPostProcessSettings& PP = Camera->PostProcessSettings;
	// Oncoming headlights: glare now, and night sight that takes a few seconds to come back after
	// them (longer the more tired you are).
	const float Recover = FMath::Lerp(2.f, 6.f, FMath::Clamp(Fatigue->GetEffective() / 100.f, 0.f, 1.f));
	Dazzle = FMath::Max(Glare, Dazzle - RealDt / Recover);
	PP.AutoExposureBias = NightExposureEV - 0.7f * Dazzle;
	const float Sat = 1.f - 0.75f * TunnelAmount;
	PP.ColorSaturation = FVector4(Sat, Sat, Sat, 1.f);
	// Darkness beyond the headlights: crush the low end of the image, harder as fatigue rises.
	// Night eyes (and night film): what the headlights don't reach turns blue-grey and loses its
	// colour, while the lit road stays warm.
	const float Gain = 1.f - 0.85f * Darkness;
	PP.ColorGainShadows = FVector4(Gain * 0.84f, Gain * 0.93f, Gain * 1.14f, 1.f);
	const float ShadowSat = 0.5f * (1.f - 0.5f * TunnelAmount);
	PP.ColorSaturationShadows = FVector4(ShadowSat, ShadowSat, ShadowSat, 1.f);
	PP.ColorCorrectionShadowsMax = 0.09f + 0.10f * Darkness;
	PP.VignetteIntensity = FMath::Clamp(0.35f + 0.6f * TunnelAmount, 0.f, 1.f);
	if (bDaylight)
	{
		// Day: neutral shadows and full colour; a light vignette.
		PP.ColorGainShadows = FVector4(1.f, 1.f, 1.f, 1.f);
		PP.ColorSaturationShadows = FVector4(1.f, 1.f, 1.f, 1.f);
		PP.VignetteIntensity = 0.25f;
	}
	PP.SceneFringeIntensity = 3.f * TunnelAmount + 4.f * Groggy + 2.5f * Symptoms->Ghost;
	// Halos round the lights as fatigue rises (and through watering eyes).
	// A beaded windscreen smears every light into a halo.
	PP.BloomIntensity = 0.8f + 2.2f * Symptoms->Glow + (Rain ? 1.0f * Rain->GetGlassCover() : 0.f) + 1.2f * Glare;
	// The road breathing (vertigo).
	Camera->SetFieldOfView(78.f + Symptoms->FovOffset);

	// Focus: the eyes lock on the glass (the road goes soft), or on the distance (the gauges go soft),
	// or everything swims (watering eyes, groggy after a long nap). A large virtual sensor gives the
	// wide driver's-eye lens enough blur to notice.
	const float Far = FMath::Max(Symptoms->FarBlur, Groggy * 0.7f);
	const float Near = Symptoms->NearBlur;
	const float Soft = Symptoms->SoftBlur;
	const float Blur = FMath::Max3(Far, Near, Soft);
	const bool bDof = Blur > 0.01f;
	PP.bOverride_DepthOfFieldFocalDistance = bDof;
	PP.bOverride_DepthOfFieldFstop = bDof;
	PP.bOverride_DepthOfFieldSensorWidth = bDof;
	if (bDof)
	{
		PP.DepthOfFieldSensorWidth = 144.f;
		if (Blur == Near) { PP.DepthOfFieldFocalDistance = 5000.f; PP.DepthOfFieldFstop = FMath::Lerp(40.f, 2.5f, FMath::Sqrt(Near)); }
		else if (Blur == Far) { PP.DepthOfFieldFocalDistance = 90.f; PP.DepthOfFieldFstop = FMath::Lerp(40.f, 1.4f, FMath::Sqrt(Far)); }
		else { PP.DepthOfFieldFocalDistance = 350.f; PP.DepthOfFieldFstop = FMath::Lerp(40.f, 1.4f, FMath::Sqrt(Soft)); }
	}
	UpdateGhost();
}

UTexture* ASHCarPawn::GetGhostTexture() const
{
	return (GhostTarget && GhostCapture && GhostCapture->bCaptureEveryFrame) ? GhostTarget : nullptr;
}

void ASHCarPawn::UpdateGhost()
{
	const bool bOn = Symptoms && Symptoms->Ghost > 0.01f && !bCrashing;
	if (!bOn)
	{
		if (GhostCapture->bCaptureEveryFrame) GhostCapture->bCaptureEveryFrame = false;
		return;
	}
	// Half the screen's resolution and the same shape, so the second image lines up.
	FVector2D View(1280.f, 720.f);
	if (GEngine && GEngine->GameViewport) GEngine->GameViewport->GetViewportSize(View);
	const int32 W = FMath::Clamp(FMath::RoundToInt(View.X * 0.5f), 64, 1280);
	const int32 H = FMath::Clamp(FMath::RoundToInt(View.Y * 0.5f), 36, 720);
	if (!GhostTarget)
	{
		GhostTarget = NewObject<UTextureRenderTarget2D>(this);
		GhostTarget->RenderTargetFormat = RTF_RGBA16f;
		GhostTarget->ClearColor = FLinearColor::Black;
		GhostTarget->InitAutoFormat(W, H);
		GhostCapture->TextureTarget = GhostTarget;
	}
	else if (GhostTarget->SizeX != W || GhostTarget->SizeY != H)
	{
		GhostTarget->ResizeTarget(W, H);
	}
	GhostCapture->FOVAngle = Camera->FieldOfView;
	GhostCapture->PostProcessSettings = Camera->PostProcessSettings;
	GhostCapture->PostProcessSettings.bOverride_DepthOfFieldFocalDistance = false;
	GhostCapture->PostProcessSettings.bOverride_DepthOfFieldFstop = false;
	GhostCapture->PostProcessSettings.bOverride_VignetteIntensity = false;
	GhostCapture->PostProcessBlendWeight = 1.f;
	if (!GhostCapture->IsActive()) GhostCapture->Activate();
	GhostCapture->bCaptureEveryFrame = true;
}

void ASHCarPawn::Jolt(float Strength)
{
	ASHGameMode* Mode = GM();
	if (Mode && !Mode->Settings.bCameraJolts) return;
	JoltVelocity += FVector(FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(0.3f, 1.f)) * 60.f * Strength;
}

void ASHCarPawn::UpdateHead(float RealDt)
{
	// Mouse / right stick look, recentring when left alone.
	LookYaw = FMath::Clamp(LookYaw + Input.LookX, -110.f, 110.f);
	LookPitch = FMath::Clamp(LookPitch + Input.LookY, -45.f, 30.f);
	const bool bLooking = FMath::Abs(Input.LookX) + FMath::Abs(Input.LookY) > 0.01f;
	LookIdle = bLooking ? 0.f : LookIdle + RealDt;
	if (LookIdle > 1.5f)
	{
		LookYaw = FMath::FInterpTo(LookYaw, 0.f, RealDt, 2.f);
		LookPitch = FMath::FInterpTo(LookPitch, 0.f, RealDt, 2.f);
	}

	// Jolt spring (rumble, impacts, snapping awake).
	const float K = 180.f, D = 14.f;
	JoltVelocity += (-JoltOffset * K - JoltVelocity * D) * RealDt;
	JoltOffset += JoltVelocity * RealDt;

	// Rumble strip vibration.
	FVector Buzz = FVector::ZeroVector;
	if (bWasOnRumble)
	{
		Buzz = FVector(0, FMath::FRandRange(-0.25f, 0.25f), FMath::FRandRange(-0.4f, 0.4f));
	}

	// Grogginess: slow head sway.
	const float Groggy = Fatigue->GetGrogginess();
	const float Sway = Groggy * 3.f;

	// The head rides with the seat. Cornering and braking throw it a centimetre or two to the outside
	// or forward, and the neck holds it about a third of the way back towards level, so the cockpit
	// stays almost still in view while the horizon tilts with the body roll.
	const FVector2D SwayTarget(FMath::Clamp(-LongAccel * 0.30f, -3.f, 3.f), FMath::Clamp(-LateralAccel * 0.35f, -3.5f, 3.5f));
	HeadSwayVel += ((SwayTarget - HeadSway) * 40.f - HeadSwayVel * 9.f) * RealDt;
	HeadSway += HeadSwayVel * RealDt;
	// Engine shake through the seat, rising with the revs.
	const float Idle = (!bResting && Fuel > 0.f) ? 0.035f + Rpm / 6000.f * 0.03f : 0.f;
	const FVector Engine(0, Idle * FMath::Sin(VisionTime * 151.f), Idle * FMath::Sin(VisionTime * 173.f + 1.f));

	// Fatigue symptoms (nods, jerks, vertigo), and the head sinking as a microsleep takes hold.
	const bool bMotion = !GM() || GM()->Settings.bCameraJolts;
	const float MicroNod = (Micro == EMicro::FadeOut || Micro == EMicro::Black) ? BlackAmount * (bMotion ? 1.f : 0.35f) : 0.f;
	const float SymPitch = Symptoms->HeadPitch - 9.f * MicroNod;
	const FVector SymDrop(0.f, 0.f, Symptoms->HeadDrop - 2.5f * MicroNod);

	HeadPivot->SetRelativeLocation(EyePos + JoltOffset + Buzz + Engine + FVector(HeadSway.X, HeadSway.Y, 0.f) + SymDrop);
	HeadPivot->SetRelativeRotation(FRotator(
		LookPitch - BodyPitch * 0.3f + JoltOffset.Z * 0.4f + Sway * FMath::Sin(VisionTime * 0.37f) + SymPitch,
		LookYaw + JoltOffset.Y * 0.3f + Sway * FMath::Sin(VisionTime * 0.23f + 1.f),
		-BodyRoll * 0.35f + JoltOffset.X * 0.2f + Symptoms->HeadRoll));
	if (bTestCamera) HeadPivot->SetRelativeLocationAndRotation(TestCamLoc, TestCamRot);

	// The steering wheel turns 15.5 times the front wheels, and shivers a little on rough ground.
	const float Kick = bWasOnRumble ? FMath::FRandRange(-1.5f, 1.5f) : (RoadInfo.Surface == ESHSurface::Asphalt ? 0.f : FMath::FRandRange(-0.6f, 0.6f));
	WheelSpin->SetRelativeRotation(FRotator(0, 0, RoadWheelDeg * SteeringRatio + Kick * FMath::Min(GetSpeedKmh() / 40.f, 1.f)));
}

void ASHCarPawn::UpdateLights()
{
	const bool bOn = !bResting && (!bDaylight || bHighBeam || bLightsForced);
	// In twilight the eye is adapted to the sky: the beams are faint pools, not the night's tunnel of light.
	// (The exposure is set for the sky, several stops over the night's: take that back off the lamps, and then
	// some, since against the sky's light they barely show.)
	const float Beam = (bHighBeam ? 2.4f : 1.f) * ((bDaylight && bLightsForced) ? 0.05f * FMath::Exp2(DefaultNightExposure - NightExposureEV) : 1.f);
	for (USpotLightComponent* L : {HeadlightL.Get(), HeadlightR.Get()})
	{
		const bool bBroken = (L == HeadlightL && bLeftHeadlightBroken);
		L->SetVisibility(bOn && !bBroken);
		// The shadowed beam: no shadow when it's too faint to throw one (the midsummer twilight).
		if (L == HeadlightR && L->CastShadows == (bDaylight && bLightsForced)) L->SetCastShadows(!(bDaylight && bLightsForced));
		L->SetIntensity(16000.f * Beam);
		L->SetAttenuationRadius(bHighBeam ? 26000.f : 12000.f);
		L->SetOuterConeAngle(bHighBeam ? 24.f : 30.f);
		FRotator R = L->GetRelativeRotation();
		R.Pitch = bHighBeam ? -0.5f : -2.5f;
		L->SetRelativeRotation(R);
	}
	TailLight->SetVisibility(bOn);
	DashLight->SetVisibility(!bResting && (!bDaylight || bLightsForced));
}

void ASHCarPawn::UpdateGauges(float Dt)
{
	if (!SpeedNeedle || !RpmNeedle || !FuelNeedle) return;
	// Mechanical needles: sprung and damped, so they swing up and settle rather than snap.
	const bool bPower = !bResting;
	const bool bRunning = bPower && Fuel > 0.f;
	const float SpeedT = bPower ? FMath::Lerp(-130.f, 130.f, FMath::Clamp(GetSpeedKmh() / 200.f, 0.f, 1.f)) : -130.f;
	const float RpmT = bRunning ? FMath::Lerp(-130.f, 130.f, FMath::Clamp(Rpm / 7000.f, 0.f, 1.f)) : -130.f;
	const float FuelT = bPower ? FMath::Lerp(-50.f, 50.f, FMath::Clamp(Fuel / TankSize, 0.f, 1.f)) : -50.f;
	const int32 Sub = FMath::Clamp(FMath::CeilToInt(Dt * 240.f), 1, 60);
	for (int32 I = 0; I < Sub; ++I)
	{
		const float H = Dt / Sub;
		SpeedNeedleVel += ((SpeedT - SpeedNeedleAngle) * 200.f - SpeedNeedleVel * 21.f) * H;
		SpeedNeedleAngle += SpeedNeedleVel * H;
		RpmNeedleVel += ((RpmT - RpmNeedleAngle) * 500.f - RpmNeedleVel * 34.f) * H;
		RpmNeedleAngle += RpmNeedleVel * H;
	}
	FuelNeedleAngle = FMath::FInterpTo(FuelNeedleAngle, FuelT, Dt, 0.8f);   // fuel gauges are heavily damped
	// A cable-driven speedometer trembles a little once it is moving.
	const float Tremble = GetSpeedKmh() > 5.f ? 0.35f * FMath::Sin(VisionTime * 11.f) + 0.2f * FMath::Sin(VisionTime * 23.f) : 0.f;
	SpeedNeedle->SetRelativeRotation(FRotator(0.f, 0.f, SpeedNeedleAngle + Tremble));
	RpmNeedle->SetRelativeRotation(FRotator(0.f, 0.f, RpmNeedleAngle));
	FuelNeedle->SetRelativeRotation(FRotator(0.f, 0.f, FuelNeedleAngle));
}

void ASHCarPawn::SetClockSlip(const FString& Text, float Seconds)
{
	ClockSlipText = Text;
	ClockSlipUntil = FPlatformTime::Seconds() + Seconds;
	DashTimer = 0.f;
}

void ASHCarPawn::UpdateDashboard()
{
	DashTimer -= FApp::GetDeltaTime();
	if (DashTimer > 0.f) return;
	DashTimer = 0.1f;

	// Ignition off at the lay-by: the instruments go dark, the LCD clock stays on.
	const bool bPower = !bResting;
	for (UPrimitiveComponent* P : BacklitParts) if (P) P->SetVisibility(bPower);
	ASHGameMode* Mode = GM();
	const bool bClockSlip = FPlatformTime::Seconds() < ClockSlipUntil;
	if (ClockText) ClockText->SetText(FText::FromString(bClockSlip ? ClockSlipText : (Mode ? SHTime::Clock(Mode->GetClock()) : TEXT("--:--"))));
	const bool bRunning = bPower && Fuel > 0.f;
	if (LampHighBeam) LampHighBeam->SetVisibility(bPower && bHighBeam);
	if (LampHeater) LampHeater->SetVisibility(bPower && bHeaterOn);
	if (LampBattery) LampBattery->SetVisibility(bPower && !bRunning);
	if (LampOil) LampOil->SetVisibility(bPower && !bRunning);
	if (LampFuel) LampFuel->SetVisibility(bPower && Fuel < 6.f);
	if (!bPower) return;

	if (GearText)
	{
		if (Gear < 0) GearText->SetText(FText::FromString(TEXT("R")));
		else GearText->SetText(FText::FromString(FString::Printf(TEXT("%s%d"), bManual ? TEXT("") : TEXT("D"), Gear)));
	}
	if (OdoText)
	{
		const int32 Tenths = FMath::FloorToInt(Odometer / 100.f);
		OdoText->SetText(FText::FromString(FString::Printf(TEXT("%05d.%d"), Tenths / 10, Tenths % 10)));
	}
}

bool ASHCarPawn::RadioLineOfSight(const UWorld* World, const FVector& From, int32 Station, const AActor* Ignore)
{
	if (!World || Station < 0 || Station >= FSHRadio::NumStations) return false;
	// Chosen from a survey of the stage: 94.2 comes and goes all the way, 97.6 holds except along the
	// second ledge, and 103.1, from the town over the pass, is lost in the mountains and comes back
	// only near the start and the finish.
	static const float TxYaw[FSHRadio::NumStations] = {150.f, 30.f, 0.f};
	static const float TxRise[FSHRadio::NumStations] = {0.004f, 0.004f, 0.009f};   // tangent of the angle up to the mast
	const float TxRad = FMath::DegreesToRadians(TxYaw[Station]);
	const FVector To = From + FVector(FMath::Cos(TxRad), FMath::Sin(TxRad), 0.f) * 2500000.f + FVector(0.f, 0.f, 2500000.f * TxRise[Station]);   // 25 km off
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SHRadio), false, Ignore);
	return !World->LineTraceTestByObjectType(From, To, FCollisionObjectQueryParams(ECC_WorldStatic), Params);
}

void ASHCarPawn::CycleWipers()
{
	if (!Rain) return;
	Rain->CycleWiperMode();
	if (ASHGameMode* Mode = GM()) Mode->ShowToast(FString::Printf(TEXT("Wipers  ·  %s"), Rain->GetWiperModeName()), 2.f);
}

// Weather on the car: drops on the screen, the wipers, rain in the beams, a wet road.
void ASHCarPawn::SplashWindscreen()
{
	if (Rain) Rain->Prefill(1.f);
}

void ASHCarPawn::UpdateRain(float Dt)
{
	ASHGameMode* Mode = GM();
	if (!Rain) return;
	const float RainNow = Mode ? Mode->GetRain() : 0.f;
	RoadWet = Mode ? Mode->GetRoadWetness() : 0.f;
	if (Mode && Mode->GetWeatherSnapCount() != SeenWeatherSnap)
	{
		SeenWeatherSnap = Mode->GetWeatherSnapCount();
		Rain->Prefill(RainNow);
	}
	const float YawRad = FMath::DegreesToRadians(Yaw);
	const FVector2D Fwd(FMath::Cos(YawRad), FMath::Sin(YawRad)), Right(-Fwd.Y, Fwd.X);
	const float Beam = !bResting ? (bLeftHeadlightBroken ? 0.6f : 1.f) : 0.f;
	USHRain::FFrame F;
	F.Dt = Dt;
	F.Rain = RainNow;
	F.LocalVelocity = FVector(FVector2D::DotProduct(Velocity, Fwd), FVector2D::DotProduct(Velocity, Right), 0.f) * 100.f;
	F.BeamLight = Beam * (bHighBeam ? 1.25f : 1.f);
	F.bHighBeam = bHighBeam;
	// At night the headlights' spill lights up every drop (and oncoming lamps more); by day the drops only catch the sky.
	const float Day = Mode ? Mode->GetDaylight() : 0.f;
	F.GlassLight = 0.12f + 0.88f * Beam * (bHighBeam ? 1.3f : 1.f) * (1.f - Day) + 1.1f * Day + 2.5f * Glare;
	F.bStreaks = !bCrashing;
	F.bPowered = !bResting && !bCrashImpacted;
	Rain->Update(F);
}

void ASHCarPawn::NextRadioStation()
{
	SetRadioStation(RadioStation + 1 >= FSHRadio::NumStations ? -1 : RadioStation + 1);
}

// The radio (outline 11). Each station's transmitter stands on a hill some 25 km away. Reception
// needs a clear line to it: where a spur, a cutting or the mountain itself is in the way, the
// station sinks into static.
void ASHCarPawn::UpdateRadio(float RealDt)
{
	ASHGameMode* Mode = GM();
	const bool bOn = RadioStation >= 0 && !bResting && Fuel > 0.f && !bCrashImpacted;
	RadioTraceTimer -= RealDt;
	if (bOn && RadioTraceTimer <= 0.f)
	{
		RadioTraceTimer = 0.25f;
		static const float TxPower[FSHRadio::NumStations] = {0.95f, 0.8f, 0.9f};
		const bool bBlocked = !RadioLineOfSight(GetWorld(), GetActorLocation() + FVector(0.f, 0.f, 140.f), RadioStation, this);
		RadioTarget = TxPower[RadioStation] * (bBlocked ? 0.18f : 1.f);
	}
	const float Drift = 0.88f + 0.12f * FMath::Sin(VisionTime * 0.23f + RadioStation * 2.f);
	RadioSignal = FMath::FInterpTo(RadioSignal, bOn ? RadioTarget * Drift : 0.f, RealDt, 1.2f);
	if (bRadioSnap && bOn && RadioTraceTimer > 0.f)
	{
		RadioSignal = RadioTarget * Drift;
		bRadioSnap = false;
	}
	if (Audio)
	{
		Audio->RadioStation = bOn ? RadioStation : -1;
		Audio->RadioSignal = RadioSignal;
		if (Mode) Audio->RadioVolume = Mode->Settings.RadioVolume;
	}
	if (RadioText)
	{
		RadioText->SetText(FText::FromString(bOn ? FString::Printf(TEXT("FM %s"), FSHRadio::Frequency(RadioStation)) : FString()));
	}
}

void ASHCarPawn::UpdateAudio()
{
	if (!Audio) return;
	ASHGameMode* Mode = GM();
	const float F = Fatigue->GetEffective();

	Audio->Rpm = Rpm;
	Audio->Throttle = ThrottleApplied;
	Audio->SpeedKmh = GetSpeedKmh();
	int32 Surf = int32(RoadInfo.Surface);
	if (Surf == int32(ESHSurface::Asphalt) && FMath::Abs(RoadInfo.Lateral) + 80.f > ASHRoad::ShoulderOuter && !RoadInfo.bInRestStop) Surf = int32(ESHSurface::Gravel);
	Audio->Surface = Surf;
	Audio->Rumble = bWasOnRumble ? FMath::Min(GetSpeedKmh() / 60.f, 1.f) : 0.f;
	Audio->Squeal = (Surf == int32(ESHSurface::Asphalt) || Surf == int32(ESHSurface::Rumble)) && !bCrashing ? TyreSlide : 0.f;
	Audio->EngineOn = (!bResting && Fuel > 0.f && !bCrashImpacted) ? 1.f : 0.f;
	Audio->WindowOpen = bWindowOpen ? 1.f : 0.f;
	Audio->HeaterOn = (bHeaterOn && !bResting) ? 1.f : 0.f;
	Audio->Crickets = (GetSpeedKmh() < 40.f || bResting) ? (Mode && Mode->GetRain() > 0.2f ? 0.f : 1.f) : 0.25f * (Mode && Mode->GetRain() > 0.2f ? 0.f : 1.f);
	Audio->WeatherRain = Mode ? Mode->GetRain() : 0.f;
	Audio->RoadWet = RoadWet;
	Audio->WiperPos = Rain ? Rain->GetWiperPosition() : 0.f;
	Audio->WiperDry = Rain && Rain->IsWipingDry() ? 1.f : 0.f;
	if (Mode) Audio->RingingVolume = Mode->Settings.RingingVolume;
	Audio->Heartbeat = Symptoms->HeartVolume;
	Audio->HeartRate = Symptoms->HeartRate;
	Audio->HeartSkip = Symptoms->HeartSkip;

	if (!bCrashing)
	{
		const float Muffle = FMath::Clamp(SmoothStep(25.f, 100.f, F) * 0.75f + BlackAmount * 0.25f + Symptoms->MuffleAdd, 0.f, 1.f);
		Audio->Muffle = Muffle;
		float World = (1.f - BlackAmount * (bMicroDimming ? 0.6f : 0.97f)) * Symptoms->HearingGain;
		if (Mode) World *= Mode->GetWorldAudioGain();
		Audio->WorldGain = World;
		Audio->Ringing = Symptoms->Ring;
	}
}

// ---------------------------------------------------------------------------------------------
// The final moment (outline 9.2)

void ASHCarPawn::StartCrash(const FHitResult& Hit, float TimeToImpact)
{
	if (bCrashing) return;
	bCrashing = true;
	bCrashImpacted = false;
	bCrashFinished = false;
	CrashReal = 0.f;
	Micro = EMicro::None;
	BlackAmount = 0.f;
	BlinkAmount = 0.f;
	TunnelAmount = 0.f;

	ASHGameMode* Mode = GM();
	const FSHSettings Settings = Mode ? Mode->Settings : FSHSettings();
	CrashSlowSeconds = Settings.bShortCrash ? 1.2f : 3.0f;
	CrashFadeStart = CrashSlowSeconds;
	// Pick the dilation so the impact lands early in the slow-motion window.
	CrashDilation = FMath::Clamp(TimeToImpact / (CrashSlowSeconds * 0.35f), 0.10f, 0.22f);
	UGameplayStatics::SetGlobalTimeDilation(this, CrashDilation);

	// Hard cut to an outside camera with a clear view of the impact.
	const FVector Impact = Hit.bBlockingHit ? FVector(Hit.ImpactPoint) : GetActorLocation() + GetActorForwardVector() * 300.f;
	FVector2D VHat2 = Velocity.GetSafeNormal();
	if (VHat2.IsNearlyZero()) VHat2 = FVector2D(GetActorForwardVector());
	const FVector VHat(VHat2, 0.f);
	const FVector Side(-VHat.Y, VHat.X, 0.f);
	const FVector Car = GetActorLocation();
	const FVector Focus = (Impact + Car) * 0.5f + FVector(0, 0, 40.f);
	TArray<FVector> Candidates = {
		Focus + Side * 950.f + FVector(0, 0, 120.f),                    // side
		Focus - Side * 950.f + FVector(0, 0, 120.f),
		Impact + VHat * 700.f + Side * 350.f + FVector(0, 0, 45.f),     // low front
		Car - VHat * 1500.f + Side * 700.f + FVector(0, 0, 950.f),      // high and wide
	};
	int32 Pick = Candidates.Num() - 1;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SHCrashCam), true, this);
	for (int32 I = 0; I < Candidates.Num(); ++I)
	{
		FHitResult Block;
		const bool bBlocked = GetWorld()->LineTraceSingleByChannel(Block, Candidates[I], Focus, ECC_Visibility, Params)
			|| GetWorld()->LineTraceSingleByChannel(Block, Candidates[I], Car + FVector(0, 0, 60.f), ECC_Visibility, Params);
		if (!bBlocked) { Pick = I; break; }
	}
	const FVector CamPos = Candidates[Pick];
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	CrashCamera = GetWorld()->SpawnActor<ACameraActor>(CamPos, (Focus - CamPos).Rotation(), SP);
	if (CrashCamera)
	{
		UCameraComponent* CC = CrashCamera->GetCameraComponent();
		CC->SetFieldOfView(Pick == 3 ? 45.f : 60.f);
		CC->bConstrainAspectRatio = false;
		CC->PostProcessSettings = Camera->PostProcessSettings;
		CC->PostProcessSettings.bOverride_DepthOfFieldFocalDistance = false;
		CC->PostProcessSettings.bOverride_DepthOfFieldFstop = false;
		CC->PostProcessSettings.bOverride_DepthOfFieldSensorWidth = false;
		CC->PostProcessSettings.BloomIntensity = 0.8f;
		CC->PostProcessSettings.ColorGainShadows = FVector4(0.84f, 0.93f, 1.14f, 1.f);
		CC->PostProcessSettings.ColorSaturation = FVector4(0.8f, 0.8f, 0.8f, 1.f);
		CC->PostProcessSettings.VignetteIntensity = 0.5f;
		CC->PostProcessSettings.AutoExposureBias = NightExposureEV + 0.5f;
		CC->PostProcessBlendWeight = 1.f;
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			PC->SetViewTarget(CrashCamera);
		}
	}
	SetCockpitView(false);
	for (UStaticMeshComponent* Lens : HeadlightLenses) Lens->SetVisibility(true);
}

void ASHCarPawn::OnCrashImpact(const FHitResult& Hit)
{
	bCrashImpacted = true;
	LeftLightKillTime = CrashReal + FMath::FRandRange(0.3f, 0.9f);

	// Hand the car over to rigid-body physics for the impact itself.
	Body->SetCollisionResponseToAllChannels(ECR_Block);
	Body->SetSimulatePhysics(true);
	Body->SetMassOverrideInKg(NAME_None, Mass, true);
	Body->SetPhysicsLinearVelocity(FVector(Velocity * 100.f, 0.f));
	Body->SetPhysicsAngularVelocityInDegrees(FVector(FMath::FRandRange(-160.f, 160.f), FMath::FRandRange(-60.f, 60.f), FMath::FRandRange(-260.f, 260.f)));

	// Glass and debris.
	UMaterialInterface* GlassMat = SHAssets::Lit(this, FLinearColor(0.55f, 0.65f, 0.7f));
	UMaterialInterface* PaintMat = SHAssets::Lit(this, FLinearColor(0.05f, 0.07f, 0.11f));
	const FVector Front = GetActorLocation() + GetActorForwardVector() * 200.f + FVector(0, 0, 40.f);
	for (int32 I = 0; I < 36; ++I)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AStaticMeshActor* D = GetWorld()->SpawnActor<AStaticMeshActor>(Front + FMath::VRand() * 40.f, FRotator(FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f), 0), SP);
		if (!D) continue;
		UStaticMeshComponent* M = D->GetStaticMeshComponent();
		M->SetMobility(EComponentMobility::Movable);
		M->SetStaticMesh(SHAssets::Cube());
		const bool bGlass = I < 28;
		M->SetMaterial(0, bGlass ? GlassMat : PaintMat);
		const float S = bGlass ? FMath::FRandRange(0.02f, 0.07f) : FMath::FRandRange(0.08f, 0.2f);
		D->SetActorScale3D(FVector(S, S * FMath::FRandRange(0.5f, 1.5f), bGlass ? 0.006f : S * 0.2f));
		M->SetCollisionProfileName(TEXT("PhysicsActor"));
		M->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
		M->SetSimulatePhysics(true);
		const FVector V = FVector(Velocity * 100.f * FMath::FRandRange(0.2f, 0.7f), 0.f) + FMath::VRand() * 500.f + FVector(0, 0, FMath::FRandRange(150.f, 600.f));
		M->SetPhysicsLinearVelocity(V);
		M->SetPhysicsAngularVelocityInDegrees(FMath::VRand() * 720.f);
		D->SetLifeSpan(60.f);
		Debris.Add(D);
	}
	Audio->TriggerImpact(1.f);
}

void ASHCarPawn::UpdateCrash(float GameDt, float RealDt)
{
	ASHGameMode* Mode = GM();
	const FSHSettings Settings = Mode ? Mode->Settings : FSHSettings();
	CrashReal += RealDt;

	// Before the impact the car carries on, brakes locked; it cannot be avoided any more.
	if (!bCrashImpacted)
	{
		const int32 Steps = FMath::Clamp(FMath::CeilToInt(GameDt / (1.f / 240.f)), 1, 20);
		for (int32 I = 0; I < Steps && !bCrashImpacted; ++I)
		{
			SimulateStep(GameDt / Steps, 0.f, 1.f, Input.Steer, Input.bDigitalSteer);
		}
		// Safety: if the obstacle somehow is not reached, force the impact.
		if (!bCrashImpacted && CrashReal > CrashSlowSeconds * 0.8f)
		{
			OnCrashImpact(FHitResult());
		}
	}
	if (LeftLightKillTime > 0.f && CrashReal > LeftLightKillTime)
	{
		HeadlightL->SetVisibility(false);
		if (HeadlightLenses.Num()) HeadlightLenses[0]->SetVisibility(false);
		LeftLightKillTime = -1.f;
	}

	// Sound slows, drops in pitch and fades; the ringing rises in its place.
	const float SlowT = FMath::Clamp(CrashReal / CrashSlowSeconds, 0.f, 1.f);
	Audio->SlowMo = SlowT;
	Audio->Muffle = 0.3f + 0.5f * SlowT;
	const float FadeT = FMath::Clamp((CrashReal - CrashFadeStart) / 1.5f, 0.f, 1.f);
	const float HoldEnd = CrashFadeStart + 1.5f + 1.5f;
	Audio->WorldGain = FMath::Max(0.f, 1.f - SlowT * 0.7f - FadeT * 0.3f);
	float Ring = FMath::Clamp((CrashReal - 0.4f) / CrashSlowSeconds, 0.f, 1.f) * 0.7f + FadeT * 0.3f;
	if (CrashReal > HoldEnd - 1.f) Ring *= FMath::Clamp(1.f - (CrashReal - (HoldEnd - 1.f)) / 2.5f, 0.f, 1.f);
	Audio->Ringing = Ring;

	// White (or black, for photosensitivity) as the ringing peaks.
	WhiteAmount = FadeT;
	if (CrashReal > HoldEnd + 1.5f)
	{
		bCrashFinished = true;
	}
}

void ASHCarPawn::ClearCrash()
{
	for (AActor* D : Debris) if (IsValid(D)) D->Destroy();
	Debris.Reset();
	if (IsValid(CrashCamera)) CrashCamera->Destroy();
	CrashCamera = nullptr;
	if (Body->IsSimulatingPhysics())
	{
		Body->SetSimulatePhysics(false);
	}
	Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
	bCrashing = false;
	bCrashImpacted = false;
	bCrashFinished = false;
	WhiteAmount = 0.f;
	LeftLightKillTime = -1.f;
	UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		PC->SetViewTarget(this);
	}
	SetCockpitView(true);
	Audio->SlowMo = 0.f;
	Audio->Ringing = 0.f;
	Audio->WorldGain = 1.f;
}

// ---------------------------------------------------------------------------------------------
// Checkpoints

FSHCarState ASHCarPawn::CaptureState() const
{
	FSHCarState S;
	S.Location = GetActorLocation();
	S.Yaw = Yaw;
	S.Fuel = Fuel;
	S.Damage = Damage;
	S.SteeringPull = SteeringPull;
	S.bLeftHeadlightBroken = bLeftHeadlightBroken;
	S.Odometer = Odometer;
	S.RoadSampleHint = RoadInfo.SampleIndex;
	S.LastRoadDistance = RoadInfo.Distance;
	return S;
}

void ASHCarPawn::TestPlace(const FVector& Location, float YawDeg, float SpeedKmh)
{
	FSHCarState S = CaptureState();
	S.Location = Location;
	S.Yaw = YawDeg;
	S.RoadSampleHint = -1;
	RestoreState(S);
	const float YawRad = FMath::DegreesToRadians(YawDeg);
	Velocity = FVector2D(FMath::Cos(YawRad), FMath::Sin(YawRad)) * SpeedKmh / 3.6f;
	SpeedForward = SpeedKmh / 3.6f;
	Gear = SpeedKmh > 90.f ? 4 : (SpeedKmh > 60.f ? 3 : (SpeedKmh > 30.f ? 2 : 1));
	Rpm = 2500.f;
}

FString ASHCarPawn::TestReport() const
{
	return FString::Printf(TEXT("v=%3.0f beta=%6.1f r=%5.0f af=%6.1f ar=%6.1f wheel=%5.0f align=%5.1f lat=%5.1f lock=%d%d spin=%.2f slide=%.2f gear=%d"),
		Velocity.Size() * 3.6f, BodySlipDeg, FMath::RadiansToDegrees(YawRate), FrontSlipDeg, RearSlipDeg, RoadWheelDeg * SteeringRatio, SteerAlignDeg,
		LateralAccel, bFrontLocked ? 1 : 0, bRearLocked ? 1 : 0, RearSpin, TyreSlide, Gear);
}

void ASHCarPawn::RestoreState(const FSHCarState& S)
{
	ClearCrash();
	Velocity = FVector2D::ZeroVector;
	SpeedForward = 0.f;
	YawRate = 0.f;
	SteerSmoothed = 0.f;
	SteerCommand = 0.f;
	RoadWheelDeg = 0.f;
	LateralAccel = 0.f;
	LongAccel = 0.f;
	SteerAlignDeg = FrontSlipDeg = RearSlipDeg = BodySlipDeg = RearSpin = TyreSlide = 0.f;
	bFrontLocked = bRearLocked = false;
	BodyRoll = BodyRollRate = BodyPitch = BodyPitchRate = BodyHeave = 0.f;
	HeadSway = HeadSwayVel = FVector2D::ZeroVector;
	Gear = 1;
	Rpm = 800.f;
	Yaw = S.Yaw;
	Fuel = S.Fuel;
	Damage = S.Damage;
	SteeringPull = S.SteeringPull;
	bLeftHeadlightBroken = S.bLeftHeadlightBroken;
	Odometer = S.Odometer;
	VisualPitch = VisualRoll = 0.f;
	Micro = EMicro::None;
	MicroCooldown = 0.f;
	BlackAmount = BlinkAmount = 0.f;
	BlinkTimer = -1.f;
	AlertFlash = 0.f;
	JoltOffset = JoltVelocity = FVector::ZeroVector;
	bWasOnRumble = false;
	SetActorLocationAndRotation(S.Location, FRotator(0, S.Yaw, 0), false, nullptr, ETeleportType::ResetPhysics);
	Chassis->SetRelativeLocationAndRotation(FVector(0, 0, -RideHeight), FRotator::ZeroRotator);
	GroundZ = S.Location.Z - RideHeight;
	RoadInfo = FSHRoadQuery();
	if (ASHRoad* R = Road.Get())
	{
		RoadInfo = R->Query(S.Location, S.RoadSampleHint);
	}
	FollowGround(1.f);
}

void ASHCarPawn::SetResting(bool bInResting)
{
	bResting = bInResting;
	if (bResting)
	{
		Velocity = FVector2D::ZeroVector;
		SpeedForward = 0.f;
	}
}
