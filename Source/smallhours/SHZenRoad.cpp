#include "SHZenRoad.h"
#include "SHAssets.h"
#include "SHRoadMath.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "ProceduralMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Async/ParallelFor.h"

using namespace SHRoadMath;

namespace
{
	// ------------------------------------------------------------------------------------------
	// The lie of the land, as functions of world position (metres). The road heads east (+X) along
	// a band that wanders slowly north and south; the mountain rises on the left (north, -Y), the
	// valley falls away on the right.

	double SpineY(double X) { return 2600.0 * FMath::Sin(X / 23000.0 + 0.7) + 1100.0 * FMath::Sin(X / 8700.0 + 2.1); }
	double SpineSlope(double X) { return 2600.0 / 23000.0 * FMath::Cos(X / 23000.0 + 0.7) + 1100.0 / 8700.0 * FMath::Cos(X / 8700.0 + 2.1); }
	float SpinePsi(double X) { return float(FMath::Atan(SpineSlope(X))); }
	/** Signed distance from the middle of the band (m, + = right/valley side). */
	float BandLateral(double X, double Y) { return float((Y - SpineY(X)) * FMath::Cos(SpinePsi(X))); }

	/** Altitude of the band (m): long climbs and descents. */
	float BandZ(double X) { return 520.f + 280.f * FMath::PerlinNoise1D(float(X / 9000.0)) + 110.f * FMath::PerlinNoise1D(float(X / 3100.0 + 17.3)); }

	/** Which landscape the band runs through here: cliff ledges, wooded mountainside, or forest. */
	void SectionWeights(double X, float& Cliff, float& Shelf)
	{
		const float T = FMath::PerlinNoise1D(float(X / 1900.0 + 3.7)) + 0.25f * FMath::PerlinNoise1D(float(X / 610.0 + 9.1));
		Cliff = SmoothStep01((T - 0.08f) / 0.22f);
		Shelf = FMath::Max(0.f, SmoothStep01((T + 0.2f) / 0.2f) - Cliff);
	}

	/** How steeply the mountainside rises to the left (rise per metre). */
	float SideSlope(double X)
	{
		float C, S;
		SectionWeights(X, C, S);
		return 0.15f + 0.32f * C + 0.18f * S;
	}

	/** The valley floor (cm). */
	float FloorZ(double Xc, double Yc)
	{
		const double X = Xc / 100.0, Y = Yc / 100.0;
		float C, S;
		SectionWeights(X, C, S);
		return (BandZ(X) - 300.f - 80.f * C + 10.f * Fbm(FVector2D(X, Y) / 800.0)) * 100.f;
	}

	/** The big landforms (cm): the mountainside, the massif above it, the valley floor and the far range.
	 *  LOff is the road's offset from the middle of the band here (m). */
	float ZenFarZ(double Xc, double Yc, float LOff)
	{
		const double X = Xc / 100.0, Y = Yc / 100.0;
		const FVector2D P(X, Y);
		const float LRaw = BandLateral(X, Y);
		// Near the road the slope is measured from the road's line; kilometres away, from the band.
		const float L = LRaw - LOff * (1.f - SmoothStep01((FMath::Abs(LRaw - LOff) - 800.f) / 2200.f));
		// The mountainside rises to the left, levelling off a couple of kilometres up into ridges.
		const float LC = L < 0.f ? -2200.f * (1.f - FMath::Exp(L / 2200.f)) : L;
		float H = BandZ(X) - SideSlope(X) * LC;
		H += 14.f * Fbm(P / 420.0) + 4.f * Fbm(P / 90.0);
		if (L < -500.f) H += SmoothStep01((-L - 500.f) / 2200.f) * (380.f + 560.f * Ridged(P / 1900.0 + FVector2D(7.0, 3.0)));
		const float Floor = FloorZ(Xc, Yc) / 100.f;
		H = SoftMax(H, Floor, 30.f);
		if (L > 3500.f)
		{
			H = SoftMax(H, Floor + SmoothStep01((L - 3500.f) / 5000.f) * (450.f + 650.f * Ridged(P / 2300.0 + FVector2D(-4.0, 9.0))), 60.f);
		}
		return H * 100.f;
	}

	// ------------------------------------------------------------------------------------------
	// Streaming

	constexpr int32 HeadSamples = 1500;     // keep the road generated 6 km ahead of the car
	constexpr int32 FinalizeLag = 300;      // a sample is final once the road is 1.2 km past it
	constexpr int32 KeepBehind = 3500;      // forget the road 14 km behind
	constexpr int32 ChunkSamples = 64;      // 256 m of road per chunk
	constexpr double ChunkRadius = 210000.0;
	constexpr double ChunkDrop = 270000.0;
	constexpr double ForestCell = 51200.0;
	constexpr double ForestRadius = 190000.0;
	constexpr double ForestDrop = 250000.0;
	constexpr int32 TileCells = 64;
	constexpr double TileBase = 25600.0;    // cm
	constexpr float NearReach = 17000.f;    // the road shapes the ground at most this far out (cm)

	double TileSizeAt(int32 Level) { return TileBase * double(1 << Level); }

	double DistToRect(const FVector2D& P, const FBox2D& R)
	{
		const double DX = FMath::Max3(R.Min.X - P.X, 0.0, P.X - R.Max.X);
		const double DY = FMath::Max3(R.Min.Y - P.Y, 0.0, P.Y - R.Max.Y);
		return FMath::Sqrt(DX * DX + DY * DY);
	}

	void AddBend(TArray<TTuple<float, float, float>>& Out, float AngleDeg, float Radius, float Straight)
	{
		if (AngleDeg != 0.f)
		{
			const float Th = FMath::DegreesToRadians(FMath::Abs(AngleDeg));
			const float K = FMath::Sign(AngleDeg) / Radius;
			const float Lt = FMath::Min(40.f, 0.4f * Th * Radius);
			const float Lc = FMath::Max(Th * Radius - Lt, 1.f);
			Out.Add(MakeTuple(Lt, 0.f, K));
			Out.Add(MakeTuple(Lc, K, K));
			Out.Add(MakeTuple(Lt, K, 0.f));
		}
		if (Straight > 0.f) Out.Add(MakeTuple(Straight, 0.f, 0.f));
	}
}

ASHZenRoad::ASHZenRoad()
{
	PrimaryActorTick.bCanEverTick = true;
	Rng.Initialize(20261224);
}

// ---------------------------------------------------------------------------------------------
// Build and stream

void ASHZenRoad::LoadAssets()
{
	GroundMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Ground.M_SH_Ground"));
	if (!GroundMat) GroundMat = SHAssets::Lit(this, FLinearColor(0.022f, 0.032f, 0.016f));
	SHAssets::KeepTexturesResident(GroundMat);
	AsphaltMat = SHAssets::Surface(this, FLinearColor(0.030f, 0.030f, 0.032f));
	MarksMat = SHAssets::Lit(this, FLinearColor(0.80f, 0.80f, 0.74f));
	ShoulderMat = SHAssets::Surface(this, FLinearColor(0.085f, 0.075f, 0.065f));
	PostMat = SHAssets::Lit(this, FLinearColor(0.55f, 0.55f, 0.52f));
	RedMat = SHAssets::Lit(this, FLinearColor(1.f, 0.05f, 0.02f));
	WhiteMat = SHAssets::Lit(this, FLinearColor(1.f, 0.95f, 0.85f));
	ChevronMat = SHAssets::Lit(this, FLinearColor(0.75f, 0.75f, 0.70f));
	RailMat = SHAssets::Lit(this, FLinearColor(0.30f, 0.31f, 0.32f));
	RailPostMat = SHAssets::Lit(this, FLinearColor(0.22f, 0.22f, 0.23f));
	HiddenMat = SHAssets::Lit(this, FLinearColor::Black);
	TrunkMat = SHAssets::Lit(this, FLinearColor(0.045f, 0.033f, 0.022f));
	CrownMat = SHAssets::Lit(this, FLinearColor(0.012f, 0.030f, 0.016f));
	auto LoadVeg = [](const TCHAR* Name) { return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Game/Environment/Vegetation/%s.%s"), Name, Name)); };
	ConiferMesh = LoadVeg(TEXT("SM_PVE_Conifer"));
	BroadleafMesh = LoadVeg(TEXT("SM_PVE_Deciduous"));
	ShrubMesh = LoadVeg(TEXT("SM_PVE_Shrub"));
	PlantMesh = LoadVeg(TEXT("SM_PVE_Plant"));
	BoulderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/PCG/SampleContent/SimpleForest/Meshes/PCG_Boulder_02.PCG_Boulder_02"));
	float CullM = 0.f;
	TreeCullCm = GTreeCullCm;
	if (FParse::Value(FCommandLine::Get(), TEXT("shtreecull="), CullM)) TreeCullCm = CullM * 100.f;
	bNearTreeOverride = FParse::Value(FCommandLine::Get(), TEXT("shneartrees="), NearTreeKeep);
}

float ASHZenRoad::GTreeDensity = 1.f;
float ASHZenRoad::GTreeCullCm = 0.f;

void ASHZenRoad::SetupTreeISM(UInstancedStaticMeshComponent* C) const
{
	if (!C) return;
	C->SetWorldPositionOffsetDisableDistance(4000);
	C->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;
	if (TreeCullCm > 0.f) C->SetCullDistances(int32(TreeCullCm * 0.85f), int32(TreeCullCm));
}

void ASHZenRoad::Build()
{
	const double T0 = FPlatformTime::Seconds();
	LoadAssets();

	// The road starts at the origin, heading along the band, on a short straight.
	Gen.X = 0.0;
	Gen.Y = SpineY(0.0);
	Gen.Psi = SpinePsi(0.0);
	FSample First;
	First.P = FVector(Gen.X * 100.0, Gen.Y * 100.0, 0.0);
	First.T = FVector2D(FMath::Cos(Gen.Psi), FMath::Sin(Gen.Psi));
	AddSample(First);
	{
		TArray<FSeg> Segs = {{160.f, 0.f, 0.f}};
		TArray<FSample> New;
		FGen Out;
		Simulate(Gen, Segs, Out, New, false);
		for (const FSample& S : New) AddSample(S);
		Gen = Out;
	}
	while (Base + Samples.Num() < HeadSamples) GenerateElement();
	FinalizeSamples();
	Focus = Samples[0].P;   // the car starts here
	UpdateStreaming(0.0, true);
	UE_LOG(LogTemp, Log, TEXT("SmallHours zen: built in %.2fs  %s"), FPlatformTime::Seconds() - T0, *GetStats());
}

void ASHZenRoad::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const double T0 = FPlatformTime::Seconds();
	const FVector OldFocus = Focus;
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		if (APawn* P = PC->GetPawn()) Focus = P->GetActorLocation();
	}
	FocusIndex = Query(Focus, FocusIndex).SampleIndex;
	// After a jump (back on the road, the self-test), build the surroundings at once, like a loading pause.
	const bool bJump = FVector::Dist2D(OldFocus, Focus) > 30000.0;
	if (bJump) NextStreamCheck = 0.0;

	GrowRoad();
	if (bJump)
	{
		UpdateStreaming(0.0, true);
	}
	else
	{
		UpdateStreaming(0.004, false);
		MaxFrameMs = FMath::Max(MaxFrameMs, (FPlatformTime::Seconds() - T0) * 1000.0);
	}
}

