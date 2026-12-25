#include "SHTraffic.h"

#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SHAssets.h"
#include "SHCarPawn.h"
#include "SHMeshKit.h"
#include "SHRoad.h"
#include "ProceduralMeshComponent.h"

namespace
{
	// Where on the stage (km from the start control) a car is sent towards you, and how far ahead of
	// you it starts. Fixed, so every run meets the same traffic.
	const float StageCarsKm[] = {1.1f, 2.9f, 4.15f, 5.7f, 7.3f};
	constexpr float AheadCm = 65000.f;
	constexpr float HeadBase = 16000.f;      // candelas, like the player's dipped beam

	float Smooth(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / (B - A), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}
}

ASHTraffic::ASHTraffic()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void ASHTraffic::BeginPlay()
{
	Super::BeginPlay();
	Rng.Initialize(7177);
	Cars.SetNum(2);
	for (int32 I = 0; I < Cars.Num(); ++I) BuildCar(Cars[I], I);
	BuildBrokenDown();
}

void ASHTraffic::BuildBrokenDown()
{
	BuildCar(Broken, 2);
	Broken.Beam->SetVisibility(false);
	Broken.HeadMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.02f, 0.02f, 0.02f));
	Broken.TailMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.6f, 0.015f, 0.005f));   // side lights left on
	HazardMID = SHAssets::Lamp(this, FLinearColor(8.f, 3.f, 0.2f));
	Parts.Add(HazardMID);
	for (const FVector& P : {FVector(-233.f, -78.f, 66.f), FVector(-233.f, 78.f, 66.f), FVector(230.f, -80.f, 56.f), FVector(230.f, 80.f, 56.f)})
	{
		UStaticMeshComponent* L = SHAssets::AddShape(this, Broken.Root, SHAssets::Cube(), HazardMID, P, FVector(4.f, 12.f, 8.f));
		L->SetCastShadow(false);
		L->SetVisibility(false);
		Parts.Add(L);
	}
	HazardLight = NewObject<UPointLightComponent>(this);
	HazardLight->SetupAttachment(Broken.Root);
	HazardLight->SetRelativeLocation(FVector(0.f, 0.f, 120.f));
	HazardLight->SetIntensityUnits(ELightUnits::Candelas);
	HazardLight->SetIntensity(0.f);
	HazardLight->SetLightColor(FLinearColor(1.f, 0.5f, 0.08f));
	HazardLight->SetAttenuationRadius(6000.f);
	HazardLight->SetCastShadows(false);
	HazardLight->SetVisibility(false);
	HazardLight->RegisterComponent();
	AddInstanceComponent(HazardLight);
}

void ASHTraffic::ShowBrokenDown(float Distance)
{
	if (!Road) return;
	Broken.bActive = true;
	Broken.Distance = Distance;
	// On your verge, facing your way, its inner side half a metre into your lane.
	const float Lat = ASHRoad::DriveSide * (ASHRoad::LaneWidth + 40.f);
	const FVector Here = Road->LocationAt(Distance, Lat);
	const FRotator Rot = (Road->LocationAt(Distance + 250.f, Lat) - Road->LocationAt(Distance - 250.f, Lat)).Rotation();
	Broken.Root->SetWorldLocationAndRotation(Here, FRotator(Rot.Pitch, Rot.Yaw, 0.f));
	Broken.Root->SetVisibility(true, true);
	Broken.Beam->SetVisibility(false);
	Broken.Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	UE_LOG(LogTemp, Log, TEXT("SmallHours traffic: a car broken down on the verge at %.0f m"), Distance / 100.f);
}

void ASHTraffic::PlaceBrokenDownAhead(float DistanceAhead)
{
	if (ASHCarPawn* Player = Cast<ASHCarPawn>(UGameplayStatics::GetPlayerPawn(this, 0)))
	{
		bBrokenForced = true;
		ShowBrokenDown(Player->GetRoadInfo().Distance + DistanceAhead);
	}
}