void ASHZenRoad::GrowRoad()
{
	// Lay more road ahead (a few bends per frame at most), finalize it, forget it far behind.
	for (int32 K = 0; K < 3 && Base + Samples.Num() < FocusIndex + HeadSamples; ++K) GenerateElement();
	FinalizeSamples();
	TrimBehind();
}

double ASHZenRoad::FrontX() const
{
	return Finalized > Base ? At(Finalized - 1).P.X : -1e18;
}

FString ASHZenRoad::GetStats() const
{
	int32 Instances = 0;
	auto Count = [&Instances](const FChunk& C)
	{
		for (const TObjectPtr<UPrimitiveComponent>& P : C.Parts)
		{
			if (const UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(P.Get())) Instances += I->GetInstanceCount();
		}
	};
	for (const auto& It : Chunks) Count(It.Value);
	for (const auto& It : Forest) Count(It.Value);
	return FString::Printf(TEXT("road %.1f km generated (%d samples kept, %d final), focus %.2f km, %d chunks, %d forest cells, %d tiles, %d instances; built %d tiles (%.1f ms avg), %d chunks (%.1f ms avg), worst frame %.1f ms"),
		GetRoadLength() / 100000.f, Samples.Num(), Finalized, FocusIndex * ZenStep / 100000.f, Chunks.Num(), Forest.Num(), Tiles.Num(), Instances,
		TilesBuilt, TilesBuilt ? TileMs / TilesBuilt : 0.0, ChunksBuilt, ChunksBuilt ? ChunkMs / ChunksBuilt : 0.0, MaxFrameMs);
}

// ---------------------------------------------------------------------------------------------
// Centreline

void ASHZenRoad::AddSample(const FSample& In)
{
	const int32 G = Base + Samples.Num();
	FSample S = In;
	const double XM = S.P.X / 100.0, YM = S.P.Y / 100.0;
	SectionWeights(XM, S.Cliff, S.Shelf);
	const float SM = G * ZenStep / 100.f;
	S.WallH = FMath::Clamp(16.f + 12.f * FMath::Sin(SM / 97.f + 0.3f) + 6.f * FMath::Sin(SM / 41.f + 2.f), 6.f, 36.f);
	S.DropH = FMath::Clamp(40.f + 22.f * FMath::Sin(SM / 131.f + 1.1f) + 10.f * FMath::Sin(SM / 53.f), 15.f, 75.f);
	// The road keeps to a contour on the mountainside: its height is the band's altitude here.
	S.ZRaw = BandZ(XM) * 100.f;
	S.P.Z = S.ZRaw;
	Samples.Add(S);
	FVector2D& Bin = LatBins.FindOrAdd(FMath::FloorToInt(XM / 100.0));
	Bin += FVector2D(BandLateral(XM, YM), 1.0);
	Hash.FindOrAdd(HashCell(S.P.X, S.P.Y)).Add(G);
}

bool ASHZenRoad::Simulate(const FGen& In, const TArray<FSeg>& Segs, FGen& Out, TArray<FSample>& OutSamples, bool bCheck) const
{
	Out = In;
	OutSamples.Reset();
	const int32 Head = Base + Samples.Num();
	const int32 OldLimit = Head - 45;   // the last 180 m may be close: that is where we join on
	for (const FSeg& Sg : Segs)
	{
		const int32 Steps = FMath::Max(1, FMath::RoundToInt(Sg.Len));
		for (int32 M = 0; M < Steps; ++M)
		{
			const float K = FMath::Lerp(Sg.K0, Sg.K1, (M + 0.5f) / Steps);
			Out.Psi += K;
			Out.X += FMath::Cos(Out.Psi);
			Out.Y += FMath::Sin(Out.Psi);
			if (++Out.Sub < 4) continue;
			Out.Sub = 0;
			FSample S;
			S.P = FVector(Out.X * 100.0, Out.Y * 100.0, 0.0);
			S.T = FVector2D(FMath::Cos(Out.Psi), FMath::Sin(Out.Psi));
			S.K = K;
			OutSamples.Add(S);
			if (!bCheck) continue;
			// Stay within the band, heading broadly east.
			if (FMath::Abs(BandLateral(Out.X, Out.Y)) > 560.f) return false;
			if (FMath::Abs(FMath::FindDeltaAngleRadians(SpinePsi(Out.X), float(Out.Psi))) > FMath::DegreesToRadians(115.f)) return false;
			// Never closer than 50 m to road already laid.
			const FIntPoint C = HashCell(S.P.X, S.P.Y);
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const TArray<int32>* List = Hash.Find(FIntPoint(C.X + DX, C.Y + DY));
					if (!List) continue;
					for (int32 G : *List)
					{
						if (G >= OldLimit || !Has(G)) continue;
						if (FVector2D::DistSquared(FVector2D(S.P), FVector2D(At(G).P)) < FMath::Square(5000.0)) return false;
					}
				}
			}
		}
	}
	return true;
}

void ASHZenRoad::GenerateElement()
{
	float CliffW, ShelfW;
	SectionWeights(Gen.X, CliffW, ShelfW);
	const float L = BandLateral(Gen.X, Gen.Y);
	const float Dev = FMath::FindDeltaAngleRadians(SpinePsi(Gen.X), float(Gen.Psi));
	// Lean back towards the middle of the band.
	const float DevWant = FMath::Clamp(-L / 420.f, -0.55f, 0.55f);
	const float Need = DevWant - Dev;   // + = should turn right

	TArray<TTuple<float, float, float>> Parts;
	TArray<FSeg> Segs;
	TArray<FSample> New;
	FGen Out;
	for (int32 Attempt = 0; Attempt < 12; ++Attempt)
	{
		Parts.Reset();
		const bool bLast = Attempt == 11;
		float Sign;
		if (FMath::Abs(Need) > 0.12f && Rng.FRand() < 0.85f) Sign = FMath::Sign(Need);
		else Sign = Rng.FRand() < 0.68f ? -Gen.LastSign : Gen.LastSign;   // winding roads mostly alternate
		if (bLast) Sign = FMath::Sign(Need) != 0.f ? FMath::Sign(Need) : 1.f;

		// A single bend, with its angle kept so the road never turns too far from the band's heading.
		auto Single = [&](float AMin, float AMax, float RMin, float RMax, float Straight)
		{
			// Keep within 80 deg of the band's heading after the bend.
			const float DevDeg = FMath::RadiansToDegrees(Dev);
			float Allowed = 80.f - Sign * DevDeg;
			if (Allowed < 20.f) { Sign = -Sign; Allowed = 80.f - Sign * DevDeg; }
			const float A = FMath::Clamp(Rng.FRandRange(AMin, AMax), 12.f, FMath::Max(12.f, Allowed));
			const float R = FMath::Lerp(RMin, RMax, FMath::Pow(Rng.FRand(), 1.3f));
			AddBend(Parts, Sign * A, R, Straight);
		};
		if (bLast)
		{
			AddBend(Parts, Sign * 18.f, 220.f, 10.f);
		}
		else if (CliffW > 0.5f)
		{
			if (FMath::Abs(Dev) < 0.35f && Rng.FRand() < 0.7f)
			{
				// Into a ravine (left, sharp right round its head, left) or round a spur (the other way).
				const float S = Rng.FRand() < 0.5f ? -1.f : 1.f;
				float A1 = Rng.FRandRange(50.f, 85.f), A3 = Rng.FRandRange(50.f, 85.f);
				const float A2 = FMath::Min(A1 + A3, 172.f);
				const float Excess = A1 + A3 - A2;
				A1 -= Excess * 0.5f; A3 -= Excess * 0.5f;
				AddBend(Parts, S * A1, Rng.FRandRange(50.f, 70.f), Rng.FRandRange(10.f, 25.f));
				AddBend(Parts, -S * A2, Rng.FRandRange(32.f, 45.f), Rng.FRandRange(10.f, 25.f));
				AddBend(Parts, S * A3, Rng.FRandRange(50.f, 70.f), Rng.FRandRange(12.f, 30.f));
				Sign = S;
			}
			else
			{
				Single(40.f, 100.f, 45.f, 90.f, Rng.FRandRange(10.f, 25.f));
			}
		}
		else if (ShelfW > 0.5f)
		{
			Single(20.f, 65.f, 100.f, 400.f, Rng.FRandRange(0.f, 60.f));
		}
		else
		{
			const float U = Rng.FRand();
			Single(25.f, 95.f, 70.f, 250.f, U < 0.6f ? 0.f : (U < 0.9f ? Rng.FRandRange(10.f, 40.f) : Rng.FRandRange(40.f, 80.f)));
		}
		Segs.Reset();
		for (const auto& P : Parts) Segs.Add({P.Get<0>(), P.Get<1>(), P.Get<2>()});
		if (Simulate(Gen, Segs, Out, New, !bLast))
		{
			Gen = Out;
			Gen.LastSign = Sign;
			for (const FSample& S : New) AddSample(S);
			++Elements;
			return;
		}
	}
}

void ASHZenRoad::FinalizeSamples()
{
	const int32 Head = Base + Samples.Num();
	while (Finalized + FinalizeLag <= Head)
	{
		const int32 G = Finalized;
		FSample& S = Samples[G - Base];
		// Height: the raw mountainside height smoothed over +-100 m (so the road doesn't follow every
		// excursion into a ravine), then held to an 8.5% grade.
		double Sum = 0.0, W = 0.0;
		for (int32 K = -50; K <= 50; ++K)
		{
			if (!Has(G + K)) continue;
			const double Wk = 51.0 - FMath::Abs(K);
			Sum += At(G + K).ZRaw * Wk;
			W += Wk;
		}
		float Z = float(Sum / FMath::Max(W, 1.0));
		if (Has(G - 1) && G > 0)
		{
			const float Prev = At(G - 1).P.Z;
			Z = FMath::Clamp(Z, Prev - 0.085f * ZenStep, Prev + 0.085f * ZenStep);
		}
		S.P.Z = Z;
		ComputeExtents(G);
		++Finalized;
	}
}

void ASHZenRoad::ComputeExtents(int32 G)
{
	{
		FSample& S = Samples[G - Base];
		// How far out the road shapes the ground on each side: never more than halfway to another leg
		// of the road (the inside of a hairpin, the next leg of a ravine), nor past a bend's centre.
		float ExtL = 15000.f, ExtR = 15000.f;
		const FVector2D P(S.P), T = S.T, R = S.R();
		const FIntPoint C = HashCell(S.P.X, S.P.Y);
		for (int32 DY = -5; DY <= 5; ++DY)
		{
			for (int32 DX = -5; DX <= 5; ++DX)
			{
				const TArray<int32>* List = Hash.Find(FIntPoint(C.X + DX, C.Y + DY));
				if (!List) continue;
				for (int32 J : *List)
				{
					if (FMath::Abs(J - G) <= 3 || !Has(J)) continue;
					const FVector2D D = FVector2D(At(J).P) - P;
					const double Dist = D.Size();
					if (Dist > 32000.0 || FMath::Abs(FVector2D::DotProduct(D, T)) > 0.7 * Dist) continue;
					const float Lat = float(FVector2D::DotProduct(D, R));
					if (Lat > 0.f) ExtR = FMath::Min(ExtR, 0.5f * Lat);
					else ExtL = FMath::Min(ExtL, -0.5f * Lat);
				}
			}
		}
		if (FMath::Abs(S.K) > 1e-4f)
		{
			const float Inside = 80.f / FMath::Abs(S.K);   // 0.8 R, cm
			if (S.K > 0.f) ExtR = FMath::Min(ExtR, Inside); else ExtL = FMath::Min(ExtL, Inside);
		}
		S.ExtL = FMath::Max(ExtL, 1000.f);
		S.ExtR = FMath::Max(ExtR, 1000.f);
	}
}

void ASHZenRoad::TrimBehind()
{
	const int32 Drop = FocusIndex - KeepBehind - Base;
	if (Drop < 500) return;
	for (int32 K = 0; K < Drop; ++K)
	{
		const FSample& S = Samples[K];
		const FIntPoint C = HashCell(S.P.X, S.P.Y);
		if (TArray<int32>* List = Hash.Find(C))
		{
			List->Remove(Base + K);
			if (List->Num() == 0) Hash.Remove(C);
		}
	}
	Samples.RemoveAt(0, Drop);
	Base += Drop;
}

// ---------------------------------------------------------------------------------------------
// Terrain height

void ASHZenRoad::MakeNearGrid(const FBox2D& Rect, float Margin, FNearGrid& Out) const
{
	Out.Origin = Rect.Min - FVector2D(Margin);
	const FVector2D Size = Rect.GetSize() + FVector2D(2.f * Margin);
	Out.NX = FMath::Max(1, FMath::CeilToInt(Size.X / Out.Cell));
	Out.NY = FMath::Max(1, FMath::CeilToInt(Size.Y / Out.Cell));
	Out.Cells.Reset();
	Out.Cells.SetNum(Out.NX * Out.NY);
	const FIntPoint C0 = HashCell(Out.Origin.X, Out.Origin.Y);
	const FIntPoint C1 = HashCell(Out.Origin.X + Size.X, Out.Origin.Y + Size.Y);
	for (int32 CY = C0.Y; CY <= C1.Y; ++CY)
	{
		for (int32 CX = C0.X; CX <= C1.X; ++CX)
		{
			const TArray<int32>* List = Hash.Find(FIntPoint(CX, CY));
			if (!List) continue;
			for (int32 G : *List)
			{
				if (G >= Finalized || !Has(G)) continue;
				const FVector& P = At(G).P;
				const int32 IX = FMath::FloorToInt((P.X - Out.Origin.X) / Out.Cell), IY = FMath::FloorToInt((P.Y - Out.Origin.Y) / Out.Cell);
				if (IX < 0 || IY < 0 || IX >= Out.NX || IY >= Out.NY) continue;
				Out.Cells[IY * Out.NX + IX].Add(G);
			}
		}
	}
}

bool ASHZenRoad::Nearest(const FNearGrid& G, double X, double Y, int32& OutIdx, float& OutLat, float& OutDist, float& OutRoadZ) const
{
	const int32 CX = FMath::FloorToInt((X - G.Origin.X) / G.Cell), CY = FMath::FloorToInt((Y - G.Origin.Y) / G.Cell);
	const int32 MaxRing = FMath::CeilToInt(NearReach / G.Cell) + 1;
	double Best = FMath::Square(double(NearReach) + 500.0);
	int32 BestG = -1;
	for (int32 Ring = 0; Ring <= MaxRing; ++Ring)
	{
		if (BestG >= 0 && FMath::Square(double(Ring - 1) * G.Cell) > Best) break;
		for (int32 DY = -Ring; DY <= Ring; ++DY)
		{
			for (int32 DX = -Ring; DX <= Ring; ++DX)
			{
				if (FMath::Max(FMath::Abs(DX), FMath::Abs(DY)) != Ring) continue;
				const int32 IX = CX + DX, IY = CY + DY;
				if (IX < 0 || IY < 0 || IX >= G.NX || IY >= G.NY) continue;
				for (int32 S : G.Cells[IY * G.NX + IX])
				{
					const FVector& P = At(S).P;
					const double D2 = FMath::Square(P.X - X) + FMath::Square(P.Y - Y);
					if (D2 < Best) { Best = D2; BestG = S; }
				}
			}
		}
	}
	if (BestG < 0) return false;

	// Project onto the better adjacent segment.
	const FVector2D Pt(X, Y);
	OutIdx = BestG;
	const FSample& SB = At(BestG);
	OutLat = float(FVector2D::DotProduct(Pt - FVector2D(SB.P), SB.R()));
	OutDist = float(FMath::Sqrt(Best));
	OutRoadZ = float(SB.P.Z);
	double BestPerp = TNumericLimits<double>::Max();
	for (int32 Side = -1; Side <= 0; ++Side)
	{
		const int32 IA = BestG + Side, IB = IA + 1;
		if (!Has(IA) || !Has(IB) || IB >= Finalized) continue;
		const FSample& A = At(IA);
		const FSample& B = At(IB);
		const FVector2D PA(A.P), AB = FVector2D(B.P) - PA;
		const double T = FMath::Clamp(FVector2D::DotProduct(Pt - PA, AB) / FMath::Max(AB.SizeSquared(), 1.0), 0.0, 1.0);
		const FVector2D C = PA + AB * T;
		const double Perp = FVector2D::DistSquared(Pt, C);
		if (Perp < BestPerp)
		{
			BestPerp = Perp;
			const FVector2D R = FMath::Lerp(A.R(), B.R(), T).GetSafeNormal();
			OutLat = float(FVector2D::DotProduct(Pt - C, R));
			OutDist = float(FMath::Sqrt(Perp));
			OutRoadZ = float(FMath::Lerp(A.P.Z, B.P.Z, T));
			OutIdx = T < 0.5 ? IA : IB;
		}
	}
	return true;
}