void ASHTraffic::UpdateBrokenDown(float Dt, float PlayerD)
{
	if (!Road || !Broken.Root) return;
	const bool bWant = bScheduled || bBrokenForced;
	if (!bWant)
	{
		if (Broken.bActive)
		{
			Broken.bActive = false;
			Broken.Root->SetVisibility(false, true);
			Broken.Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		return;
	}
	if (!bBrokenForced)
	{
		if (!Road->IsEndless())
		{
			if (!Broken.bActive)
			{
				// The straightest spot between 2.6 and 3.4 km, in the rain before the high forest.
				float BestD = Road->GetStartDistance() + 300000.f, BestK = 1e9f;
				for (float D = Road->GetStartDistance() + 260000.f; D < Road->GetStartDistance() + 340000.f; D += 1000.f)
				{
					const float K = FMath::Abs(Road->CurvatureAt(D - 4000.f)) + FMath::Abs(Road->CurvatureAt(D)) + FMath::Abs(Road->CurvatureAt(D + 2000.f));
					if (K < BestK) { BestK = K; BestD = D; }
				}
				ShowBrokenDown(BestD);
			}
		}
		else
		{
			if (NextBrokenZen < 0.f) NextBrokenZen = PlayerD + Rng.FRandRange(400000.f, 900000.f);
			if (!Broken.bActive && PlayerD > NextBrokenZen - 200000.f) ShowBrokenDown(NextBrokenZen);
			if (Broken.bActive && PlayerD > Broken.Distance + 30000.f)
			{
				Broken.bActive = false;
				Broken.Root->SetVisibility(false, true);
				Broken.Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				NextBrokenZen = PlayerD + Rng.FRandRange(600000.f, 1400000.f);
			}
		}
	}
	if (!Broken.bActive) return;
	// Hazards: about 85 flashes a minute, with a filament's soft rise and fall.
	HazardTime += Dt;
	const float Ph = FMath::Fmod(HazardTime, 0.7f) / 0.7f;
	const float Blink = Ph < 0.5f ? FMath::Sin(FMath::Min(Ph / 0.08f, 1.f) * HALF_PI) : FMath::Max(0.f, 1.f - (Ph - 0.5f) / 0.06f);
	HazardMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(8.f, 3.f, 0.2f) * (0.03f + Blink));
	// Its flicker on the trees shows from round the bend; right alongside, a lamp that close would
	// flood your cabin, so the light that stands in for its glow fades as you pass.
	HazardLight->SetIntensity(220.f * Blink * (0.15f + 0.85f * Smooth(500.f, 2500.f, FMath::Abs(PlayerD - Broken.Distance))));
}