float ASHZenRoad::GroundZ(const FNearGrid& G, double X, double Y) const
{
	const float Far = FarAt(X, Y);
	int32 I; float Lat, Dist, RoadZ;
	if (!Nearest(G, X, Y, I, Lat, Dist, RoadZ)) return Far;
	const FSample& S = At(I);
	const float Ext = Lat < 0.f ? S.ExtL : S.ExtR;
	if (Dist >= Ext) return Far;
	float Near = RoadZ + CrossSection(Lat, S.Cliff, S.Shelf, S.WallH, S.DropH) + SHRoadMath::Roughness(float(X), float(Y), Lat, S.Cliff);
	if (Lat > 0.f) Near = SoftMax(Near, FloorZ(X, Y), 800.f);
	// The road's own ground gives way to the big landforms towards the edge of its reach.
	const float Blend = FMath::Min(5000.f, 0.5f * Ext);
	float H = FMath::Lerp(Near, Far, SmoothStep01((Dist - (Ext - Blend)) / Blend));
	// Under the road, its shoulders and verges, the ground stays just below the surface.
	if (Dist < 820.f) H = FMath::Min(H, RoadZ + ProfileZ(Lat) - 25.f);
	return H;
}

float ASHZenRoad::LatOffsetAt(double Xm) const
{
	if (LatBins.Num() == 0) return 0.f;
	const int32 C = FMath::FloorToInt(Xm / 100.0);
	double Sum = 0.0, W = 0.0;
	for (int32 K = -6; K <= 6; ++K)
	{
		if (const FVector2D* B = LatBins.Find(C + K))
		{
			const double Wk = 7.0 - FMath::Abs(K);
			Sum += B->X / B->Y * Wk;
			W += Wk;
		}
	}
	if (W > 0.0) return float(Sum / W);
	// Beyond the road laid so far: hold the value at the nearest end.
	const FSample& S = Xm > Samples.Last().P.X / 100.0 ? Samples.Last() : Samples[0];
	return LatOffsetAt(S.P.X / 100.0 + (Xm > S.P.X / 100.0 ? -50.0 : 50.0));
}

float ASHZenRoad::FarAt(double Xc, double Yc) const
{
	return ZenFarZ(Xc, Yc, LatOffsetAt(Xc / 100.0));
}

float ASHZenRoad::TerrainHeight(float X, float Y) const
{
	FNearGrid G;
	MakeNearGrid(FBox2D(FVector2D(X, Y), FVector2D(X, Y)), NearReach + 500.f, G);
	return GroundZ(G, X, Y);
}

// ---------------------------------------------------------------------------------------------
// Queries (the car, the self-test autopilot)

FSHRoadQuery ASHZenRoad::Query(const FVector& Loc, int32 Hint) const
{
	FSHRoadQuery Q;
	const int32 N = Samples.Num();
	if (N < 2) return Q;
	auto D2At = [&](int32 L) { return FMath::Square(Samples[L].P.X - Loc.X) + FMath::Square(Samples[L].P.Y - Loc.Y); };
	int32 Best = -1;
	double BestD2 = TNumericLimits<double>::Max();
	const int32 HL = Hint - Base;
	if (HL >= 0 && HL < N)
	{
		for (int32 L = FMath::Max(0, HL - 60); L <= FMath::Min(N - 1, HL + 60); ++L)
		{
			const double D2 = D2At(L);
			if (D2 < BestD2) { BestD2 = D2; Best = L; }
		}
		if (BestD2 > FMath::Square(4000.0)) Best = -1;
	}
	if (Best < 0)
	{
		BestD2 = TNumericLimits<double>::Max();
		for (int32 L = 0; L < N; ++L)
		{
			const double D2 = D2At(L);
			if (D2 < BestD2) { BestD2 = D2; Best = L; }
		}
	}
	double BestPerp = TNumericLimits<double>::Max();
	for (int32 Side = -1; Side <= 0; ++Side)
	{
		const int32 IA = Best + Side, IB = IA + 1;
		if (IA < 0 || IB >= N) continue;
		const FVector2D A(Samples[IA].P), B(Samples[IB].P), P(Loc);
		const FVector2D AB = B - A;
		const double T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.0), 0.0, 1.0);
		const FVector2D C = A + AB * T;
		const double Perp = (P - C).SizeSquared();
		if (Perp < BestPerp)
		{
			BestPerp = Perp;
			const FVector2D Tn = FMath::Lerp(Samples[IA].T, Samples[IB].T, T).GetSafeNormal();
			Q.Tangent = FVector(Tn.X, Tn.Y, 0.0);
			Q.Lateral = float(FVector2D::DotProduct(P - C, FVector2D(-Tn.Y, Tn.X)));
			Q.Distance = float((double(Base + IA) + T) * ZenStep);
			Q.SampleIndex = Base + IA;
		}
	}
	const float A = FMath::Abs(Q.Lateral);
	if (A < LaneWidth) Q.Surface = ESHSurface::Asphalt;
	else if (A < RumbleOuter) Q.Surface = ESHSurface::Rumble;
	else if (A < ShoulderOuter) Q.Surface = ESHSurface::Gravel;
	else Q.Surface = ESHSurface::Grass;
	return Q;
}

FVector ASHZenRoad::LocationAt(float Distance, float Lateral) const
{
	const int32 N = Samples.Num();
	if (N < 2) return FVector::ZeroVector;
	const double D = FMath::Clamp(double(Distance) / ZenStep - Base, 0.0, N - 1.0001);
	const int32 I = FMath::FloorToInt(D);
	const double T = D - I;
	const FVector P = FMath::Lerp(Samples[I].P, Samples[I + 1].P, T);
	const FVector2D R = FMath::Lerp(Samples[I].R(), Samples[I + 1].R(), T).GetSafeNormal();
	return P + FVector(R.X, R.Y, 0.0) * Lateral + FVector(0, 0, ProfileZ(Lateral));
}

float ASHZenRoad::YawAt(float Distance) const
{
	const int32 N = Samples.Num();
	if (N < 2) return 0.f;
	const double D = FMath::Clamp(double(Distance) / ZenStep - Base, 0.0, N - 1.0001);
	const int32 I = FMath::FloorToInt(D);
	const FVector2D T = FMath::Lerp(Samples[I].T, Samples[I + 1].T, D - I);
	return FMath::RadiansToDegrees(FMath::Atan2(T.Y, T.X));
}

float ASHZenRoad::CurvatureAt(float Distance) const
{
	const int32 N = Samples.Num();
	if (N < 2) return 0.f;
	const double D = FMath::Clamp(double(Distance) / ZenStep - Base, 0.0, N - 1.0001);
	const int32 I = FMath::FloorToInt(D);
	return FMath::Lerp(Samples[I].K, Samples[I + 1].K, float(D - I));
}

// ---------------------------------------------------------------------------------------------
// Streaming

FBox2D ASHZenRoad::TileRect(const FIntVector& Key) const
{
	const double S = TileSizeAt(Key.X);
	const FVector2D Min(Key.Y * S, Key.Z * S);
	return FBox2D(Min, Min + FVector2D(S, S));
}

bool ASHZenRoad::TileNeedsRoad(const FBox2D& Rect) const
{
	// Could the road (finalized or not yet) pass within reach of this tile?
	const FVector2D C = Rect.GetCenter();
	const double Half = Rect.GetExtent().X * 1.42;
	return FMath::Abs(BandLateral(C.X / 100.0, C.Y / 100.0)) * 100.0 < 56000.0 + 300000.0 + Half;
}

void ASHZenRoad::DestroyParts(TArray<TObjectPtr<UPrimitiveComponent>>& Parts)
{
	for (TObjectPtr<UPrimitiveComponent>& P : Parts)
	{
		if (P) P->DestroyComponent();
	}
	Parts.Reset();
}

UInstancedStaticMeshComponent* ASHZenRoad::NewISM(UStaticMesh* Mesh, UMaterialInterface* Mat, bool bCollide, bool bShadow, TArray<TObjectPtr<UPrimitiveComponent>>& Parts)
{
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this);
	C->SetStaticMesh(Mesh);
	if (Mat) C->SetMaterial(0, Mat);
	C->SetupAttachment(GetRootComponent());
	if (bCollide)
	{
		C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		C->SetCollisionObjectType(ECC_WorldDynamic);
		C->SetCollisionResponseToAllChannels(ECR_Block);
	}
	else
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	C->SetCastShadow(bShadow);
	C->RegisterComponent();
	AddInstanceComponent(C);
	Parts.Add(C);
	return C;
}

void ASHZenRoad::UpdateStreaming(double Budget, bool bUnlimited)
{
	const double Start = FPlatformTime::Seconds();
	auto OutOfTime = [&]() { return !bUnlimited && FPlatformTime::Seconds() - Start > Budget; };
	const FVector2D F(Focus);

	// --- road chunks near the car (only once their road is final)
	// A chunk needs its samples and a few before it (the no-overtaking test looks 40 m back).
	const int32 FirstChunk = FMath::Max(Base == 0 ? 0 : (Base + 12 + ChunkSamples - 1) / ChunkSamples, (FocusIndex - 900) / ChunkSamples);
	const int32 LastChunk = (Finalized - 16) / ChunkSamples - 1;
	TArray<int32> Drop;
	for (const auto& It : Chunks)
	{
		const int32 C = It.Key;
		bool bNear = false;
		for (int32 G = C * ChunkSamples; G <= (C + 1) * ChunkSamples && !bNear; G += 8) bNear = Has(G) && FVector2D::Distance(FVector2D(At(G).P), F) < ChunkDrop;
		if (!bNear) Drop.Add(C);
	}
	for (int32 C : Drop) { DestroyParts(Chunks[C].Parts); Chunks.Remove(C); }
	TArray<TPair<double, int32>> WantChunks;
	for (int32 C = FirstChunk; C <= LastChunk; ++C)
	{
		if (Chunks.Contains(C)) continue;
		double D = 1e18;
		for (int32 G = C * ChunkSamples; G <= (C + 1) * ChunkSamples; G += 8) if (Has(G)) D = FMath::Min(D, FVector2D::Distance(FVector2D(At(G).P), F));
		if (D < ChunkRadius) WantChunks.Add(TPair<double, int32>(D, C));
	}
	WantChunks.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });

	// --- terrain quadtree: split a tile while the car is within half its size of it
	if (bUnlimited || FPlatformTime::Seconds() > NextStreamCheck)
	{
		NextStreamCheck = FPlatformTime::Seconds() + 0.25;
		WantTiles.Reset();
		const int32 Top = NumTileLevels - 1;
		const double TopSize = TileSizeAt(Top);
		const int32 R = FMath::CeilToInt(TileRangeCm / TopSize);
		const int32 FX = FMath::FloorToInt(F.X / TopSize), FY = FMath::FloorToInt(F.Y / TopSize);
		TFunction<void(int32, int32, int32)> Visit = [&](int32 Level, int32 IX, int32 IY)
		{
			const FIntVector Key(Level, IX, IY);
			const FBox2D Rect = TileRect(Key);
			const double D = DistToRect(F, Rect);
			if (Level > 0 && D < 0.5 * TileSizeAt(Level))
			{
				for (int32 CY = 0; CY < 2; ++CY) for (int32 CX = 0; CX < 2; ++CX) Visit(Level - 1, IX * 2 + CX, IY * 2 + CY);
			}
			else
			{
				WantTiles.Add(Key);
			}
		};
		for (int32 IY = FY - R; IY <= FY + R; ++IY)
		{
			for (int32 IX = FX - R; IX <= FX + R; ++IX)
			{
				if (DistToRect(F, TileRect(FIntVector(Top, IX, IY))) < TileRangeCm) Visit(Top, IX, IY);
			}
		}
	}
	const double FrontX = this->FrontX();
	TArray<TPair<double, FIntVector>> BuildTiles;
	for (const FIntVector& K : WantTiles)
	{
		const FTile* T = Tiles.Find(K);
		const FBox2D Rect = TileRect(K);
		if (T && (T->bRoadComplete || Rect.Max.X + 60000.0 > FrontX)) continue;
		// Finer tiles first (they are under the car), then nearer ones.
		BuildTiles.Add(TPair<double, FIntVector>(DistToRect(F, Rect) + K.X * 1e7 * (T ? 10.0 : 1.0), K));
	}
	BuildTiles.Sort([](const TPair<double, FIntVector>& A, const TPair<double, FIntVector>& B) { return A.Key < B.Key; });

	// Build: tiles under the car first, then road chunks, then the rest, within the time budget.
	int32 TI = 0, CI = 0;
	while (TI < BuildTiles.Num() || CI < WantChunks.Num())
	{
		if (OutOfTime()) break;
		const bool bTileFirst = TI < BuildTiles.Num() && (CI >= WantChunks.Num() || BuildTiles[TI].Value.X == 0 || BuildTiles[TI].Key < WantChunks[CI].Key);
		if (bTileFirst)
		{
			const FIntVector K = BuildTiles[TI++].Value;
			BuildTile(K, Tiles.FindOrAdd(K));
		}
		else
		{
			const int32 C = WantChunks[CI++].Value;
			BuildChunk(C);
		}
	}

	// Remove tiles that are no longer wanted once whatever replaces them is in place.
	TArray<FIntVector> Remove;
	for (const auto& It : Tiles)
	{
		const FIntVector K = It.Key;
		if (WantTiles.Contains(K)) continue;
		bool bReady = true, bCovered = false;
		// Merged into a parent?
		FIntVector A = K;
		while (A.X < NumTileLevels - 1)
		{
			A = FIntVector(A.X + 1, FMath::FloorToInt(A.Y / 2.0), FMath::FloorToInt(A.Z / 2.0));
			if (WantTiles.Contains(A)) { bCovered = true; bReady = Tiles.Contains(A); break; }
		}
		if (!bCovered)
		{
			// Split into children?
			const FBox2D Rect = TileRect(K);
			for (const FIntVector& W : WantTiles)
			{
				if (W.X >= K.X) continue;
				const FBox2D WR = TileRect(W);
				if (WR.Min.X >= Rect.Min.X && WR.Max.X <= Rect.Max.X && WR.Min.Y >= Rect.Min.Y && WR.Max.Y <= Rect.Max.Y)
				{
					bCovered = true;
					if (!Tiles.Contains(W)) { bReady = false; break; }
				}
			}
		}
		if (bReady) Remove.Add(K);
	}
	for (const FIntVector& K : Remove)
	{
		if (Tiles[K].Mesh) Tiles[K].Mesh->DestroyComponent();
		Tiles.Remove(K);
	}

	// --- forest cells away from the road
	TArray<FIntPoint> DropF;
	for (const auto& It : Forest)
	{
		const FVector2D C((It.Key.X + 0.5) * ForestCell, (It.Key.Y + 0.5) * ForestCell);
		if (FVector2D::Distance(C, F) > ForestDrop) DropF.Add(It.Key);
	}
	for (const FIntPoint& K : DropF) { DestroyParts(Forest[K].Parts); Forest.Remove(K); }
	const int32 FR = FMath::CeilToInt(ForestRadius / ForestCell);
	const int32 FCX = FMath::FloorToInt(F.X / ForestCell), FCY = FMath::FloorToInt(F.Y / ForestCell);
	TArray<TPair<double, FIntPoint>> WantForest;
	for (int32 IY = FCY - FR; IY <= FCY + FR; ++IY)
	{
		for (int32 IX = FCX - FR; IX <= FCX + FR; ++IX)
		{
			const FIntPoint K(IX, IY);
			if (Forest.Contains(K)) continue;
			const FVector2D C((IX + 0.5) * ForestCell, (IY + 0.5) * ForestCell);
			const double D = FVector2D::Distance(C, F);
			if (D > ForestRadius) continue;
			if (TileNeedsRoad(FBox2D(C - FVector2D(ForestCell * 0.5), C + FVector2D(ForestCell * 0.5))) && C.X + ForestCell + 60000.0 > FrontX) continue;
			WantForest.Add(TPair<double, FIntPoint>(D, K));
		}
	}
	WantForest.Sort([](const TPair<double, FIntPoint>& A, const TPair<double, FIntPoint>& B) { return A.Key < B.Key; });
	for (const auto& W : WantForest)
	{
		if (OutOfTime()) break;
		BuildForest(W.Value);
	}
}

// ---------------------------------------------------------------------------------------------
// Terrain tiles

void ASHZenRoad::BuildTile(const FIntVector& Key, FTile& Tile)
{
	const double T0 = FPlatformTime::Seconds();
	const int32 Level = Key.X;
	const double Size = TileSizeAt(Level);
	const double Cell = Size / TileCells;
	const FBox2D Rect = TileRect(Key);
	const int32 N = TileCells + 1;
	const int32 NR = N + 2;   // with a ring outside, for normals across tile edges
	FNearGrid G;
	MakeNearGrid(Rect, NearReach + float(Cell) * 2.f + 500.f, G);
	TArray<float> Z;
	Z.SetNumUninitialized(NR * NR);
	ParallelFor(NR, [&](int32 IY)
	{
		for (int32 IX = 0; IX < NR; ++IX)
		{
			const double X = Rect.Min.X + (IX - 1) * Cell, Y = Rect.Min.Y + (IY - 1) * Cell;
			Z[IY * NR + IX] = GroundZ(G, X, Y);
		}
	});
	FMeshBuffers B;
	B.V.Reserve(N * N + 4 * N);
	for (int32 IY = 0; IY < N; ++IY)
	{
		for (int32 IX = 0; IX < N; ++IX)
		{
			const int32 RX = IX + 1, RY = IY + 1;
			const float ZL = Z[RY * NR + RX - 1], ZR = Z[RY * NR + RX + 1], ZD = Z[(RY - 1) * NR + RX], ZU = Z[(RY + 1) * NR + RX];
			const FVector Nrm = FVector(ZL - ZR, ZD - ZU, 2.0 * Cell).GetSafeNormal();
			B.Add(FVector(Rect.Min.X + IX * Cell, Rect.Min.Y + IY * Cell, Z[RY * NR + RX]), Nrm);
		}
	}
	const bool bHoles = Level <= 1 && HasTerrainHoles();
	for (int32 IY = 0; IY < N - 1; ++IY)
	{
		for (int32 IX = 0; IX < N - 1; ++IX)
		{
			if (bHoles && TerrainHole(G, Rect.Min.X + (IX + 0.5) * Cell, Rect.Min.Y + (IY + 0.5) * Cell, Cell)) continue;
			B.Quad(IY * N + IX, (IY + 1) * N + IX, IY * N + IX + 1, (IY + 1) * N + IX + 1);
		}
	}
	// Skirts hanging under the edges hide the cracks against coarser or finer neighbours.
	const float Skirt = 600.f + float(Cell) * 2.f;
	auto SkirtEdge = [&](TFunctionRef<int32(int32)> Edge)
	{
		const int32 First = B.V.Num();
		for (int32 K = 0; K < N; ++K)
		{
			const int32 Src = Edge(K);
			const FVector P = B.V[Src] - FVector(0, 0, Skirt), Nrm = B.N[Src];   // copies: Add grows these arrays
			B.Add(P, Nrm);
		}
		for (int32 K = 0; K < N - 1; ++K)
		{
			const int32 A = Edge(K), Bv = Edge(K + 1), C = First + K, D = First + K + 1;
			// both windings: the skirt is seen from either side
			B.T.Append({A, Bv, C, Bv, D, C, A, C, Bv, Bv, C, D});
		}
	};
	SkirtEdge([&](int32 K) { return K; });
	SkirtEdge([&](int32 K) { return (N - 1) * N + K; });
	SkirtEdge([&](int32 K) { return K * N; });
	SkirtEdge([&](int32 K) { return K * N + N - 1; });
	ColorTile(Key, B);

	if (!Tile.Mesh)
	{
		UProceduralMeshComponent* M = NewObject<UProceduralMeshComponent>(this);
		M->SetupAttachment(GetRootComponent());
		M->bUseAsyncCooking = true;
		M->bUseComplexAsSimpleCollision = true;
		M->SetCollisionProfileName(Level == 0 ? TEXT("BlockAll") : TEXT("NoCollision"));
		M->SetCastShadow(Level <= 1);
		M->RegisterComponent();
		AddInstanceComponent(M);
		Tile.Mesh = M;
	}
	Tile.Mesh->CreateMeshSection_LinearColor(0, B.V, B.T, B.N, B.UV, B.C, B.Tan, Level == 0);
	Tile.Mesh->SetMaterial(0, GroundMat);
	TileExtras(Key, Rect, Cell, N, Z, Tile.Mesh);
	Tile.bRoadComplete = !TileNeedsRoad(Rect) || Rect.Max.X + 60000.0 < FrontX();
	TileMs += (FPlatformTime::Seconds() - T0) * 1000.0;
	++TilesBuilt;
}