void ASHTraffic::BuildCar(FCar& C, int32 Index)
{
	USceneComponent* Root = NewObject<USceneComponent>(this);
	Root->SetupAttachment(RootComponent);
	Root->SetMobility(EComponentMobility::Movable);
	Root->RegisterComponent();
	AddInstanceComponent(Root);
	C.Root = Root;
	Parts.Add(Root);

	// An old saloon like yours, in a dark colour: at night you see its lights, hardly the car.
	static const FLinearColor Paints[] = {FLinearColor(0.025f, 0.006f, 0.005f), FLinearColor(0.014f, 0.016f, 0.015f)};
	UMaterialInterface* Paint = SHAssets::Interior(this, Paints[Index % 2], 0.35f, 0.f, 0.4f, 0.02f);
	UMaterialInterface* Glass = SHAssets::Interior(this, FLinearColor(0.01f, 0.012f, 0.015f), 0.05f, 0.f, 1.f, 0.f);
	UMaterialInterface* Black = SHAssets::Interior(this, FLinearColor(0.01f, 0.01f, 0.011f), 0.7f);
	FSHMeshKit KPaint, KGlass, KBlack;
	KPaint.RoundedBox(FVector(0.f, 0.f, 60.f), FVector(225.f, 88.f, 30.f), 12.f);
	const TArray<FVector2D> House = {{96.f, 88.f}, {36.f, 140.f}, {-120.f, 140.f}, {-176.f, 90.f}};
	KGlass.Extrude(House, -73.f, 73.f);
	KPaint.RoundedBox(FVector(-42.f, 0.f, 141.5f), FVector(80.f, 74.f, 2.5f), 2.f);
	for (int32 W = 0; W < 4; ++W)
	{
		KBlack.Torus(FVector(W < 2 ? 135.f : -130.f, (W % 2 == 0) ? -78.f : 78.f, 31.f), FRotator(0.f, 90.f, 0.f), 22.f, 9.f, 24, 8);
	}
	KBlack.RoundedBox(FVector(229.f, 0.f, 40.f), FVector(8.f, 90.f, 9.f), 5.f);
	KBlack.RoundedBox(FVector(-229.f, 0.f, 42.f), FVector(8.f, 90.f, 9.f), 5.f);
	for (FSHMeshKit* K : {&KPaint, &KGlass, &KBlack})
	{
		if (UPrimitiveComponent* P = K->Make(this, Root, K == &KPaint ? Paint : K == &KGlass ? Glass : Black, true)) Parts.Add(P);
	}

	C.HeadMID = SHAssets::Lamp(this, FLinearColor(20.f, 19.f, 16.f));
	C.TailMID = SHAssets::Lamp(this, FLinearColor(6.f, 0.15f, 0.05f));
	Parts.Add(C.HeadMID);
	Parts.Add(C.TailMID);
	for (float Y : {-62.f, 62.f})
	{
		UStaticMeshComponent* H = SHAssets::AddShape(this, Root, SHAssets::Cube(), C.HeadMID, FVector(229.f, Y, 68.f), FVector(3.f, 26.f, 13.f));
		UStaticMeshComponent* T = SHAssets::AddShape(this, Root, SHAssets::Cube(), C.TailMID, FVector(-232.f, Y, 74.f), FVector(3.f, 26.f, 10.f));
		H->SetCastShadow(false);
		T->SetCastShadow(false);
		Parts.Add(H);
		Parts.Add(T);
	}

	USpotLightComponent* Beam = NewObject<USpotLightComponent>(this);
	Beam->SetupAttachment(Root);
	Beam->SetRelativeLocation(FVector(232.f, 0.f, 68.f));
	Beam->SetRelativeRotation(FRotator(-2.5f, 0.f, 0.f));
	Beam->SetIntensityUnits(ELightUnits::Candelas);
	Beam->SetIntensity(HeadBase * 2.f);
	Beam->SetLightColor(FLinearColor(1.f, 0.93f, 0.8f));
	Beam->SetInnerConeAngle(10.f);
	Beam->SetOuterConeAngle(32.f);
	Beam->SetAttenuationRadius(12000.f);
	Beam->SetCastShadows(false);
	Beam->RegisterComponent();
	AddInstanceComponent(Beam);
	C.Beam = Beam;
	Parts.Add(Beam);

	// Solid to the crash predictor, the near-miss check and the car's own collisions.
	UBoxComponent* Box = NewObject<UBoxComponent>(this);
	Box->SetupAttachment(Root);
	Box->SetBoxExtent(FVector(225.f, 88.f, 70.f));
	Box->SetRelativeLocation(FVector(0.f, 0.f, 72.f));
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionObjectType(ECC_WorldDynamic);
	Box->SetCollisionResponseToAllChannels(ECR_Block);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Box->RegisterComponent();
	AddInstanceComponent(Box);
	C.Box = Box;
	Parts.Add(Box);

	Root->SetVisibility(false, true);
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ASHTraffic::ResetTraffic()
{
	for (FCar& C : Cars)
	{
		C.bActive = false;
		if (C.Root) C.Root->SetVisibility(false, true);
		if (C.Box) C.Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	HornTime = 0.f;
	Glare = PassLevel = 0.f;
	bNeedsSchedule = true;
	if (Road && Road->IsEndless() && Broken.Root && !bBrokenForced)
	{
		// Zen: a reset can move you anywhere; the next breakdown is somewhere ahead again.
		Broken.bActive = false;
		Broken.Root->SetVisibility(false, true);
		Broken.Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		NextBrokenZen = -1.f;
	}
}

void ASHTraffic::Spawn(float Distance)
{
	if (!Road || Distance <= 1000.f || (!Road->IsEndless() && Distance >= Road->GetRoadLength() - 1000.f)) return;
	for (FCar& C : Cars)
	{
		if (C.bActive) continue;
		C.bActive = true;
		C.Distance = Distance;
		C.Speed = FMath::Min(Road->AdvisorySpeedKmh(FMath::Max(0.f, Distance - 15000.f), 15000.f), 80.f) / 3.6f * 100.f * 0.9f;
		C.Lateral = -ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f;
		C.FlashTime = -1.f;
		C.bFlashed = false;
		C.LastDist = -1.f;
		C.Root->SetVisibility(true, true);
		C.Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		PlaceCar(C);
		++SpawnCount;
		UE_LOG(LogTemp, Log, TEXT("SmallHours traffic: a car comes the other way from %.0f m"), Distance / 100.f);
		return;
	}
}

void ASHTraffic::SpawnAhead(float DistanceAhead)
{
	if (ASHCarPawn* Player = Cast<ASHCarPawn>(UGameplayStatics::GetPlayerPawn(this, 0)))
	{
		Spawn(Player->GetRoadInfo().Distance + DistanceAhead);
	}
}

void ASHTraffic::PlaceCar(FCar& C)
{
	const FVector Here = Road->LocationAt(C.Distance, C.Lateral);
	const FVector Ahead = Road->LocationAt(C.Distance - 250.f, C.Lateral);
	const FVector Behind = Road->LocationAt(C.Distance + 250.f, C.Lateral);
	const FRotator Rot = (Ahead - Behind).Rotation();
	C.Root->SetWorldLocationAndRotation(Here, FRotator(Rot.Pitch, Rot.Yaw, 0.f));
}

void ASHTraffic::UpdateTraffic(float Dt, ASHCarPawn* Player, bool bFrozen)
{
	if (!Road || !Player || Cars.Num() == 0) return;
	const FSHRoadQuery& Info = Player->GetRoadInfo();
	const float PlayerD = Info.Distance;
	if (bNeedsSchedule)
	{
		// The stage's cars still to come from here; Zen's first one a little way off.
		// (from where the car really is: after a reset its cached road info is a frame old)
		bNeedsSchedule = false;
		NextScheduled = 0;
		const float FreshD = Road->Query(Player->GetActorLocation(), Info.SampleIndex).Distance;
		const float Km = (FreshD - Road->GetStartDistance()) / 100000.f;
		while (NextScheduled < int32(UE_ARRAY_COUNT(StageCarsKm)) && StageCarsKm[NextScheduled] <= Km) ++NextScheduled;
		NextZenSpawn = FreshD + Rng.FRandRange(150000.f, 300000.f);
	}

	UpdateBrokenDown(bFrozen ? 0.f : Dt, PlayerD);

	// --- send cars
	if (!bFrozen && bScheduled)
	{
		if (!Road->IsEndless())
		{
			const float Km = (PlayerD - Road->GetStartDistance()) / 100000.f;
			if (NextScheduled < int32(UE_ARRAY_COUNT(StageCarsKm)) && Km >= StageCarsKm[NextScheduled])
			{
				++NextScheduled;
				Spawn(PlayerD + AheadCm);
			}
		}
		else if (PlayerD > NextZenSpawn)
		{
			NextZenSpawn = PlayerD + Rng.FRandRange(250000.f, 500000.f);
			Spawn(PlayerD + AheadCm);
		}
	}

	APlayerCameraManager* Cam = UGameplayStatics::GetPlayerCameraManager(this, 0);
	const FVector Eye = Cam ? Cam->GetCameraLocation() : Player->GetActorLocation() + FVector(0.f, 0.f, 120.f);
	const FVector Look = Cam ? Cam->GetCameraRotation().Vector() : Player->GetActorForwardVector();
	const bool bPlayerHigh = Player->IsHighBeam();
	float BestGlare = 0.f, BestLevel = 0.f, Pitch = 1.f;
	HornTime = FMath::Max(0.f, HornTime - Dt);

	for (FCar& C : Cars)
	{
		if (!C.bActive) continue;
		const float Gap = C.Distance - PlayerD;   // > 0: you are ahead of it, coming its way
		if (!bFrozen)
		{
			// You in its lane, coming at it: brake hard, horn, pull over to the verge.
			const bool bAhead = Gap > 0.f && Gap < 9000.f && !Info.bInRestStop;
			const bool bThreat = bAhead && Info.Lateral * ASHRoad::DriveSide < 0.f;       // over the line
			const bool bClose = bAhead && Info.Lateral * ASHRoad::DriveSide < 60.f;       // hugging it
			float Target = FMath::Min(Road->AdvisorySpeedKmh(FMath::Max(0.f, C.Distance - 15000.f), 15000.f), 80.f) / 3.6f * 100.f * 0.9f;
			float LateralTarget = -ASHRoad::DriveSide * ASHRoad::LaneWidth * 0.5f;
			if (bClose && !bThreat)
			{
				Target *= 0.6f;
				LateralTarget -= ASHRoad::DriveSide * 50.f;
			}
			if (bThreat)
			{
				Target = 0.f;
				LateralTarget = -ASHRoad::DriveSide * (ASHRoad::LaneWidth * 0.5f + 110.f);
				if (HornTime <= 0.f) HornTime = 2.4f;   // 1.6 s blasts, 0.8 s apart
				if (C.FlashTime < 0.f) C.FlashTime = 0.f;
			}
			const float Accel = Target > C.Speed ? 250.f : (bThreat ? 800.f : 350.f);
			C.Speed = FMath::FInterpConstantTo(C.Speed, Target, Dt, Accel);
			C.Lateral = FMath::FInterpConstantTo(C.Lateral, LateralTarget, Dt, 150.f);
			C.Distance -= C.Speed * Dt;
			if (C.Distance < 500.f || Gap < -30000.f)
			{
				C.bActive = false;
				C.Root->SetVisibility(false, true);
				C.Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				continue;
			}
			PlaceCar(C);
		}

		// Main beam up as it comes towards you? It flashes its own at you, twice.
		const FVector Head = C.Root->GetComponentTransform().TransformPosition(FVector(232.f, 0.f, 68.f));
		const FVector ToHead = Head - Eye;
		const float Dist = ToHead.Size();
		const FVector Dir = ToHead / FMath::Max(Dist, 1.f);
		const float Facing = FVector::DotProduct(C.Root->GetForwardVector(), -Dir);
		if (bPlayerHigh && !C.bFlashed && C.FlashTime < 0.f && Dist < 30000.f && Facing > 0.9f)
		{
			C.FlashTime = 0.f;
			C.bFlashed = true;
		}
		float Flash = 0.f;
		if (C.FlashTime >= 0.f)
		{
			C.FlashTime += Dt;
			const float T = C.FlashTime;
			Flash = (T < 0.3f || (T > 0.55f && T < 0.85f)) ? 1.f : 0.f;
			if (T > 1.2f) C.FlashTime = -1.f;
		}
		// A dipped beam is cut off below your eyes and aimed at its own verge: it never floods your
		// cabin as it passes, so fade it out at close range.
		C.Beam->SetIntensity(HeadBase * 1.6f * (1.f + 0.8f * Flash) * Smooth(500.f, 2500.f, Dist));
		C.Beam->SetRelativeRotation(FRotator(Flash > 0.f ? -0.5f : -2.5f, Flash > 0.f ? 0.f : 3.f * ASHRoad::DriveSide, 0.f));
		// Headlamps are bright straight on, much less from the side.
		const float Toward = Smooth(0.2f, 0.95f, Facing);
		C.HeadMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(20.f, 19.f, 16.f) * (0.08f + Toward * (1.f + 1.5f * Flash)));
		C.TailMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(6.f, 0.15f, 0.05f) * (C.Speed < 300.f ? 2.f : 1.f));

		// Dazzle: the lamps near the middle of your view, pointing at you, nothing in between.
		if (Facing > 0.8f && Dist < 30000.f)
		{
			const float Angle = Smooth(FMath::Cos(FMath::DegreesToRadians(35.f)), FMath::Cos(FMath::DegreesToRadians(3.f)), FVector::DotProduct(Look, Dir));
			float G = Smooth(0.8f, 0.98f, Facing) * Angle * Smooth(22000.f, 4000.f, Dist) * (1.f + 0.8f * Flash);
			// The forest and the rock hide it unless the sight line stays over the road's clearing
			// (foliage is no use to a trace: it has no collision).
			for (int32 K = 1; K < 8 && G > 0.01f; ++K)
			{
				const FSHRoadQuery Q = Road->Query(FMath::Lerp(Eye, Head, K / 8.f), Info.SampleIndex);
				if (FMath::Abs(Q.Lateral) > ASHRoad::LaneWidth + 250.f) G = 0.f;
			}
			if (G > 0.01f)
			{
				FCollisionQueryParams Params(SCENE_QUERY_STAT(SHTrafficGlare), false, Player);
				Params.AddIgnoredActor(this);
				if (GetWorld()->LineTraceTestByChannel(Eye, Head, ECC_Visibility, Params)) G = 0.f;
			}
			BestGlare = FMath::Max(BestGlare, G);
		}

		// Sound: how close, and the Doppler shift as it closes and passes.
		const float Level = FMath::Clamp(1200.f / FMath::Max(Dist, 1.f), 0.f, 1.f);
		if (Level > BestLevel)
		{
			BestLevel = Level;
			if (C.LastDist > 0.f && Dt > 0.f)
			{
				const float Radial = (Dist - C.LastDist) / Dt / 100.f;   // m/s, < 0 closing
				Pitch = FMath::Clamp(343.f / (343.f + Radial), 0.8f, 1.25f);
			}
		}
		C.LastDist = Dist;
	}
	Glare = BestGlare;
	PassLevel = BestLevel;
	PassPitch = FMath::FInterpTo(PassPitch, Pitch, Dt, 6.f);
}