// ---------------------------------------------------------------------------------------------
// Road chunks: surface, trees, undergrowth, rocks, posts, chevrons, guardrails

void ASHZenRoad::BuildChunk(int32 Chunk)
{
	const double T0 = FPlatformTime::Seconds();
	FChunk& Out = Chunks.Add(Chunk);
	const int32 G0 = Chunk * ChunkSamples, G1 = G0 + ChunkSamples;   // samples G0..G1 (shared with the next chunk)
	FRandomStream R(Chunk * 7919 + 13);

	auto Right3 = [&](int32 G) { const FVector2D V = At(G).R(); return FVector(V.X, V.Y, 0.0); };
	auto Tan3 = [&](int32 G) { const FVector2D V = At(G).T; return FVector(V.X, V.Y, 0.0); };
	auto YawOf = [&](int32 G) { return FMath::RadiansToDegrees(FMath::Atan2(At(G).T.Y, At(G).T.X)); };

	// --- surface
	{
		FMeshBuffers Asphalt, Marks, Centre, Shoulder, Verge;
		auto Vertex = [&](int32 G, float Lat, float Lift)
		{
			return At(G).P + Right3(G) * Lat + FVector(0, 0, ProfileZ(Lat) + Lift);
		};
		auto VergePos = [&](int32 G, float Lat)
		{
			return At(G).P + Right3(G) * Lat + FVector(0, 0, VergeZ(G, Lat));
		};
		auto NormalAt = [&](int32 G, const FVector& A, const FVector& Bv)
		{
			const FVector Across = (Bv - A).GetSafeNormal();
			const FVector Along = (At(G + 1).P - At(G - 1).P).GetSafeNormal();
			FVector Nrm = FVector::CrossProduct(Along, Across).GetSafeNormal();
			if (Nrm.Z < 0) Nrm = -Nrm;
			return Nrm;
		};
		auto Strip = [&](FMeshBuffers& B, float L0, float L1, float Lift, TFunctionRef<bool(int32)> Include, bool bVerge)
		{
			for (int32 G = G0; G < G1; ++G)
			{
				if (!Include(G)) continue;
				const int32 H = G + 1;
				const FVector A = bVerge ? VergePos(G, L0) : Vertex(G, L0, Lift), Bv = bVerge ? VergePos(G, L1) : Vertex(G, L1, Lift);
				const FVector C = bVerge ? VergePos(H, L0) : Vertex(H, L0, Lift), D = bVerge ? VergePos(H, L1) : Vertex(H, L1, Lift);
				const int32 IA = B.Add(A, NormalAt(G, A, Bv)), IB = B.Add(Bv, NormalAt(G, A, Bv));
				const int32 IC = B.Add(C, NormalAt(H, C, D)), ID = B.Add(D, NormalAt(H, C, D));
				B.Quad(IA, IB, IC, ID);
			}
		};
		auto All = [](int32) { return true; };
		Strip(Asphalt, -AsphaltHalf, 0.f, 0.f, All, false);
		Strip(Asphalt, 0.f, AsphaltHalf, 0.f, All, false);
		Strip(Marks, -LaneWidth, -LaneWidth + 15.f, 1.2f, All, false);
		Strip(Marks, LaneWidth - 15.f, LaneWidth, 1.2f, All, false);
		auto NoPassing = [&](int32 G)
		{
			float M = 0.f;
			for (int32 K = -10; K <= 10; ++K) M = FMath::Max(M, FMath::Abs(At(G + K).K));
			return M > 1.f / 75.f || (At(G).Cliff > 0.5f && M > 1.f / 140.f);
		};
		Strip(Centre, -6.f, 6.f, 1.2f, [&](int32 G) { return !NoPassing(G) && G % 3 == 0; }, false);
		Strip(Centre, -17.f, -7.f, 1.2f, [&](int32 G) { return NoPassing(G); }, false);
		Strip(Centre, 7.f, 17.f, 1.2f, [&](int32 G) { return NoPassing(G); }, false);
		Strip(Shoulder, -ShoulderOuter, -AsphaltHalf, 0.f, All, false);
		Strip(Shoulder, AsphaltHalf, ShoulderOuter, 0.f, All, false);
		// Verges out to 8 m, following the ditch or the foot of the rock cut, over the coarser terrain.
		auto Ground = [&](int32 G) { return !IsBridge(G) && !IsBridge(G + 1); };
		for (float L : {-500.f, -600.f, -700.f}) Strip(Verge, L - 100.f, L, 0.f, Ground, true);
		for (float L : {500.f, 600.f, 700.f}) Strip(Verge, L, L + 100.f, 0.f, Ground, true);

		UProceduralMeshComponent* M = NewObject<UProceduralMeshComponent>(this);
		M->SetupAttachment(GetRootComponent());
		M->bUseAsyncCooking = true;
		M->bUseComplexAsSimpleCollision = true;
		M->SetCollisionProfileName(TEXT("BlockAll"));
		M->RegisterComponent();
		AddInstanceComponent(M);
		M->CreateMeshSection_LinearColor(0, Asphalt.V, Asphalt.T, Asphalt.N, Asphalt.UV, Asphalt.C, Asphalt.Tan, true);
		M->SetMaterial(0, AsphaltMat);
		M->CreateMeshSection_LinearColor(1, Marks.V, Marks.T, Marks.N, Marks.UV, Marks.C, Marks.Tan, false);
		M->SetMaterial(1, MarksMat);
		M->CreateMeshSection_LinearColor(2, Shoulder.V, Shoulder.T, Shoulder.N, Shoulder.UV, Shoulder.C, Shoulder.Tan, true);
		M->SetMaterial(2, ShoulderMat);
		M->CreateMeshSection_LinearColor(3, Verge.V, Verge.T, Verge.N, Verge.UV, Verge.C, Verge.Tan, true);
		M->SetMaterial(3, VergeMat ? VergeMat.Get() : GroundMat.Get());
		M->CreateMeshSection_LinearColor(4, Centre.V, Centre.T, Centre.N, Centre.UV, Centre.C, Centre.Tan, false);
		M->SetMaterial(4, CentreMat ? CentreMat.Get() : MarksMat.Get());
		Out.Parts.Add(M);
	}

	FNearGrid NG;
	{
		FBox2D Box(ForceInit);
		for (int32 G = G0; G <= G1; ++G) Box += FVector2D(At(G).P);
		MakeNearGrid(Box.ExpandBy(6000.0), NearReach + 500.f, NG);
	}
	DressChunk(G0, G1, Out, R, NG);

	// --- posts and reflectors, guardrails, rock-cut collision, chevrons
	{
		UInstancedStaticMeshComponent* Posts = NewISM(SHAssets::Cube(), PostMat, false, false, Out.Parts);
		UInstancedStaticMeshComponent* Red = NewISM(SHAssets::Cube(), RedMat, false, false, Out.Parts);
		UInstancedStaticMeshComponent* White = NewISM(SHAssets::Cube(), WhiteMat, false, false, Out.Parts);
		UInstancedStaticMeshComponent* Chevrons = NewISM(SHAssets::Cube(), ChevronMat, false, false, Out.Parts);
		UInstancedStaticMeshComponent* Beams = NewISM(SHAssets::Cube(), RailMat, false, true, Out.Parts);
		UInstancedStaticMeshComponent* RailPosts = NewISM(SHAssets::Cube(), RailPostMat, false, false, Out.Parts);
		UInstancedStaticMeshComponent* Barriers = NewISM(SHAssets::Cube(), HiddenMat, true, false, Out.Parts);
		Barriers->SetHiddenInGame(true);
		UInstancedStaticMeshComponent* Stones = bStoneWalls ? NewISM(SHAssets::Cube(), WallMat ? WallMat.Get() : RailMat.Get(), false, true, Out.Parts) : nullptr;
		for (int32 G = G0; G < G1; ++G)
		{
			const FSample& S = At(G);
			const bool bBridge = IsBridge(G) || IsTunnel(G);
			if (G % 12 == 0 && !bBridge)
			{
				for (int32 Side = -1; Side <= 1; Side += 2)
				{
					if (RailAt(G, Side)) continue;   // the guardrail carries the reflectors here
					const float Lat = Side * 600.f;
					const FVector Base3 = S.P + Right3(G) * Lat + FVector(0, 0, ProfileZ(Lat));
					Posts->AddInstance(FTransform(FRotator(0, YawOf(G), 0), Base3 + FVector(0, 0, 45.f), FVector(0.1f, 0.1f, 1.f)), true);
					const FVector RP = Base3 + FVector(0, 0, 80.f) - Tan3(G) * 5.5f;
					(Side == DriveSide && !bWhiteReflectors ? Red : White)->AddInstance(FTransform(FRotator(0, YawOf(G), 0), RP, FVector(0.02f, 0.07f, 0.14f)), true);
				}
			}
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				if (!RailAt(G, Side)) continue;
				const float RL = Side * GuardrailLat;
				auto AtRail = [&](int32 K, float Up) { return At(K).P + Right3(K) * RL + FVector(0, 0, ProfileZ(RL) + Up); };
				if (Stones)
				{
					// A masonry guard wall, as on the 1930s mountain roads: knee-high blocks of dressed stone with
					// a coping on top, and a gap every few metres for the meltwater and the snow ploughs.
					if (RailAt(G + 1, Side))
					{
						const FVector A = AtRail(G, 0.f), Bv = AtRail(G + 1, 0.f);
						const FVector Dir = Bv - A;
						const FRotator Rot = Dir.Rotation();
						const float Len = float(Dir.Size());
						const float Gap = (G % 3 == 0) ? 60.f : 4.f;
						const FVector Mid = (A + Bv) * 0.5f + Right3(G) * (18.f * Side);
						Stones->AddInstance(FTransform(Rot, Mid + FVector(0, 0, 24.f), FVector((Len - Gap) / 100.f, 0.56f, 0.58f)), true);
						Stones->AddInstance(FTransform(Rot, Mid + FVector(0, 0, 58.f), FVector((Len - Gap - 6.f) / 100.f, 0.62f, 0.12f)), true);
						Barriers->AddInstance(FTransform(Rot, Mid + FVector(0, 0, 40.f), FVector(Len / 100.f + 0.05f, 0.6f, 1.4f)), true);
					}
					continue;
				}
				RailPosts->AddInstance(FTransform(FRotator(0, YawOf(G), 0), AtRail(G, 35.f) + Right3(G) * (12.f * Side), FVector(0.10f, 0.14f, 0.95f)), true);
				if (RailAt(G + 1, Side))
				{
					const FVector A = AtRail(G, 70.f), Bv = AtRail(G + 1, 70.f);
					const FVector Dir = Bv - A;
					const FRotator Rot = Dir.Rotation();
					Beams->AddInstance(FTransform(Rot, (A + Bv) * 0.5f, FVector(Dir.Size() / 100.f + 0.02f, 0.05f, 0.32f)), true);
					// W-beam: two ridges stand out from the face towards the road, leaving a groove in shadow between them.
					for (const float Dz : {-8.5f, 8.5f})
					{
						Beams->AddInstance(FTransform(Rot, (A + Bv) * 0.5f + FVector(0, 0, Dz) - Right3(G) * (3.5f * Side), FVector(Dir.Size() / 100.f + 0.02f, 0.05f, 0.11f)), true);
					}
					Barriers->AddInstance(FTransform(Rot, (A + Bv) * 0.5f + Right3(G) * (15.f * Side) - FVector(0, 0, 10.f), FVector(Dir.Size() / 100.f + 0.05f, 0.3f, 1.4f)), true);
					if (G % 12 == 0)
					{
						(Side == DriveSide && !bWhiteReflectors ? Red : White)->AddInstance(FTransform(FRotator(0, YawOf(G), 0), A + FVector(0, 0, 2.f) - Right3(G) * (4.f * Side), FVector(0.02f, 0.07f, 0.10f)), true);
					}
				}
			}
			if (S.Cliff >= 0.5f && S.WallH >= 8.f)
			{
				const FVector A = S.P - Right3(G) * 820.f, Bv = At(G + 1).P - Right3(G + 1) * 820.f;
				const FVector Dir = Bv - A;
				Barriers->AddInstance(FTransform(Dir.Rotation(), (A + Bv) * 0.5f + FVector(0, 0, 150.f), FVector(Dir.Size() / 100.f + 0.05f, 0.6f, 4.f)), true);
			}
			if (G % 5 == 0 && FMath::Abs(S.K) >= ChevronCurvature && !bBridge)
			{
				// On the outside of the bend.
				const float Lat = -FMath::Sign(S.K) * (RailAt(G, S.K > 0.f ? -1 : 1) ? 660.f : 720.f);
				const FVector Base3 = S.P + Right3(G) * Lat + FVector(0, 0, ProfileZ(Lat));
				Posts->AddInstance(FTransform(FRotator(0, YawOf(G), 0), Base3 + FVector(0, 0, 60.f), FVector(0.08f, 0.08f, 1.3f)), true);
				Chevrons->AddInstance(FTransform(FRotator(0, YawOf(G), 0), Base3 + FVector(0, 0, 135.f) - Tan3(G) * 6.f, FVector(0.04f, 0.9f, 0.6f)), true);
			}
		}
	}
	ChunkMs += (FPlatformTime::Seconds() - T0) * 1000.0;
	++ChunksBuilt;
}

bool ASHZenRoad::RailAt(int32 G, int32 Side) const
{
	const FSample& S = At(G);
	return Side > 0 && S.Cliff + 0.8f * S.Shelf > 0.45f;
}

float ASHZenRoad::VergeZ(int32 G, float Lat) const
{
	const FSample& S = At(G);
	return CrossSection(Lat, S.Cliff, S.Shelf, S.WallH, S.DropH) - 6.f;
}

void ASHZenRoad::DressChunk(int32 G0, int32 G1, FChunk& Out, FRandomStream& R, const FNearGrid& NG)
{
	auto Right3 = [&](int32 G) { const FVector2D V = At(G).R(); return FVector(V.X, V.Y, 0.0); };
	auto Tan3 = [&](int32 G) { const FVector2D V = At(G).T; return FVector(V.X, V.Y, 0.0); };
	auto Ground = [&](double X, double Y) { return GroundZ(NG, X, Y); };
	auto Slope = [&](double X, double Y)
	{
		const float DX = Ground(X + 150.0, Y) - Ground(X - 150.0, Y);
		const float DY = Ground(X, Y + 150.0) - Ground(X, Y - 150.0);
		return FMath::Sqrt(DX * DX + DY * DY) / 300.f;
	};
	auto RoadDist = [&](double X, double Y)
	{
		int32 I; float Lat, Dist, RZ;
		return Nearest(NG, X, Y, I, Lat, Dist, RZ) ? Dist : 1e9f;
	};

	// --- trees along the road
	const bool bReal = ConiferMesh != nullptr;
	if (bReal)
	{
		UInstancedStaticMeshComponent* Conifers = NewISM(ConiferMesh, nullptr, false, true, Out.Parts);
		UInstancedStaticMeshComponent* Broadleaf = BroadleafMesh ? NewISM(BroadleafMesh, nullptr, false, true, Out.Parts) : nullptr;
		UInstancedStaticMeshComponent* Shrubs = ShrubMesh ? NewISM(ShrubMesh, nullptr, false, true, Out.Parts) : nullptr;
		UInstancedStaticMeshComponent* Plants = PlantMesh ? NewISM(PlantMesh, nullptr, false, false, Out.Parts) : nullptr;
		UInstancedStaticMeshComponent* Trunks = NewISM(SHAssets::Cylinder(), TrunkMat, true, false, Out.Parts);
		Trunks->SetHiddenInGame(true);
		for (UInstancedStaticMeshComponent* C : {Conifers, Broadleaf, Shrubs, Plants}) SetupTreeISM(C);
		if (Plants) Plants->SetCullDistances(5000, 7000);
		if (Shrubs) Shrubs->SetCullDistances(15000, 20000);
		auto Height = [](UStaticMesh* M) { return M ? FMath::Max(float(M->GetBoundingBox().GetSize().Z), 1.f) : 1.f; };
		auto BaseZ = [](UStaticMesh* M) { return M ? float(M->GetBoundingBox().Min.Z) : 0.f; };
		const float ConiferH = Height(ConiferMesh), BroadleafH = Height(BroadleafMesh), ShrubH = Height(ShrubMesh), PlantH = Height(PlantMesh);

		auto PlaceTree = [&](double X, double Y, float BroadShare, float MinRoad)
		{
			const float D = RoadDist(X, Y);
			if (D < MinRoad || Slope(X, Y) > 0.95f) return;
			if (R.FRand() > NearTreeKeep) return;
			const float Z = Ground(X, Y);
			const bool bBroad = Broadleaf && R.FRand() < BroadShare;
			const float Target = bBroad ? R.FRandRange(1000.f, 1700.f) : R.FRandRange(1300.f, 2500.f);
			const float S = Target / (bBroad ? BroadleafH : ConiferH);
			const FRotator Rot(R.FRandRange(-2.f, 2.f), R.FRandRange(0.f, 360.f), R.FRandRange(-2.f, 2.f));
			(bBroad ? Broadleaf : Conifers)->AddInstance(FTransform(Rot, FVector(X, Y, Z - 25.f - BaseZ(bBroad ? BroadleafMesh : ConiferMesh) * S), FVector(S)), true);
			if (D < 4500.f)
			{
				const float TrunkR = Target * 0.016f;
				Trunks->AddInstance(FTransform(FRotator::ZeroRotator, FVector(X, Y, Z + 200.f), FVector(TrunkR * 2 / 100.f, TrunkR * 2 / 100.f, 4.f)), true);
			}
		};
		auto PlaceLow = [&](UInstancedStaticMeshComponent* C, float MeshH, double X, double Y, float MinH, float MaxH)
		{
			if (!C || RoadDist(X, Y) < 650.f || Slope(X, Y) > 1.2f) return;
			const float S = R.FRandRange(MinH, MaxH) / MeshH;
			C->AddInstance(FTransform(FRotator(0, R.FRandRange(0.f, 360.f), 0), FVector(X, Y, Ground(X, Y) - 5.f - BaseZ(C->GetStaticMesh()) * S), FVector(S)), true);
		};
		for (int32 G = G0; G < G1; ++G)
		{
			const FSample& S = At(G);
			const float Dens = 0.80f * FMath::Max(0.f, 1.f - S.Cliff - S.Shelf) + 0.55f * S.Shelf + 0.12f * S.Cliff;
			const float Broad = Dens > 0.6f ? 0.10f : 0.35f;
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const float Ext = Side < 0 ? S.ExtL : S.ExtR;
				for (int32 Row = 0; Row < 4; ++Row)
				{
					if (R.FRand() > Dens * (Row == 0 ? 1.f : 0.7f)) continue;
					const float MinLat = Row == 0 ? (Dens > 0.6f ? 760.f : 950.f) : 1200.f + Row * 700.f;
					const float Lat = R.FRandRange(MinLat, MinLat + 900.f);
					if (Lat > Ext + 3000.f) continue;
					const FVector P = S.P + Tan3(G) * R.FRandRange(0.f, ZenStep) + Right3(G) * (Side * Lat);
					PlaceTree(P.X, P.Y, Broad, 740.f);
				}
				const float MinLow = (Side == -1 && S.Cliff > 0.5f) ? 700.f : 820.f;
				for (int32 K = 0; K < 3; ++K)
				{
					if (R.FRand() < 0.35f + Dens * 0.6f)
					{
						const FVector P = S.P + Tan3(G) * R.FRandRange(0.f, ZenStep) + Right3(G) * (Side * R.FRandRange(MinLow, 3500.f));
						PlaceLow(Plants, PlantH, P.X, P.Y, 40.f, 110.f);
					}
				}
				if (R.FRand() < 0.15f + Dens * 0.5f)
				{
					const FVector P = S.P + Tan3(G) * R.FRandRange(0.f, ZenStep) + Right3(G) * (Side * R.FRandRange(950.f, 3000.f));
					PlaceLow(Shrubs, ShrubH, P.X, P.Y, 120.f, 300.f);
				}
			}
		}
	}

	// --- boulders along the ledges
	if (BoulderMesh)
	{
		UInstancedStaticMeshComponent* Loose = NewISM(BoulderMesh, GroundMat, false, true, Out.Parts);
		UInstancedStaticMeshComponent* Solid = NewISM(BoulderMesh, GroundMat, true, true, Out.Parts);
		const FBox BB = BoulderMesh->GetBoundingBox();
		const float MeshSize = FMath::Max3(float(BB.GetSize().X), float(BB.GetSize().Y), 1.f);
		auto Place = [&](int32 G, float Lat, float Size, float Sink)
		{
			const FVector P = At(G).P + Tan3(G) * R.FRandRange(0.f, ZenStep) + Right3(G) * Lat;
			if (RoadDist(P.X, P.Y) < 700.f) return;
			const float S = Size / MeshSize;
			const FRotator Rot(R.FRandRange(-25.f, 25.f), R.FRandRange(0.f, 360.f), R.FRandRange(-25.f, 25.f));
			const FVector Loc(P.X, P.Y, Ground(P.X, P.Y) - BB.Min.Z * S - Sink * Size);
			(FMath::Abs(Lat) < 1500.f ? Solid : Loose)->AddInstance(FTransform(Rot, Loc, FVector(S, S, S * R.FRandRange(0.6f, 1.0f))), true);
		};
		for (int32 G = G0; G < G1; ++G)
		{
			const FSample& S = At(G);
			const float C = S.Cliff, F = FMath::Max(0.f, 1.f - S.Cliff - S.Shelf);
			const float Ww = 0.3f * S.WallH + 3.f;
			if (R.FRand() < 0.22f * C) Place(G, -R.FRandRange(820.f, 950.f), R.FRandRange(90.f, 220.f), 0.25f);
			if (R.FRand() < 0.40f * C) Place(G, -R.FRandRange(950.f, FMath::Min((7.f + Ww) * 100.f, S.ExtL)), R.FRandRange(350.f, 900.f), 0.35f);
			if (R.FRand() < 0.20f * C) Place(G, -R.FRandRange(2000.f, FMath::Max(2100.f, FMath::Min(6000.f, S.ExtL))), R.FRandRange(300.f, 1000.f), 0.3f);
			if (R.FRand() < 0.30f * C) Place(G, R.FRandRange(1100.f, FMath::Max(1200.f, FMath::Min(3500.f, S.ExtR))), R.FRandRange(200.f, 700.f), 0.3f);
			if (R.FRand() < 0.04f * F) Place(G, (R.FRand() < 0.5f ? -1.f : 1.f) * R.FRandRange(1000.f, 4000.f), R.FRandRange(80.f, 250.f), 0.3f);
		}
	}

}

// ---------------------------------------------------------------------------------------------
// Forest away from the road

void ASHZenRoad::BuildForest(const FIntPoint& Cell)
{
	FChunk& Out = Forest.Add(Cell);
	if (!ConiferMesh) return;
	const FBox2D Rect(FVector2D(Cell.X * ForestCell, Cell.Y * ForestCell), FVector2D((Cell.X + 1) * ForestCell, (Cell.Y + 1) * ForestCell));
	FNearGrid NG;
	MakeNearGrid(Rect, NearReach + 500.f, NG);
	FRandomStream R(Cell.X * 92821 + Cell.Y * 68917 + 5);
	UInstancedStaticMeshComponent* Conifers = NewISM(ConiferMesh, nullptr, false, true, Out.Parts);
	UInstancedStaticMeshComponent* Broadleaf = BroadleafMesh ? NewISM(BroadleafMesh, nullptr, false, true, Out.Parts) : nullptr;
	for (UInstancedStaticMeshComponent* C : {Conifers, Broadleaf}) SetupTreeISM(C);
	const float ConiferH = FMath::Max(float(ConiferMesh->GetBoundingBox().GetSize().Z), 1.f);
	const float BroadleafH = BroadleafMesh ? FMath::Max(float(BroadleafMesh->GetBoundingBox().GetSize().Z), 1.f) : 1.f;
	// Dense on the lower slopes, thinning towards the tops and on the valley floor.
	for (int32 K = 0; K < 110; ++K)
	{
		const double X = R.FRandRange(Rect.Min.X, Rect.Max.X), Y = R.FRandRange(Rect.Min.Y, Rect.Max.Y);
		const float Noise = Fbm(FVector2D(X, Y) / 40000.0);
		if (Noise < -0.25f) continue;
		const float L = BandLateral(X / 100.0, Y / 100.0);
		if (L < -1500.f && R.FRand() < SmoothStep01((-L - 1500.f) / 1500.f) * 0.8f) continue;
		int32 I; float Lat, Dist, RZ;
		if (Nearest(NG, X, Y, I, Lat, Dist, RZ) && Dist < 3800.f) continue;
		const float Z = GroundZ(NG, X, Y);
		const float DX = GroundZ(NG, X + 150.0, Y) - GroundZ(NG, X - 150.0, Y), DY = GroundZ(NG, X, Y + 150.0) - GroundZ(NG, X, Y - 150.0);
		if (FMath::Sqrt(DX * DX + DY * DY) / 300.f > 0.95f) continue;
		const bool bBroad = Broadleaf && R.FRand() < 0.25f;
		const float Target = bBroad ? R.FRandRange(1000.f, 1700.f) : R.FRandRange(1300.f, 2500.f);
		UStaticMesh* M = bBroad ? BroadleafMesh : ConiferMesh;
		const float S = Target / (bBroad ? BroadleafH : ConiferH);
		(bBroad ? Broadleaf : Conifers)->AddInstance(FTransform(FRotator(R.FRandRange(-2.f, 2.f), R.FRandRange(0.f, 360.f), R.FRandRange(-2.f, 2.f)),
			FVector(X, Y, Z - 25.f - float(M->GetBoundingBox().Min.Z) * S), FVector(S)), true);
	}
}
