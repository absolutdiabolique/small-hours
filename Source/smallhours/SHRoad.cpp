#include "SHRoad.h"
#include "SHAssets.h"
#include "SHRoadMath.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/TextRenderComponent.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "LandscapeProxy.h"
#include "Async/ParallelFor.h"

namespace
{
	using namespace SHRoadMath;

	// ------------------------------------------------------------------------------------------
	// The stage, as a driver would describe it: a list of bends per section. Angle in degrees
	// (+ = left), radius and the straight after it in metres. Each bend eases in and out over a
	// transition, so curvature is continuous. A slow sweep is added on top so the whole stage arcs
	// round a basin, with the mountain on the outside (always on the left).

	enum class ESec : uint8 { Forest, Cliff, Shelf };
	struct FBend { float Angle; float Radius; float Straight; };

	// Through dense forest, climbing from the valley; the start time control is on the opening straight.
	const FBend GForestClimb[] = {
		{0, 1, 400}, {35, 160, 20}, {-55, 110, 0}, {70, 90, 30}, {-40, 200, 0}, {-50, 80, 10}, {85, 70, 0},
		{-45, 130, 40}, {30, 250, 0}, {-75, 75, 0}, {50, 120, 30},
	};
	// First ledge: in and out of ravines (left, sharp right round the head, left) and round rock spurs
	// (right, sharp left round the nose, right).
	const FBend GCliff1[] = {
		{-70, 60, 25}, {150, 38, 25}, {-80, 60, 15},
		{75, 55, 20}, {-160, 35, 20}, {85, 55, 10},
		{-50, 70, 0}, {100, 45, 0}, {-50, 70, 20},
		{60, 60, 15}, {-120, 40, 15}, {60, 60, 30},
	};
	// Forested mountainside: easier bends, the lay-by.
	const FBend GShelf[] = {
		{-25, 300, 0}, {40, 150, 0}, {-30, 400, 60}, {55, 110, 0}, {-65, 90, 20}, {45, 140, 0}, {-20, 300, 40},
	};
	// Second, higher ledge: the tightest part of the stage.
	const FBend GCliff2[] = {
		{90, 50, 20}, {-175, 32, 20}, {85, 50, 25},
		{-85, 55, 15}, {165, 35, 15}, {-80, 55, 20},
		{70, 60, 10}, {-140, 38, 10}, {70, 60, 20},
		{-40, 90, 0}, {80, 60, 0}, {-40, 90, 40},
	};
	// Long winding descent through the forest to the finish; the finish time control is on the last straight.
	const FBend GDescent[] = {
		{40, 140, 0}, {-70, 85, 20}, {30, 220, 0}, {-35, 160, 0}, {80, 70, 25}, {-60, 100, 0}, {45, 130, 40},
		{-90, 65, 0}, {55, 110, 0}, {-25, 260, 30}, {65, 85, 0}, {-40, 150, 20}, {30, 200, 0}, {-50, 95, 0},
		{25, 300, 420},
	};
	struct FSectionDef { ESec Type; const FBend* Bends; int32 Num; };
	const FSectionDef GSections[] = {
		{ESec::Forest, GForestClimb, UE_ARRAY_COUNT(GForestClimb)},
		{ESec::Cliff, GCliff1, UE_ARRAY_COUNT(GCliff1)},
		{ESec::Shelf, GShelf, UE_ARRAY_COUNT(GShelf)},
		{ESec::Cliff, GCliff2, UE_ARRAY_COUNT(GCliff2)},
		{ESec::Forest, GDescent, UE_ARRAY_COUNT(GDescent)},
	};
	constexpr float SweepCurvature = 1.f / 2700.f;   // 1/m, amplitude of the stage-long arc
	constexpr float StartLineM = 300.f;               // start time control, from the start barrier
	constexpr float FinishBeforeEndM = 300.f;         // finish time control, before the end barrier

	/** The basin floor (m). */
	float ValleyZ(const FVector2D& PM)
	{
		return 15.f + 8.f * Fbm(PM / 900.f);
	}
}

ASHRoad::ASHRoad()
{
	PrimaryActorTick.bCanEverTick = true;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	RoadMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("RoadMesh"));
	RoadMesh->SetupAttachment(Root);
	RoadMesh->bUseComplexAsSimpleCollision = true;
	RoadMesh->SetCollisionProfileName(TEXT("BlockAll"));

	TerrainMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("TerrainMesh"));
	TerrainMesh->SetupAttachment(Root);
	TerrainMesh->bUseComplexAsSimpleCollision = true;
	TerrainMesh->SetCollisionProfileName(TEXT("BlockAll"));
}

void ASHRoad::Build()
{
	const double T0 = FPlatformTime::Seconds();
	bHasLandscape = static_cast<bool>(TActorIterator<ALandscapeProxy>(GetWorld()));
	BuildLayout();
	const double T1 = FPlatformTime::Seconds();
	BuildRoadMesh();
	BuildTerrainMeshes();
	BuildTrees();
	BuildRocks();
	BuildRoadFurniture();
	BuildRestStop();
	BuildTimeControl(StartTC, TEXT("TIME CONTROL\nTC2  SALTMARSH"));
	BuildTimeControl(FinishTC, TEXT("TIME CONTROL\nTC3  THE PASS"));
	BuildRoadClosed(2000.f, 1.f);
	BuildRoadClosed(RoadLength - 2000.f, -1.f);

	float MaxGrade = 0.f, MinZ = 1e9f, MaxZ = -1e9f;
	for (int32 I = 1; I < SamplePos.Num(); ++I)
	{
		MaxGrade = FMath::Max(MaxGrade, FMath::Abs(SamplePos[I].Z - SamplePos[I - 1].Z) / Step);
		MinZ = FMath::Min(MinZ, SamplePos[I].Z); MaxZ = FMath::Max(MaxZ, SamplePos[I].Z);
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours: road built, %.2f km (stage %.2f km), %d samples, altitude %.0f..%.0f m, max grade %.1f%%, layout %.2fs, total %.2fs, landscape %d"),
		RoadLength / 100000.f, (FinishTC - StartTC) / 100000.f, SamplePos.Num(), MinZ / 100.f, MaxZ / 100.f, MaxGrade * 100.f,
		T1 - T0, FPlatformTime::Seconds() - T0, bHasLandscape ? 1 : 0);
}

void ASHRoad::BuildLayout()
{
	BuildCenterline();
	BuildTerrainLookups();
	BuildBlendField();
}

// ---------------------------------------------------------------------------------------------
// Centreline

void ASHRoad::BuildCenterline()
{
	// Curvature keys (metres, 1/m, + = left as written in the tables) and section ranges.
	TArray<FVector2D> Keys;
	TArray<TTuple<ESec, float, float>> Sections;
	float S = 0.f;
	for (const FSectionDef& Sec : GSections)
	{
		const float S0 = S;
		for (int32 B = 0; B < Sec.Num; ++B)
		{
			const FBend& Bd = Sec.Bends[B];
			if (Bd.Angle != 0.f)
			{
				const float Th = FMath::DegreesToRadians(FMath::Abs(Bd.Angle));
				const float K = FMath::Sign(Bd.Angle) / Bd.Radius;
				const float Lt = FMath::Min(40.f, 0.4f * Th * Bd.Radius);
				const float Lc = Th * Bd.Radius - Lt;
				Keys.Add({S, 0.f}); Keys.Add({S + Lt, K}); Keys.Add({S + Lt + Lc, K}); Keys.Add({S + 2.f * Lt + Lc, 0.f});
				S += 2.f * Lt + Lc;
			}
			if (Bd.Straight > 0.f)
			{
				Keys.Add({S, 0.f}); Keys.Add({S + Bd.Straight, 0.f});
				S += Bd.Straight;
			}
		}
		Sections.Add(MakeTuple(Sec.Type, S0, S));
	}
	const float LM = S;   // metres

	// Integrate heading and position every metre (maths axes: x east, y north, heading anticlockwise).
	const int32 NM = FMath::FloorToInt(LM) + 2;
	TArray<FVector2D> DensePos; DensePos.SetNum(NM);
	TArray<float> DensePsi; DensePsi.SetNum(NM);
	{
		double X = 0.0, Y = 0.0, Psi = 0.0;
		int32 Ki = 0;
		for (int32 I = 0; I < NM; ++I)
		{
			const float Si = float(I);
			while (Ki + 1 < Keys.Num() && Keys[Ki + 1].X < Si) ++Ki;
			const FVector2D& A = Keys[Ki];
			const FVector2D& B = Keys[FMath::Min(Ki + 1, Keys.Num() - 1)];
			float K = B.X <= A.X ? A.Y : FMath::Lerp(A.Y, B.Y, (Si - A.X) / (B.X - A.X));
			K += SweepCurvature * FMath::Sin(2.f * PI * Si / LM + 0.5f * PI);
			DensePos[I] = FVector2D(X, Y);
			DensePsi[I] = float(Psi);
			Psi += K;
			X += FMath::Cos(Psi);
			Y += FMath::Sin(Psi);
		}
	}

	RoadLength = LM * 100.f;
	const int32 N = FMath::RoundToInt(RoadLength / SampleStep) + 1;
	Step = RoadLength / (N - 1);
	StartTC = StartLineM * 100.f;
	FinishTC = RoadLength - FinishBeforeEndM * 100.f;

	SamplePos.SetNum(N);
	SampleRight.SetNum(N);
	SampleTangent.SetNum(N);
	SampleCurvature.SetNum(N);
	SampleCliff.SetNum(N);
	SampleShelf.SetNum(N);
	SampleWallH.SetNum(N);
	SampleDropH.SetNum(N);

	// Elevation: keyed per section, gentle undulation on top, then smoothed (metres).
	const float E0 = Sections[0].Get<2>(), E1 = Sections[1].Get<2>(), E2 = Sections[2].Get<2>(), E3 = Sections[3].Get<2>();
	const FVector2D ZKeys[] = {
		{0.f, 150.f}, {StartLineM, 152.f}, {E0, 245.f}, {E1, 330.f}, {E2, 346.f},
		{0.5f * (E2 + E3) + 100.f, 392.f}, {E3, 372.f}, {LM - FinishBeforeEndM, 232.f}, {LM, 230.f},
	};
	TArray<float> Heights; Heights.SetNum(N);
	TArray<float> RawType; RawType.SetNum(N * 2);
	for (int32 I = 0; I < N; ++I)
	{
		const float SM = I * Step / 100.f;
		const int32 D0 = FMath::Clamp(FMath::FloorToInt(SM), 0, NM - 2);
		const float F = FMath::Clamp(SM - D0, 0.f, 1.f);
		const FVector2D P = FMath::Lerp(DensePos[D0], DensePos[D0 + 1], F);
		const float Psi = FMath::Lerp(DensePsi[D0], DensePsi[D0 + 1], F);
		// Unreal axes: X east, Y south (so a left turn in the tables turns the car left).
		SamplePos[I] = FVector(P.X * 100.f, -P.Y * 100.f, 0.f);
		SampleTangent[I] = FVector(FMath::Cos(Psi), -FMath::Sin(Psi), 0.f);
		SampleRight[I] = FVector(-SampleTangent[I].Y, SampleTangent[I].X, 0.f);

		int32 K = 0;
		while (K + 2 < UE_ARRAY_COUNT(ZKeys) && ZKeys[K + 1].X < SM) ++K;
		const float Z = FMath::Lerp(ZKeys[K].Y, ZKeys[K + 1].Y, FMath::Clamp((SM - ZKeys[K].X) / FMath::Max(ZKeys[K + 1].X - ZKeys[K].X, 1.f), 0.f, 1.f));
		const float Quiet = SmoothStep01((FMath::Min(FMath::Abs(SM - StartLineM), FMath::Abs(SM - (LM - FinishBeforeEndM))) - 60.f) / 150.f);
		Heights[I] = (Z + Quiet * (2.f * FMath::Sin(2.f * PI * SM / 520.f) + 1.f * FMath::Sin(2.f * PI * SM / 230.f + 1.f))) * 100.f;

		ESec Type = ESec::Forest;
		for (const auto& Sec : Sections) if (SM >= Sec.Get<1>() && SM < Sec.Get<2>()) Type = Sec.Get<0>();
		RawType[I * 2] = Type == ESec::Cliff ? 1.f : 0.f;
		RawType[I * 2 + 1] = Type == ESec::Shelf ? 1.f : 0.f;

		// Rock cut and drop vary along the ledges.
		SampleWallH[I] = FMath::Clamp(16.f + 12.f * FMath::Sin(SM / 97.f + 0.3f) + 6.f * FMath::Sin(SM / 41.f + 2.f), 6.f, 36.f);
		SampleDropH[I] = FMath::Clamp(40.f + 22.f * FMath::Sin(SM / 131.f + 1.1f) + 10.f * FMath::Sin(SM / 53.f), 15.f, 75.f);
	}

	auto Smooth = [N](TArray<float>& A, int32 Stride, int32 Channel, int32 W, int32 Passes)
	{
		TArray<float> Tmp; Tmp.SetNum(N);
		for (int32 Pass = 0; Pass < Passes; ++Pass)
		{
			for (int32 I = 0; I < N; ++I)
			{
				float Sum = 0.f;
				for (int32 K = -W; K <= W; ++K) Sum += A[FMath::Clamp(I + K, 0, N - 1) * Stride + Channel];
				Tmp[I] = Sum / (2 * W + 1);
			}
			for (int32 I = 0; I < N; ++I) A[I * Stride + Channel] = Tmp[I];
		}
	};
	Smooth(Heights, 1, 0, 12, 3);
	Smooth(RawType, 2, 0, 9, 2);   // ~70 m transitions between cross-sections
	Smooth(RawType, 2, 1, 9, 2);

	FVector2D Min(TNumericLimits<float>::Max()), Max(-TNumericLimits<float>::Max());
	for (int32 I = 0; I < N; ++I)
	{
		SamplePos[I].Z = Heights[I];
		SampleCliff[I] = RawType[I * 2];
		SampleShelf[I] = RawType[I * 2 + 1];
		Min.X = FMath::Min(Min.X, SamplePos[I].X); Min.Y = FMath::Min(Min.Y, SamplePos[I].Y);
		Max.X = FMath::Max(Max.X, SamplePos[I].X); Max.Y = FMath::Max(Max.Y, SamplePos[I].Y);

		const FVector& TA = SampleTangent[FMath::Max(I - 1, 0)];
		const FVector& TB = SampleTangent[FMath::Min(I + 1, N - 1)];
		const float DPsi = FMath::FindDeltaAngleRadians(FMath::Atan2(TA.Y, TA.X), FMath::Atan2(TB.Y, TB.X));
		SampleCurvature[I] = DPsi / ((FMath::Min(I + 1, N - 1) - FMath::Max(I - 1, 0)) * Step / 100.f);
	}

	// The Landscape rectangle, centred on the road.
	const FVector2D Half(LandscapeComponentsX * LandscapeQuadsPerComponent * LandscapeQuadSize * 0.5f,
		LandscapeComponentsY * LandscapeQuadsPerComponent * LandscapeQuadSize * 0.5f);
	const FVector2D Centre(FMath::RoundToFloat((Min.X + Max.X) * 0.005f) * 100.f, FMath::RoundToFloat((Min.Y + Max.Y) * 0.005f) * 100.f);
	TerrainMin = Centre - Half;
	TerrainMax = Centre + Half;

	// Lay-by: the quietest 220 m of the shelf.
	{
		const int32 W = FMath::RoundToInt(22000.f / Step);
		const int32 A = FMath::RoundToInt((Sections[2].Get<1>() + 100.f) * 100.f / Step);
		const int32 B = FMath::RoundToInt((Sections[2].Get<2>() - 320.f) * 100.f / Step);
		float Best = TNumericLimits<float>::Max();
		int32 BestI = (A + B) / 2;
		for (int32 I = A; I <= B; I += 2)
		{
			float M = 0.f;
			for (int32 K = 0; K < W; ++K) M = FMath::Max(M, FMath::Abs(SampleCurvature[FMath::Clamp(I + K, 0, N - 1)]));
			if (M < Best) { Best = M; BestI = I + W / 2; }
		}
		RestCenter = BestI * Step;
	}
}

// ---------------------------------------------------------------------------------------------
// Terrain

void ASHRoad::BuildTerrainLookups()
{
	const int32 N = SamplePos.Num();

	// Nearest samples for each cell of the Landscape (plus a margin).
	CellOrigin = TerrainMin - FVector2D(CellSize * 2.f);
	CellsX = FMath::CeilToInt((TerrainMax.X - TerrainMin.X) / CellSize) + 5;
	CellsY = FMath::CeilToInt((TerrainMax.Y - TerrainMin.Y) / CellSize) + 5;
	CellNearest.Init(-1, CellsX * CellsY);
	CellSecond.Init(-1, CellsX * CellsY);
	ParallelFor(CellsY, [&](int32 CY)
	{
		for (int32 CX = 0; CX < CellsX; ++CX)
		{
			const FVector2D P = CellOrigin + FVector2D(CX, CY) * CellSize;
			float Best = TNumericLimits<float>::Max();
			int32 BestI = -1;
			for (int32 I = 0; I < N; I += 2)
			{
				const float D2 = FVector2D::DistSquared(P, FVector2D(SamplePos[I]));
				if (D2 < Best) { Best = D2; BestI = I; }
			}
			const float D1 = FMath::Sqrt(Best);
			if (D1 > 60000.f) continue;   // too far for the road to shape it
			const int32 Gap = FMath::CeilToInt(FMath::Max(1.5f * D1, 6000.f) / Step);
			float Best2 = TNumericLimits<float>::Max();
			int32 BestI2 = -1;
			for (int32 I = 0; I < N; I += 2)
			{
				if (FMath::Abs(I - BestI) < Gap) continue;
				const float D2 = FVector2D::DistSquared(P, FVector2D(SamplePos[I]));
				if (D2 < Best2) { Best2 = D2; BestI2 = I; }
			}
			CellNearest[CY * CellsX + CX] = BestI;
			if (BestI2 >= 0 && FMath::Sqrt(Best2) < D1 + 6000.f) CellSecond[CY * CellsX + CX] = BestI2;
		}
	});

	// Far field: a heavily smoothed centreline, extended straight beyond both ends.
	TArray<FVector> Far;
	{
		const int32 W = FMath::RoundToInt(60000.f / Step);
		auto Extended = [&](int32 I) -> FVector
		{
			if (I < 0) return SamplePos[0] - SampleTangent[0] * (-I * Step);
			if (I >= N) return SamplePos[N - 1] + SampleTangent[N - 1] * ((I - N + 1) * Step);
			return SamplePos[I];
		};
		for (int32 I = 0; I < N; I += 5)
		{
			FVector Sum = FVector::ZeroVector;
			for (int32 K = -W; K <= W; K += 2) Sum += Extended(I + K);
			Far.Add(Sum / (W + 1));
		}
		const FVector D0 = (Far[0] - Far[1]).GetSafeNormal2D();
		const FVector D1 = (Far.Last() - Far[Far.Num() - 2]).GetSafeNormal2D();
		const FVector Start = Far[0], End = Far.Last();
		for (int32 K = 1; K <= 75; ++K) { Far.Insert(Start + D0 * K * 20000.f, 0); Far.Add(End + D1 * K * 20000.f); }
	}
	const float Reach = 1300000.f;
	FarOrigin = TerrainMin - FVector2D(Reach);
	FarX = FMath::CeilToInt((TerrainMax.X - TerrainMin.X + 2.f * Reach) / FarCell) + 1;
	FarY = FMath::CeilToInt((TerrainMax.Y - TerrainMin.Y + 2.f * Reach) / FarCell) + 1;
	FarLat.SetNumZeroed(FarX * FarY);
	FarZ.SetNumZeroed(FarX * FarY);
	ParallelFor(FarY, [&](int32 GY)
	{
		for (int32 GX = 0; GX < FarX; ++GX)
		{
			const FVector2D P = FarOrigin + FVector2D(GX, GY) * FarCell;
			float Best = TNumericLimits<float>::Max(), Lat = 0.f, Z = 0.f;
			for (int32 I = 0; I + 1 < Far.Num(); ++I)
			{
				const FVector2D A(Far[I]), B(Far[I + 1]);
				const FVector2D AB = B - A;
				const float T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.f), 0.f, 1.f);
				const FVector2D C = A + AB * T;
				const float D2 = FVector2D::DistSquared(P, C);
				if (D2 < Best)
				{
					Best = D2;
					const FVector2D Right(-AB.Y, AB.X);
					Lat = FMath::Sqrt(D2) * (FVector2D::DotProduct(P - C, Right) >= 0.f ? 1.f : -1.f);
					Z = FMath::Lerp(Far[I].Z, Far[I + 1].Z, T);
				}
			}
			FarLat[GY * FarX + GX] = Lat;
			FarZ[GY * FarX + GX] = Z;
		}
	});
}


void ASHRoad::BuildBlendField()
{
	// Road-side heights within reach of the road (24 m, more at the lay-by) are fixed, as is the far field beyond 450 m and outside the Landscape;
	// the correction in between relaxes to a harmonic (smooth, crease-free) surface.
	BlendOrigin = TerrainMin - FVector2D(BlendCell * 2.f);
	BlendX = FMath::CeilToInt((TerrainMax.X - TerrainMin.X) / BlendCell) + 5;
	BlendY = FMath::CeilToInt((TerrainMax.Y - TerrainMin.Y) / BlendCell) + 5;
	BlendDelta.Init(0.f, BlendX * BlendY);
	TArray<uint8> Fixed;
	Fixed.Init(1, BlendX * BlendY);
	ParallelFor(BlendY, [&](int32 IY)
	{
		for (int32 IX = 0; IX < BlendX; ++IX)
		{
			const FVector2D P = BlendOrigin + FVector2D(IX, IY) * BlendCell;
			const int32 K = IY * BlendX + IX;
			float D, Lat, Cliff, Reach;
			const float Near = NearHeight(P.X, P.Y, false, D, Lat, Cliff, Reach);
			const bool bInside = P.X > TerrainMin.X && P.X < TerrainMax.X && P.Y > TerrainMin.Y && P.Y < TerrainMax.Y;
			if (D < Reach + 800.f) BlendDelta[K] = Near - FarHeight(P.X, P.Y);
			else if (bInside && D < 45000.f && IX > 0 && IY > 0 && IX < BlendX - 1 && IY < BlendY - 1) Fixed[K] = 0;
		}
	});
	const double T0 = FPlatformTime::Seconds();
	float LastChange = 0.f;
	for (int32 It = 0; It < 600; ++It)
	{
		LastChange = 0.f;
		for (int32 IY = 1; IY < BlendY - 1; ++IY)
		{
			for (int32 IX = 1; IX < BlendX - 1; ++IX)
			{
				const int32 K = IY * BlendX + IX;
				if (Fixed[K]) continue;
				const float Avg = 0.25f * (BlendDelta[K - 1] + BlendDelta[K + 1] + BlendDelta[K - BlendX] + BlendDelta[K + BlendX]);
				const float Change = 1.85f * (Avg - BlendDelta[K]);
				BlendDelta[K] += Change;
				LastChange = FMath::Max(LastChange, FMath::Abs(Change));
			}
		}
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours: terrain blend field %dx%d relaxed in %.2fs (last change %.2f cm)"), BlendX, BlendY, FPlatformTime::Seconds() - T0, LastChange);
}

float ASHRoad::DriveSide = 1.f;

float ASHRoad::FarHeight(float X, float Y) const
{
	if (FarX < 2 || FarY < 2) return 0.f;
	const float FX = FMath::Clamp((X - FarOrigin.X) / FarCell, 0.f, FarX - 1.001f);
	const float FY = FMath::Clamp((Y - FarOrigin.Y) / FarCell, 0.f, FarY - 1.001f);
	const int32 IX = FMath::FloorToInt(FX), IY = FMath::FloorToInt(FY);
	const float TX = FX - IX, TY = FY - IY;
	auto Bi = [&](const TArray<float>& G)
	{
		const float A = FMath::Lerp(G[IY * FarX + IX], G[IY * FarX + IX + 1], TX);
		const float B = FMath::Lerp(G[(IY + 1) * FarX + IX], G[(IY + 1) * FarX + IX + 1], TX);
		return FMath::Lerp(A, B, TY);
	};
	const float Lat = Bi(FarLat) / 100.f, ZM = Bi(FarZ) / 100.f;
	const FVector2D P(X / 100.f, Y / 100.f);
	const float A = FMath::Abs(Lat);
	float H;
	if (Lat < 0.f)
	{
		// The massif: rises steeply at first, then into ridges and summits 1-2 km above the road.
		H = ZM + 1100.f * (1.f - FMath::Exp(-A / 2200.f)) * (0.7f + 0.6f * Ridged(P / 1700.f));
		H += 40.f * Fbm(P / 300.f) * SmoothStep01(A / 200.f);
	}
	else
	{
		// Down to the basin floor; a lower range closes it off 5-9 km away.
		H = SoftMax(ZM - 0.32f * A, ValleyZ(P), 15.f);
		const float Range = SmoothStep01((A - 4000.f) / 5000.f);
		if (Range > 0.f) H += Range * 800.f * (0.6f + 0.8f * Ridged(P / 2100.f + FVector2D(7.f, 3.f)));
		H += 20.f * Fbm(P / 400.f) * SmoothStep01(A / 300.f);
	}
	return H * 100.f;
}

float ASHRoad::CrossProfile(int32 I, float Lateral, float X, float Y, bool bNoise) const
{
	return SHRoadMath::CrossSection(Lateral, SampleCliff[I], SampleShelf[I], SampleWallH[I], SampleDropH[I])
		+ (bNoise ? Roughness(X, Y, Lateral, SampleCliff[I]) : 0.f);
}

float ASHRoad::Roughness(float X, float Y, float Lateral, float Cliff) const
{
	return SHRoadMath::Roughness(X, Y, Lateral, Cliff);
}

void ASHRoad::Refine(float X, float Y, int32 Index, int32 Radius, int32& OutIndex, float& OutLateral, float& OutAlong, float& OutDist) const
{
	const int32 N = SamplePos.Num();
	const FVector2D P(X, Y);
	float Best = TNumericLimits<float>::Max();
	int32 BestI = FMath::Clamp(Index, 0, N - 1);
	for (int32 I = FMath::Max(0, Index - Radius); I <= FMath::Min(N - 1, Index + Radius); ++I)
	{
		const float D2 = FVector2D::DistSquared(P, FVector2D(SamplePos[I]));
		if (D2 < Best) { Best = D2; BestI = I; }
	}
	// Project onto the better adjacent segment; past either end, onto the road's extension.
	OutIndex = BestI;
	OutDist = FMath::Sqrt(Best);
	OutLateral = FVector2D::DotProduct(P - FVector2D(SamplePos[BestI]), FVector2D(SampleRight[BestI]));
	OutAlong = BestI * Step;
	float BestPerp = TNumericLimits<float>::Max();
	for (int32 Side = -1; Side <= 0; ++Side)
	{
		const int32 IA = BestI + Side, IB = IA + 1;
		if (IA < 0 || IB >= N) continue;
		const FVector2D A(SamplePos[IA]), B(SamplePos[IB]);
		const FVector2D AB = B - A;
		float T = FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.f);
		const bool bEndA = IA == 0 && T < 0.f, bEndB = IB == N - 1 && T > 1.f;
		const float TC = FMath::Clamp(T, 0.f, 1.f);
		const FVector2D C = A + AB * TC;
		const float Perp = FVector2D::DistSquared(P, C);
		if (Perp < BestPerp)
		{
			BestPerp = Perp;
			const FVector2D Right = FMath::Lerp(FVector2D(SampleRight[IA]), FVector2D(SampleRight[IB]), TC).GetSafeNormal();
			OutLateral = FVector2D::DotProduct(P - (bEndA || bEndB ? A + AB * T : C), Right);
			OutAlong = FMath::Clamp((IA + T) * Step, 0.f, RoadLength);
			OutDist = FMath::Sqrt(Perp);
			OutIndex = TC < 0.5f ? IA : IB;
		}
	}
}

float ASHRoad::NearHeight(float X, float Y, bool bNoise, float& OutDist, float& OutLateral, float& OutCliff, float& OutReach) const
{
	OutDist = 1e9f; OutLateral = 0.f; OutCliff = 0.f; OutReach = 0.f;
	const int32 N = SamplePos.Num();
	if (N < 2 || CellsX == 0) return 0.f;
	const int32 CX = FMath::RoundToInt((X - CellOrigin.X) / CellSize);
	const int32 CY = FMath::RoundToInt((Y - CellOrigin.Y) / CellSize);
	if (CX < 0 || CY < 0 || CX >= CellsX || CY >= CellsY) return 0.f;
	const int32 C1 = CellNearest[CY * CellsX + CX];
	if (C1 < 0) return 0.f;

	auto RoadZAt = [&](float Along)
	{
		const float D = FMath::Clamp(Along / Step, 0.f, N - 1.001f);
		const int32 I = FMath::FloorToInt(D);
		return FMath::Lerp(SamplePos[I].Z, SamplePos[I + 1].Z, D - I);
	};
	// Ground beside one road leg, held above the basin floor.
	auto LegH = [&](int32 Idx, float Lat, float Along)
	{
		float H = RoadZAt(Along) + CrossProfile(Idx, Lat, X, Y, bNoise);
		if (Lat > 0.f) H = SoftMax(H, ValleyZ(FVector2D(X / 100.f, Y / 100.f)) * 100.f, 800.f);
		return H;
	};

	int32 I1; float Lat1, Along1, D1;
	Refine(X, Y, C1, 30, I1, Lat1, Along1, D1);
	const int32 C2 = CellSecond[CY * CellsX + CX];
	if (C2 >= 0)
	{
		int32 I2; float Lat2, Along2, D2;
		Refine(X, Y, C2, 30, I2, Lat2, Along2, D2);
		if (D2 < D1) { I1 = I2; Lat1 = Lat2; Along1 = Along2; D1 = D2; }
	}
	const float RestD = FMath::Abs(Along1 - RestCenter);
	OutDist = D1; OutLateral = Lat1; OutCliff = SampleCliff[I1];
	OutReach = 2400.f + ((Lat1 * DriveSide > 0.f) ? 2100.f * (1.f - SmoothStep01((RestD - RestHalfLength) / 5000.f)) : 0.f);
	if (D1 > OutReach + 1200.f) return 0.f;   // a little past the reach, for the blend field's fixed ring
	float H = LegH(I1, Lat1, Along1);

	// The lay-by and its buildings: a level apron on the near side, faded out past its ends.
	if (Lat1 * DriveSide > 0.f && RestD < RestHalfLength + 5000.f)
	{
		const float RoadZ = RoadZAt(Along1) - 12.f;
		const float Apron = AsphaltHalf + RestMaxWidth + 1200.f;
		const float HR = D1 < Apron ? RoadZ : FMath::Lerp(RoadZ, H, SmoothStep01((D1 - Apron) / 1200.f));
		H = FMath::Lerp(H, HR, 1.f - SmoothStep01((RestD - RestHalfLength) / 5000.f));
	}
	// Under the asphalt and shoulders the ground sits just below the road surface.
	if (D1 < ShoulderOuter + 30.f) H = FMath::Min(H, RoadZAt(Along1) + ProfileZ(Lat1) - 12.f);
	return H;
}

float ASHRoad::TerrainHeight(float X, float Y) const
{
	const float Far = FarHeight(X, Y);
	float D, Lat, Cliff, Reach;
	const float Near = NearHeight(X, Y, true, D, Lat, Cliff, Reach);
	if (D < Reach - 600.f) return Near;

	// Smooth correction relaxed between the road-side ground and the far field.
	float Delta = 0.f;
	if (BlendX > 1 && BlendY > 1)
	{
		const float FX = (X - BlendOrigin.X) / BlendCell, FY = (Y - BlendOrigin.Y) / BlendCell;
		if (FX >= 0.f && FY >= 0.f && FX < BlendX - 1 && FY < BlendY - 1)
		{
			const int32 IX = FMath::FloorToInt(FX), IY = FMath::FloorToInt(FY);
			const float TX = FX - IX, TY = FY - IY;
			const float A = FMath::Lerp(BlendDelta[IY * BlendX + IX], BlendDelta[IY * BlendX + IX + 1], TX);
			const float B = FMath::Lerp(BlendDelta[(IY + 1) * BlendX + IX], BlendDelta[(IY + 1) * BlendX + IX + 1], TX);
			Delta = FMath::Lerp(A, B, TY);
		}
	}
	const float Fade = 1.f - SmoothStep01((D - 30000.f) / 30000.f);   // road-side roughness gives way to the far field's own
	const float Smooth = Far + Delta + (D < 1e8f ? Roughness(X, Y, FMath::Max(D, 1000.f), Cliff) * Fade : 0.f);
	if (D < Reach) return FMath::Lerp(Near, Smooth, SmoothStep01((D - (Reach - 600.f)) / 600.f));
	return Smooth;
}

float ASHRoad::RestStopWidthAt(float Distance) const
{
	const float D = FMath::Abs(Distance - RestCenter);
	if (D >= RestHalfLength) return 0.f;
	const float Full = 5000.f;
	if (D <= Full) return RestMaxWidth;
	return RestMaxWidth * SmoothStep01(1.f - (D - Full) / (RestHalfLength - Full));
}

bool ASHRoad::NeedsGuardrail(int32 I) const
{
	if (!SampleCliff.IsValidIndex(I)) return false;
	const float D = I * Step;
	if (RestStopWidthAt(D) > 0.f || FMath::Abs(D - RestCenter) < RestHalfLength + 1500.f) return false;
	return SampleCliff[I] + 0.8f * SampleShelf[I] > 0.45f;
}

// ---------------------------------------------------------------------------------------------
// Road surface

void ASHRoad::BuildRoadMesh()
{
	const int32 N = SamplePos.Num();
	FMeshBuffers Asphalt, Marks, Shoulder, Verge, Pad;

	auto Vertex = [&](int32 I, float Lateral, float Lift) -> FVector
	{
		return SamplePos[I] + SampleRight[I] * Lateral + FVector(0, 0, ProfileZ(Lateral) + Lift);
	};
	auto NormalAt = [&](int32 I, float L0, float L1) -> FVector
	{
		const FVector Across = (Vertex(I, L1, 0) - Vertex(I, L0, 0)).GetSafeNormal();
		const int32 A = FMath::Max(I - 1, 0), B = FMath::Min(I + 1, N - 1);
		const FVector Along = (SamplePos[B] - SamplePos[A]).GetSafeNormal();
		FVector Nrm = FVector::CrossProduct(Along, Across).GetSafeNormal();
		if (Nrm.Z < 0) Nrm = -Nrm;
		return Nrm;
	};

	// A continuous strip along the road between two lateral offsets.
	auto Strip = [&](FMeshBuffers& B, float L0, float L1, float Lift, TFunctionRef<bool(int32)> Include)
	{
		for (int32 I = 0; I + 1 < N; ++I)
		{
			if (!Include(I)) continue;
			const int32 J = I + 1;
			const int32 A = B.Add(Vertex(I, L0, Lift), NormalAt(I, L0, L1));
			const int32 Bv = B.Add(Vertex(I, L1, Lift), NormalAt(I, L0, L1));
			const int32 C = B.Add(Vertex(J, L0, Lift), NormalAt(J, L0, L1));
			const int32 D = B.Add(Vertex(J, L1, Lift), NormalAt(J, L0, L1));
			B.Quad(A, Bv, C, D);
		}
	};
	auto All = [](int32) { return true; };

	Strip(Asphalt, -AsphaltHalf, 0.f, 0.f, All);
	Strip(Asphalt, 0.f, AsphaltHalf, 0.f, All);

	Strip(Marks, -LaneWidth, -LaneWidth + 15.f, 1.2f, All);            // left edge line
	Strip(Marks, LaneWidth - 15.f, LaneWidth, 1.2f, All);              // right edge line
	// Centre line: dashed, but a solid double line through the blind bends of the ledges.
	TArray<bool> NoPassing; NoPassing.SetNum(N);
	for (int32 I = 0; I < N; ++I)
	{
		float M = 0.f;
		for (int32 K = -10; K <= 10; ++K) M = FMath::Max(M, FMath::Abs(SampleCurvature[FMath::Clamp(I + K, 0, N - 1)]));
		NoPassing[I] = M > 1.f / 75.f || (CliffAt(I) > 0.5f && M > 1.f / 140.f);
	}
	Strip(Marks, -6.f, 6.f, 1.2f, [&](int32 I) { return !NoPassing[I] && I % 3 == 0; });
	Strip(Marks, -17.f, -7.f, 1.2f, [&](int32 I) { return NoPassing[I]; });
	Strip(Marks, 7.f, 17.f, 1.2f, [&](int32 I) { return NoPassing[I]; });

	// Stop lines across the road at the time controls.
	for (float D : {StartTC, FinishTC})
	{
		const int32 I = FMath::Clamp(FMath::RoundToInt(D / Step), 0, N - 1);
		const FVector T = SampleTangent[I];
		const FVector R = SampleRight[I];
		const FVector C = SamplePos[I] + FVector(0, 0, 4.5f);
		const int32 A = Marks.Add(C - R * AsphaltHalf, FVector::UpVector);
		const int32 B = Marks.Add(C + R * AsphaltHalf, FVector::UpVector);
		const int32 Cc = Marks.Add(C - R * AsphaltHalf + T * 45.f, FVector::UpVector);
		const int32 Dd = Marks.Add(C + R * AsphaltHalf + T * 45.f, FVector::UpVector);
		Marks.Quad(A, B, Cc, Dd);
	}

	Strip(Shoulder, -ShoulderOuter, -AsphaltHalf, 0.f, All);
	Strip(Shoulder, AsphaltHalf, ShoulderOuter, 0.f, All);

	// Lay-by pad, flat, on the near side of the road.
	for (int32 I = 0; I + 1 < N; ++I)
	{
		const int32 J = I + 1;
		const float W0 = RestStopWidthAt(I * Step), W1 = RestStopWidthAt(J * Step);
		if (W0 <= 1.f && W1 <= 1.f) continue;
		auto PadV = [&](int32 K, float Lat) { return SamplePos[K] + SampleRight[K] * Lat + FVector(0, 0, 1.5f); };
		const float Inner = DriveSide * (AsphaltHalf - 6.f);
		const float Outer0 = DriveSide * (AsphaltHalf + W0), Outer1 = DriveSide * (AsphaltHalf + W1);
		const int32 A = Pad.Add(PadV(I, FMath::Min(Inner, Outer0)), FVector::UpVector);
		const int32 B = Pad.Add(PadV(I, FMath::Max(Inner, Outer0)), FVector::UpVector);
		const int32 C = Pad.Add(PadV(J, FMath::Min(Inner, Outer1)), FVector::UpVector);
		const int32 D = Pad.Add(PadV(J, FMath::Max(Inner, Outer1)), FVector::UpVector);
		Pad.Quad(A, B, C, D);
	}

	auto Commit = [&](int32 Section, FMeshBuffers& B, const FLinearColor& Color)
	{
		RoadMesh->CreateMeshSection_LinearColor(Section, B.V, B.T, B.N, B.UV, B.C, B.Tan, true);
		RoadMesh->SetMaterial(Section, Section == 1 ? SHAssets::Lit(this, Color) : SHAssets::Surface(this, Color));
	};
	Commit(0, Asphalt, FLinearColor(0.030f, 0.030f, 0.032f));
	Commit(1, Marks, FLinearColor(0.80f, 0.80f, 0.74f));
	Commit(2, Shoulder, FLinearColor(0.085f, 0.075f, 0.065f));
	Commit(4, Pad, FLinearColor(0.040f, 0.040f, 0.042f));
}

// ---------------------------------------------------------------------------------------------
// Terrain meshes: the distant mountains beyond the Landscape (and the whole ground without one)

void ASHRoad::BuildTerrainMeshes()
{
	UMaterialInterface* GroundMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Ground.M_SH_Ground"));
	if (!GroundMat) GroundMat = SHAssets::Lit(this, FLinearColor(0.022f, 0.032f, 0.016f));
	SHAssets::KeepTexturesResident(GroundMat);   // the runtime mesh beyond the Landscape

	auto Grid = [&](int32 Section, FVector2D Origin, float Cell, int32 NX, int32 NY, bool bSink, bool bCollision)
	{
		TArray<float> Z;
		Z.SetNum(NX * NY);
		const FVector2D InMin = TerrainMin + FVector2D(Cell * 1.5f), InMax = TerrainMax - FVector2D(Cell * 1.5f);
		ParallelFor(NY, [&](int32 IY)
		{
			for (int32 IX = 0; IX < NX; ++IX)
			{
				const FVector2D P = Origin + FVector2D(IX, IY) * Cell;
				float H = TerrainHeight(P.X, P.Y);
				// Under the Landscape the far mesh sinks out of sight; along its edge it tucks slightly below.
				if (bSink && P.X > TerrainMin.X && P.X < TerrainMax.X && P.Y > TerrainMin.Y && P.Y < TerrainMax.Y)
				{
					H -= (P.X > InMin.X && P.X < InMax.X && P.Y > InMin.Y && P.Y < InMax.Y) ? 8000.f : 150.f;
				}
				Z[IY * NX + IX] = H;
			}
		});
		FMeshBuffers B;
		B.V.Reserve(NX * NY);
		for (int32 IY = 0; IY < NY; ++IY)
		{
			for (int32 IX = 0; IX < NX; ++IX)
			{
				const float ZL = Z[IY * NX + FMath::Max(IX - 1, 0)], ZR = Z[IY * NX + FMath::Min(IX + 1, NX - 1)];
				const float ZD = Z[FMath::Max(IY - 1, 0) * NX + IX], ZU = Z[FMath::Min(IY + 1, NY - 1) * NX + IX];
				const FVector Nrm = FVector(ZL - ZR, ZD - ZU, 2.f * Cell).GetSafeNormal();
				B.Add(FVector(Origin.X + IX * Cell, Origin.Y + IY * Cell, Z[IY * NX + IX]), Nrm);
			}
		}
		for (int32 IY = 0; IY < NY - 1; ++IY)
		{
			for (int32 IX = 0; IX < NX - 1; ++IX)
			{
				// "L" = this column, "R" = +Y neighbour, "1" = +X neighbour (see FMeshBuffers::Quad winding).
				B.Quad(IY * NX + IX, (IY + 1) * NX + IX, IY * NX + IX + 1, (IY + 1) * NX + IX + 1);
			}
		}
		TerrainMesh->CreateMeshSection_LinearColor(Section, B.V, B.T, B.N, B.UV, B.C, B.Tan, bCollision);
		TerrainMesh->SetMaterial(Section, GroundMat);
	};

	// Distant mountains: 60 m cells out to 12 km past the Landscape, the grid aligned to its edges.
	const float FarCellSize = 6000.f;
	const int32 Ring = 200;
	const int32 NX = FMath::CeilToInt((TerrainMax.X - TerrainMin.X) / FarCellSize) + 2 * Ring + 1;
	const int32 NY = FMath::CeilToInt((TerrainMax.Y - TerrainMin.Y) / FarCellSize) + 2 * Ring + 1;
	Grid(0, TerrainMin - FVector2D(Ring * FarCellSize), FarCellSize, NX, NY, true, false);
	TerrainMesh->SetCastShadow(false);

	if (!bHasLandscape)
	{
		// No Landscape in this level: a 10 m terrain mesh with collision in its place.
		const float Cell = 1000.f;
		Grid(1, TerrainMin, Cell, FMath::CeilToInt((TerrainMax.X - TerrainMin.X) / Cell) + 1, FMath::CeilToInt((TerrainMax.Y - TerrainMin.Y) / Cell) + 1, false, true);
	}
	else
	{
		TerrainMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
}

// ---------------------------------------------------------------------------------------------
// Forest

void ASHRoad::BuildTrees()
{
	auto MakeISM = [&](UStaticMesh* Mesh, const FLinearColor& Color, bool bCollide) -> UInstancedStaticMeshComponent*
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this);
		C->SetStaticMesh(Mesh);
		C->SetMaterial(0, SHAssets::Lit(this, Color));
		C->SetupAttachment(Root);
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
		C->RegisterComponent();
		AddInstanceComponent(C);
		return C;
	};
	// Real trees from the Procedural Vegetation Editor presets, generated into the project by
	// Scripts/sh_build_vegetation.py. Without them, fall back to cylinder-and-cone trees.
	auto LoadVeg = [](const TCHAR* Name) { return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Game/Environment/Vegetation/%s.%s"), Name, Name)); };
	UStaticMesh* ConiferMesh = LoadVeg(TEXT("SM_PVE_Conifer"));
	UStaticMesh* BroadleafMesh = LoadVeg(TEXT("SM_PVE_Deciduous"));
	UStaticMesh* ShrubMesh = LoadVeg(TEXT("SM_PVE_Shrub"));
	UStaticMesh* PlantMesh = LoadVeg(TEXT("SM_PVE_Plant"));
	const bool bReal = ConiferMesh != nullptr;
	auto MakeVegISM = [&](UStaticMesh* Mesh, bool bShadow) -> UInstancedStaticMeshComponent*
	{
		if (!Mesh) return nullptr;
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this);
		C->SetStaticMesh(Mesh);
		C->SetupAttachment(Root);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(bShadow);
		// Wind sway only up close, and shadows that ignore it: swaying foliage would re-render the
		// virtual shadow maps of the whole forest every frame.
		C->SetWorldPositionOffsetDisableDistance(4000);
		C->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;
		C->RegisterComponent();
		AddInstanceComponent(C);
		return C;
	};
	auto MeshHeight = [](UStaticMesh* Mesh) { return Mesh ? FMath::Max(Mesh->GetBoundingBox().GetSize().Z, 1.f) : 1.f; };
	const float ConiferH = MeshHeight(ConiferMesh), BroadleafH = MeshHeight(BroadleafMesh), ShrubH = MeshHeight(ShrubMesh), PlantH = MeshHeight(PlantMesh);

	TrunksNear = MakeISM(SHAssets::Cylinder(), FLinearColor(0.045f, 0.033f, 0.022f), true);
	if (bReal)
	{
		TrunksNear->SetHiddenInGame(true);   // collision only; the visible trunk is the tree mesh
		TrunksNear->SetCastShadow(false);
		TreesConifer = MakeVegISM(ConiferMesh, true);
		TreesBroadleaf = MakeVegISM(BroadleafMesh, true);
		Shrubs = MakeVegISM(ShrubMesh, true);
		Plants = MakeVegISM(PlantMesh, false);
		if (Plants) Plants->SetCullDistances(5000, 7000);
		if (Shrubs) Shrubs->SetCullDistances(15000, 20000);
	}
	else
	{
		TrunksFar = MakeISM(SHAssets::Cylinder(), FLinearColor(0.045f, 0.033f, 0.022f), false);
		Crowns = MakeISM(SHAssets::Cone(), FLinearColor(0.012f, 0.030f, 0.016f), false);
	}

	FRandomStream Rng(2317);
	const int32 N = SamplePos.Num();
	float BroadleafShare = 0.2f;   // share of broadleaf trees: a few in the pine forest, more on the open slopes
	auto BaseZ = [](UStaticMesh* Mesh) { return Mesh ? float(Mesh->GetBoundingBox().Min.Z) : 0.f; };
	auto Slope = [&](float X, float Y)
	{
		const float DX = TerrainHeight(X + 150.f, Y) - TerrainHeight(X - 150.f, Y);
		const float DY = TerrainHeight(X, Y + 150.f) - TerrainHeight(X, Y - 150.f);
		return FMath::Sqrt(DX * DX + DY * DY) / 300.f;
	};
	// Keep the lay-by, the time controls and the closed-road barriers clear.
	auto Clear = [&](float Along, float Dist, float Pad)
	{
		if (FMath::Abs(Along - RestCenter) < RestHalfLength + 1000.f + Pad && Dist < 4500.f + Pad) return false;
		for (float D : {StartTC, FinishTC}) if (FMath::Abs(Along - D) < 2500.f + Pad && Dist < 2500.f + Pad) return false;
		if ((Along < 3000.f || Along > RoadLength - 3000.f) && Dist < 1500.f) return false;
		return true;
	};

	auto PlaceTree = [&](float X, float Y, float MinRoadDist) -> bool
	{
		if (X < TerrainMin.X || X > TerrainMax.X || Y < TerrainMin.Y || Y > TerrainMax.Y) return false;
		const int32 CX = FMath::RoundToInt((X - CellOrigin.X) / CellSize), CY = FMath::RoundToInt((Y - CellOrigin.Y) / CellSize);
		float D = 1e9f;
		if (CX >= 0 && CY >= 0 && CX < CellsX && CY < CellsY && CellNearest[CY * CellsX + CX] >= 0)
		{
			int32 Idx; float Lat, Along;
			Refine(X, Y, CellNearest[CY * CellsX + CX], 8, Idx, Lat, Along, D);
			if (D < MinRoadDist || !Clear(Along, D, 0.f)) return false;
		}
		if (Slope(X, Y) > 0.95f) return false;   // bare rock
		const float Ground = TerrainHeight(X, Y);
		if (bReal)
		{
			const bool bBroad = TreesBroadleaf && Rng.FRand() < BroadleafShare;
			const float Target = bBroad ? Rng.FRandRange(1000.f, 1700.f) : Rng.FRandRange(1300.f, 2500.f);
			const float S = Target / (bBroad ? BroadleafH : ConiferH);
			const FRotator R(Rng.FRandRange(-2.f, 2.f), Rng.FRandRange(0.f, 360.f), Rng.FRandRange(-2.f, 2.f));
			(bBroad ? TreesBroadleaf : TreesConifer)->AddInstance(FTransform(R, FVector(X, Y, Ground - 25.f - BaseZ(bBroad ? BroadleafMesh : ConiferMesh) * S), FVector(S)), true);
			if (D < 4500.f)
			{
				const float TrunkR = Target * 0.016f;
				TrunksNear->AddInstance(FTransform(FRotator::ZeroRotator, FVector(X, Y, Ground + 200.f), FVector(TrunkR * 2 / 100.f, TrunkR * 2 / 100.f, 4.f)), true);
			}
			return true;
		}
		const float TrunkH = Rng.FRandRange(260.f, 450.f);
		const float CrownH = Rng.FRandRange(700.f, 1350.f);
		const float CrownR = Rng.FRandRange(170.f, 320.f);
		const float TrunkR = Rng.FRandRange(22.f, 34.f);
		const FTransform TrunkXf(FRotator(0, Rng.FRandRange(0.f, 360.f), 0), FVector(X, Y, Ground + TrunkH * 0.5f - 40.f), FVector(TrunkR * 2 / 100.f, TrunkR * 2 / 100.f, TrunkH / 100.f));
		(D < 4500.f ? TrunksNear : TrunksFar)->AddInstance(TrunkXf, true);
		const FTransform CrownXf(FRotator(0, Rng.FRandRange(0.f, 360.f), 0), FVector(X, Y, Ground + TrunkH * 0.55f + CrownH * 0.5f), FVector(CrownR * 2 / 100.f, CrownR * 2 / 100.f, CrownH / 100.f));
		Crowns->AddInstance(CrownXf, true);
		return true;
	};

	// Test: -shnoveg=<letters> leaves out the roadside rows (n), the forest beyond (f), plants (p), shrubs (s).
	FString NoVeg;
	FParse::Value(FCommandLine::Get(), TEXT("shnoveg="), NoVeg);
	// Density along the road: dense forest, a wooded mountainside, a few trees clinging to the ledges.
	auto Density = [&](int32 I) { return 0.80f * (1.f - SampleCliff[I] - SampleShelf[I]) + 0.55f * SampleShelf[I] + 0.12f * SampleCliff[I]; };

	for (int32 I = 0; I < N; ++I)
	{
		const float Dens = Density(I);
		BroadleafShare = Dens > 0.6f ? 0.10f : 0.35f;
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			// First row close to the verge, more rows behind it, thinner: rasterizing close-up foliage is most of
			// the GPU's frame in the forest, and the rows behind the verge are mostly beyond the headlights.
			for (int32 Row = 0; Row < 4; ++Row)
			{
				if (Rng.FRand() > Dens * (Row == 0 ? 0.6f : 0.45f)) continue;
				const float MinLat = Row == 0 ? (Dens > 0.6f ? 860.f : 1000.f) : 1200.f + Row * 700.f;
				const float Lat = Side * Rng.FRandRange(MinLat, MinLat + 900.f);
				const FVector P = SamplePos[I] + SampleTangent[I] * Rng.FRandRange(0.f, Step) + SampleRight[I] * Lat;
				if (!NoVeg.Contains(TEXT("n"))) PlaceTree(P.X, P.Y, 740.f);
			}
		}
	}

	// Forest across the rest of the Landscape: dense on the lower slopes, thinning towards the tops and on the basin floor.
	BroadleafShare = 0.25f;
	for (int32 K = 0; K < 11000; ++K)
	{
		const float X = Rng.FRandRange(TerrainMin.X, TerrainMax.X);
		const float Y = Rng.FRandRange(TerrainMin.Y, TerrainMax.Y);
		const float Noise = Fbm(FVector2D(X, Y) / 40000.f);
		if (Noise < -0.25f) continue;
		if (!NoVeg.Contains(TEXT("f"))) PlaceTree(X, Y, 2600.f);
	}
	// Undergrowth: shrubs and low plants along the verges and under the trees.
	if (bReal)
	{
		auto PlaceLow = [&](UInstancedStaticMeshComponent* C, float MeshH, int32 I, float Lat, float MinH, float MaxH)
		{
			if (!C || NoVeg.Contains(C == Plants ? TEXT("p") : TEXT("s"))) return;
			const FVector P = SamplePos[I] + SampleTangent[I] * Rng.FRandRange(0.f, Step) + SampleRight[I] * Lat;
			if (!Clear(I * Step, FMath::Abs(Lat), -1000.f) || Slope(P.X, P.Y) > 1.2f) return;
			const float S = Rng.FRandRange(MinH, MaxH) / MeshH;
			C->AddInstance(FTransform(FRotator(0, Rng.FRandRange(0.f, 360.f), 0), FVector(P.X, P.Y, TerrainHeight(P.X, P.Y) - 5.f - BaseZ(C->GetStaticMesh()) * S), FVector(S)), true);
		};
		for (int32 I = 0; I < N; ++I)
		{
			const float Dens = Density(I);
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const float MinLat = (Side == -1 && SampleCliff[I] > 0.5f) ? 700.f : 820.f;
				for (int32 K = 0; K < 3; ++K)
				{
					if (Rng.FRand() < 0.35f + Dens * 0.6f) PlaceLow(Plants, PlantH, I, Side * Rng.FRandRange(MinLat, 3500.f), 40.f, 110.f);
				}
				if (Rng.FRand() < 0.15f + Dens * 0.5f) PlaceLow(Shrubs, ShrubH, I, Side * Rng.FRandRange(950.f, 3000.f), 120.f, 300.f);
			}
		}
	}
	const int32 NumTrees = bReal ? TreesConifer->GetInstanceCount() + (TreesBroadleaf ? TreesBroadleaf->GetInstanceCount() : 0) : Crowns->GetInstanceCount();
	UE_LOG(LogTemp, Log, TEXT("SmallHours: %d trees (%d with collision), real=%d, shrubs %d, plants %d"), NumTrees, TrunksNear->GetInstanceCount(), bReal ? 1 : 0,
		Shrubs ? Shrubs->GetInstanceCount() : 0, Plants ? Plants->GetInstanceCount() : 0);
}

// ---------------------------------------------------------------------------------------------
// Rock: boulders along the ledges (the PCG plugin's sample boulder), breaking up the rock faces

void ASHRoad::BuildRocks()
{
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/PCG/SampleContent/SimpleForest/Meshes/PCG_Boulder_02.PCG_Boulder_02"));
	if (!Mesh) { UE_LOG(LogTemp, Warning, TEXT("SmallHours: no boulder mesh, ledges have bare rock only")); return; }
	auto Make = [&](bool bSolid)
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this);
		C->SetStaticMesh(Mesh);
		C->SetupAttachment(Root);
		if (bSolid)
		{
			C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			C->SetCollisionObjectType(ECC_WorldDynamic);
			C->SetCollisionResponseToAllChannels(ECR_Block);
		}
		else
		{
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		C->RegisterComponent();
		AddInstanceComponent(C);
		return C;
	};
	Boulders = Make(false);
	BouldersSolid = Make(true);
	// Dressed in the ground material: rock on the steep sides, moss settling on the tops.
	if (UMaterialInterface* Ground = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Ground.M_SH_Ground")))
	{
		Boulders->SetMaterial(0, Ground);
		BouldersSolid->SetMaterial(0, Ground);
	}
	const FBox B = Mesh->GetBoundingBox();
	const float MeshSize = FMath::Max3(float(B.GetSize().X), float(B.GetSize().Y), 1.f);

	FRandomStream Rng(911);
	const int32 N = SamplePos.Num();
	auto Place = [&](int32 I, float Lat, float Size, float Sink)
	{
		if (FMath::Abs(I * Step - RestCenter) < RestHalfLength + 2000.f && Lat * DriveSide > 0.f) return;
		const FVector P = SamplePos[I] + SampleTangent[I] * Rng.FRandRange(0.f, Step) + SampleRight[I] * Lat;
		const float S = Size / MeshSize;
		const FRotator R(Rng.FRandRange(-25.f, 25.f), Rng.FRandRange(0.f, 360.f), Rng.FRandRange(-25.f, 25.f));
		const FVector Loc(P.X, P.Y, TerrainHeight(P.X, P.Y) - B.Min.Z * S - Sink * Size);
		(FMath::Abs(Lat) < 1500.f ? BouldersSolid : Boulders)->AddInstance(FTransform(R, Loc, FVector(S, S, S * Rng.FRandRange(0.6f, 1.0f))), true);
	};
	for (int32 I = 0; I < N; ++I)
	{
		const float C = SampleCliff[I], F = FMath::Max(0.f, 1.f - SampleCliff[I] - SampleShelf[I]);
		const float Ww = 0.3f * SampleWallH[I] + 3.f;
		if (Rng.FRand() < 0.22f * C) Place(I, -Rng.FRandRange(820.f, 950.f), Rng.FRandRange(90.f, 220.f), 0.25f);             // fallen rock at the foot of the cut
		if (Rng.FRand() < 0.40f * C) Place(I, -Rng.FRandRange(950.f, (7.f + Ww) * 100.f), Rng.FRandRange(350.f, 900.f), 0.35f); // the face itself
		if (Rng.FRand() < 0.20f * C) Place(I, -Rng.FRandRange(2000.f, 6000.f), Rng.FRandRange(300.f, 1000.f), 0.3f);           // crags above
		if (Rng.FRand() < 0.30f * C) Place(I, Rng.FRandRange(1100.f, 3500.f), Rng.FRandRange(200.f, 700.f), 0.3f);              // below the drop
		if (Rng.FRand() < 0.04f * F) Place(I, (Rng.FRand() < 0.5f ? -1.f : 1.f) * Rng.FRandRange(1000.f, 4000.f), Rng.FRandRange(80.f, 250.f), 0.3f);
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours: %d boulders (%d solid)"), Boulders->GetInstanceCount() + BouldersSolid->GetInstanceCount(), BouldersSolid->GetInstanceCount());
}

// ---------------------------------------------------------------------------------------------
// Posts, reflectors, chevrons, guardrails

void ASHRoad::BuildRoadFurniture()
{
	auto MakeISM = [&](UStaticMesh* Mesh, UMaterialInterface* Mat) -> UInstancedStaticMeshComponent*
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this);
		C->SetStaticMesh(Mesh);
		C->SetMaterial(0, Mat);
		C->SetupAttachment(Root);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(false);
		C->RegisterComponent();
		AddInstanceComponent(C);
		return C;
	};
	Posts = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.55f, 0.55f, 0.52f)));
	// Reflectors are bright, saturated, lit surfaces: they light up in the headlights and stay readable
	// when the fatigue darkening crushes everything else.
	ReflectorsRed = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(1.f, 0.05f, 0.02f)));
	ReflectorsWhite = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(1.f, 0.95f, 0.85f)));
	Chevrons = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.75f, 0.75f, 0.70f)));
	RailBeams = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.30f, 0.31f, 0.32f)));
	RailPosts = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.22f, 0.22f, 0.23f)));
	RailBeams->SetCastShadow(true);
	// Hidden collision for everything solid along the road edge, so the crash predictor sees it.
	Barriers = MakeISM(SHAssets::Cube(), SHAssets::Lit(this, FLinearColor::Black));
	Barriers->SetHiddenInGame(true);
	Barriers->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Barriers->SetCollisionObjectType(ECC_WorldDynamic);
	Barriers->SetCollisionResponseToAllChannels(ECR_Block);

	const int32 N = SamplePos.Num();
	auto YawOf = [&](int32 I) { return FMath::RadiansToDegrees(FMath::Atan2(SampleTangent[I].Y, SampleTangent[I].X)); };
	auto NearTC = [&](float D, float R) { return FMath::Abs(D - StartTC) < R || FMath::Abs(D - FinishTC) < R || D < 4000.f || D > RoadLength - 4000.f; };

	for (int32 I = 0; I < N; I += 12)
	{
		const float D = I * Step;
		if (NearTC(D, 2000.f)) continue;
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			if (Side == DriveSide && RestStopWidthAt(D) > 0.f) continue;
			if (Side == 1 && NeedsGuardrail(I)) continue;   // the guardrail carries the reflectors here
			const float Lat = Side * 600.f;
			const FVector Base = SamplePos[I] + SampleRight[I] * Lat + FVector(0, 0, ProfileZ(Lat));
			Posts->AddInstance(FTransform(FRotator(0, YawOf(I), 0), Base + FVector(0, 0, 45.f), FVector(0.1f, 0.1f, 1.f)), true);
			const FVector R = Base + FVector(0, 0, 80.f) - SampleTangent[I] * 5.5f;
			(Side == DriveSide ? ReflectorsRed : ReflectorsWhite)->AddInstance(FTransform(FRotator(0, YawOf(I), 0), R, FVector(0.02f, 0.07f, 0.14f)), true);
		}
	}

	// Guardrail along the valley side of the ledges and the wooded drops: posts every 4 m, a steel beam between them.
	int32 RailSegments = 0;
	for (int32 I = 0; I + 1 < N; ++I)
	{
		if (!NeedsGuardrail(I) || NearTC(I * Step, 3000.f)) continue;
		auto At = [&](int32 K, float Up) { return SamplePos[K] + SampleRight[K] * GuardrailLat + FVector(0, 0, ProfileZ(GuardrailLat) + Up); };
		RailPosts->AddInstance(FTransform(FRotator(0, YawOf(I), 0), At(I, 35.f) + SampleRight[I] * 12.f, FVector(0.10f, 0.14f, 0.95f)), true);
		if (!NeedsGuardrail(I + 1)) continue;
		const FVector A = At(I, 70.f), B = At(I + 1, 70.f);
		const FVector Dir = B - A;
		const FRotator Rot = Dir.Rotation();
		RailBeams->AddInstance(FTransform(Rot, (A + B) * 0.5f, FVector(Dir.Size() / 100.f + 0.02f, 0.05f, 0.32f)), true);
		Barriers->AddInstance(FTransform(Rot, (A + B) * 0.5f + SampleRight[I] * 15.f - FVector(0, 0, 10.f), FVector(Dir.Size() / 100.f + 0.05f, 0.3f, 1.4f)), true);
		if (I % 12 == 0)
		{
			(DriveSide > 0.f ? ReflectorsRed : ReflectorsWhite)->AddInstance(FTransform(FRotator(0, YawOf(I), 0), A + FVector(0, 0, 2.f) - SampleRight[I] * 4.f, FVector(0.02f, 0.07f, 0.10f)), true);
		}
		++RailSegments;
	}

	// The rock cut on the mountain side of the ledges is solid too.
	for (int32 I = 0; I + 1 < N; ++I)
	{
		if (SampleCliff[I] < 0.5f || SampleWallH[I] < 8.f) continue;
		const FVector A = SamplePos[I] - SampleRight[I] * 820.f, B = SamplePos[I + 1] - SampleRight[I + 1] * 820.f;
		const FVector Dir = B - A;
		Barriers->AddInstance(FTransform(Dir.Rotation(), (A + B) * 0.5f + FVector(0, 0, 150.f), FVector(Dir.Size() / 100.f + 0.05f, 0.6f, 4.f)), true);
	}

	// Chevron boards on the outside of tight bends.
	for (int32 I = 0; I < N; I += 5)
	{
		const float K = SampleCurvature[I];
		if (FMath::Abs(K) < 1.f / 190.f || NearTC(I * Step, 2000.f)) continue;
		const float Lat = -FMath::Sign(K) * (K > 0.f && SampleCliff[I] > 0.5f ? 660.f : 720.f);
		const FVector Base = SamplePos[I] + SampleRight[I] * Lat + FVector(0, 0, ProfileZ(Lat));
		Posts->AddInstance(FTransform(FRotator(0, YawOf(I), 0), Base + FVector(0, 0, 60.f), FVector(0.08f, 0.08f, 1.3f)), true);
		Chevrons->AddInstance(FTransform(FRotator(0, YawOf(I), 0), Base + FVector(0, 0, 135.f) - SampleTangent[I] * 6.f, FVector(0.04f, 0.9f, 0.6f)), true);
	}

	// Lights of farms and a village far down on the basin floor, seen from the ledges.
	ValleyLights = MakeISM(SHAssets::Sphere(), SHAssets::Emissive(this, FLinearColor(30.f, 14.f, 4.f)));
	FRandomStream Rng(77);
	int32 Lights = 0;
	for (const float SM : {2300.f, 2900.f, 3300.f, 5000.f, 5500.f, 6000.f})
	{
		const int32 I = FMath::Clamp(FMath::RoundToInt(SM * 100.f / Step), 0, N - 1);
		const FVector Centre = SamplePos[I] + SampleRight[I] * Rng.FRandRange(150000.f, 420000.f);
		const int32 Count = Rng.RandRange(3, 14);
		for (int32 K = 0; K < Count; ++K)
		{
			const FVector P = Centre + FVector(Rng.FRandRange(-18000.f, 18000.f), Rng.FRandRange(-18000.f, 18000.f), 0.f);
			ValleyLights->AddInstance(FTransform(FRotator::ZeroRotator, FVector(P.X, P.Y, TerrainHeight(P.X, P.Y) + 350.f), FVector(2.5f)), true);
			++Lights;
		}
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours: %d guardrail segments, %d valley lights"), RailSegments, Lights);
}

// ---------------------------------------------------------------------------------------------
// Lay-by with coffee and fuel

void ASHRoad::BuildRestStop()
{
	const float Yaw = YawAt(RestCenter);
	const FRotator Rot(0, Yaw, 0);
	// The layout below is written for a lay-by on the left (negative lateral); M mirrors it to the near side.
	const float M = -DriveSide;
	auto At = [&](float Along, float Lat, float Up) { return LocationAt(RestCenter + Along, Lat * M) + FVector(0, 0, Up); };
	const float PadEdge = -(AsphaltHalf + RestMaxWidth);

	// Kiosk.
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.30f, 0.28f, 0.24f)),
		At(1200.f, PadEdge - 350.f, 110.f), FVector(1000.f, 600.f, 460.f), Rot, true);
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.05f, 0.05f, 0.05f)),
		At(1200.f, PadEdge - 250.f, 345.f), FVector(1200.f, 900.f, 30.f), Rot);
	// Warm window and door facing the road.
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Emissive(this, FLinearColor(3.0f, 1.6f, 0.6f)),
		At(900.f, PadEdge - 48.f, 160.f), FVector(400.f, 4.f, 120.f), Rot);
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Emissive(this, FLinearColor(1.2f, 0.7f, 0.3f)),
		At(1500.f, PadEdge - 48.f, 110.f), FVector(110.f, 4.f, 210.f), Rot);
	{
		UPointLightComponent* Inside = NewObject<UPointLightComponent>(this);
		Inside->SetupAttachment(Root);
		Inside->SetWorldLocation(At(900.f, PadEdge + 150.f, 150.f));
		Inside->SetIntensityUnits(ELightUnits::Candelas);
		Inside->SetIntensity(60.f);
		Inside->SetLightColor(FLinearColor(1.f, 0.6f, 0.3f));
		Inside->SetAttenuationRadius(1500.f);
		Inside->SetCastShadows(false);
		Inside->RegisterComponent();
		AddInstanceComponent(Inside);
	}
	// Sign on the roof.
	{
		UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(this);
		Sign->SetupAttachment(Root);
		Sign->SetWorldLocation(At(1200.f, PadEdge - 40.f, 395.f));
		Sign->SetWorldRotation(FRotator(0, Yaw + 90.f * M, 0));   // face the road
		Sign->SetText(FText::FromString(TEXT("COFFEE  ·  FUEL  ·  OPEN ALL NIGHT")));
		Sign->SetHorizontalAlignment(EHTA_Center);
		Sign->SetVerticalAlignment(EVRTA_TextCenter);
		Sign->SetWorldSize(42.f);
		Sign->SetMaterial(0, SHAssets::UnlitText());
		Sign->SetTextRenderColor(FColor(255, 150, 60));
		Sign->RegisterComponent();
		AddInstanceComponent(Sign);
	}

	// Fuel pump.
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.35f, 0.04f, 0.03f)),
		At(-300.f, PadEdge + 120.f, 85.f), FVector(60.f, 45.f, 170.f), Rot, true);
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Emissive(this, FLinearColor(0.2f, 1.2f, 0.4f)),
		At(-300.f, PadEdge + 144.f, 135.f), FVector(30.f, 2.f, 14.f), Rot);

	// Two sodium lamps.
	for (float Along : {-3200.f, 2600.f})
	{
		const FVector Foot = At(Along, PadEdge + 60.f, 0.f);
		SHAssets::AddShape(this, Root, SHAssets::Cylinder(), SHAssets::Lit(this, FLinearColor(0.2f, 0.2f, 0.2f)),
			Foot + FVector(0, 0, 375.f), FVector(16.f, 16.f, 750.f), Rot, true);
		const FVector Head = At(Along, PadEdge + 260.f, 745.f);
		SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.1f, 0.1f, 0.1f)),
			At(Along, PadEdge + 160.f, 750.f), FVector(30.f, 240.f, 12.f), Rot);
		SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Emissive(this, FLinearColor(8.f, 3.2f, 0.6f)),
			Head, FVector(50.f, 24.f, 4.f), Rot);

		USpotLightComponent* Lamp = NewObject<USpotLightComponent>(this);
		Lamp->SetupAttachment(Root);
		Lamp->SetWorldLocation(Head - FVector(0, 0, 10.f));
		Lamp->SetWorldRotation(FRotator(-90.f, 0, 0));
		Lamp->SetIntensityUnits(ELightUnits::Candelas);
		Lamp->SetIntensity(2200.f);
		Lamp->SetLightColor(FLinearColor(1.f, 0.52f, 0.16f));
		Lamp->SetOuterConeAngle(62.f);
		Lamp->SetInnerConeAngle(25.f);
		Lamp->SetAttenuationRadius(3200.f);
		Lamp->SetCastShadows(true);
		Lamp->SetVolumetricScatteringIntensity(1.5f);
		Lamp->RegisterComponent();
		AddInstanceComponent(Lamp);
	}

	// Advance sign, 300 m before.
	{
		const float D = RestCenter - RestHalfLength - 30000.f;
		const float SYaw = YawAt(D);
		const FVector Board = LocationAt(D, 700.f * DriveSide) + FVector(0, 0, 190.f);
		const FVector Back = FRotator(0, SYaw, 0).Vector();
		SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.02f, 0.08f, 0.35f)), Board, FVector(6.f, 220.f, 120.f), FRotator(0, SYaw, 0));
		SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.4f, 0.4f, 0.4f)), Board - FVector(0, 0, 120.f) + Back * 4.f, FVector(10.f, 10.f, 150.f), FRotator(0, SYaw, 0));
		UTextRenderComponent* Text = NewObject<UTextRenderComponent>(this);
		Text->SetupAttachment(Root);
		Text->SetWorldLocation(Board - Back * 4.f);
		Text->SetWorldRotation(FRotator(0, SYaw + 180.f, 0));
		Text->SetText(FText::FromString(TEXT("LAY-BY  300 m\nCOFFEE  ·  FUEL")));
		Text->SetHorizontalAlignment(EHTA_Center);
		Text->SetVerticalAlignment(EVRTA_TextCenter);
		Text->SetWorldSize(30.f);
		Text->SetTextRenderColor(FColor(235, 235, 235));
		Text->RegisterComponent();
		AddInstanceComponent(Text);
	}
}

// ---------------------------------------------------------------------------------------------
// Time control: a lonely marshal with a lantern

void ASHRoad::BuildTimeControl(float Line, const TCHAR* BoardText)
{
	const float Yaw = YawAt(Line);
	const FRotator Rot(0, Yaw, 0);
	const FVector Fwd = Rot.Vector();
	const float M = -DriveSide;   // layout written for the near side on the left
	auto At = [&](float Along, float Lat, float Up) { return LocationAt(Line + Along, Lat * M) + FVector(0, 0, Up); };

	// Hut.
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.18f, 0.20f, 0.16f)),
		At(-700.f, -1150.f, 90.f), FVector(300.f, 240.f, 320.f), Rot, true);
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Emissive(this, FLinearColor(1.4f, 0.8f, 0.35f)),
		At(-700.f, -1028.f, 150.f), FVector(110.f, 3.f, 70.f), Rot);

	// Marshal: a figure in a dark coat with a lantern held towards the road.
	const FVector Feet = At(-250.f, -640.f, 0.f);
	UMaterialInterface* Coat = SHAssets::Lit(this, FLinearColor(0.06f, 0.06f, 0.07f));
	SHAssets::AddShape(this, Root, SHAssets::Cylinder(), Coat, Feet + FVector(0, 0, 75.f), FVector(48.f, 48.f, 150.f), Rot);
	SHAssets::AddShape(this, Root, SHAssets::Sphere(), SHAssets::Lit(this, FLinearColor(0.35f, 0.25f, 0.2f)), Feet + FVector(0, 0, 166.f), FVector(24.f, 24.f, 28.f), Rot);
	SHAssets::AddShape(this, Root, SHAssets::Cylinder(), SHAssets::Lit(this, FLinearColor(0.9f, 0.45f, 0.05f)), Feet + FVector(0, 0, 110.f), FVector(50.f, 50.f, 14.f), Rot); // hi-vis band
	const FVector RightOfTravel = FVector(-Fwd.Y, Fwd.X, 0.f);
	const FVector LanternPos = Feet + FVector(0, 0, 100.f) + RightOfTravel * 40.f * M;
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Emissive(this, FLinearColor(6.f, 3.f, 0.9f)), LanternPos, FVector(12.f, 12.f, 18.f), Rot);

	UPointLightComponent* Lantern = NewObject<UPointLightComponent>(this);
	Lantern->SetupAttachment(Root);
	Lantern->SetWorldLocation(LanternPos + FVector(0, 0, 5.f));
	Lantern->SetIntensityUnits(ELightUnits::Candelas);
	Lantern->SetIntensity(40.f);
	Lantern->SetLightColor(FLinearColor(1.f, 0.6f, 0.28f));
	Lantern->SetAttenuationRadius(1800.f);
	Lantern->SetCastShadows(true);
	Lantern->RegisterComponent();
	AddInstanceComponent(Lantern);
	LanternLights.Add(Lantern);

	// "TIME CONTROL" board ahead of the line.
	const float D = Line - 6000.f;
	const float SYaw = YawAt(D);
	const FVector Back = FRotator(0, SYaw, 0).Vector();
	const FVector Board = LocationAt(D, 700.f * DriveSide) + FVector(0, 0, 190.f);
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.75f, 0.70f, 0.2f)), Board, FVector(6.f, 200.f, 90.f), FRotator(0, SYaw, 0));
	SHAssets::AddShape(this, Root, SHAssets::Cube(), SHAssets::Lit(this, FLinearColor(0.4f, 0.4f, 0.4f)), Board - FVector(0, 0, 110.f) + Back * 4.f, FVector(10.f, 10.f, 140.f), FRotator(0, SYaw, 0));
	UTextRenderComponent* Text = NewObject<UTextRenderComponent>(this);
	Text->SetupAttachment(Root);
	Text->SetWorldLocation(Board - Back * 4.f);
	Text->SetWorldRotation(FRotator(0, SYaw + 180.f, 0));
	Text->SetText(FText::FromString(BoardText));
	Text->SetHorizontalAlignment(EHTA_Center);
	Text->SetVerticalAlignment(EVRTA_TextCenter);
	Text->SetWorldSize(24.f);
	Text->SetTextRenderColor(FColor(20, 20, 20));
	Text->RegisterComponent();
	AddInstanceComponent(Text);
}

// ---------------------------------------------------------------------------------------------
// The ends of the closed road: striped boards and amber lamps across both lanes

void ASHRoad::BuildRoadClosed(float Distance, float Facing)
{
	const float Yaw = YawAt(Distance);
	const FRotator Rot(0, Yaw, 0);
	const FVector Fwd = Rot.Vector();
	const FVector Base = LocationAt(Distance, 0.f);
	const FVector Right = FVector(-Fwd.Y, Fwd.X, 0.f);
	UMaterialInterface* Red = SHAssets::Lit(this, FLinearColor(0.7f, 0.03f, 0.02f));
	UMaterialInterface* White = SHAssets::Lit(this, FLinearColor(0.85f, 0.85f, 0.82f));
	UMaterialInterface* Amber = SHAssets::Emissive(this, FLinearColor(12.f, 5.f, 0.5f));
	for (int32 K = -5; K <= 5; ++K)
	{
		const FVector P = Base + Right * (K * 100.f) + FVector(0, 0, 100.f);
		SHAssets::AddShape(this, Root, SHAssets::Cube(), (K & 1) ? White : Red, P, FVector(8.f, 100.f, 40.f), Rot);
		SHAssets::AddShape(this, Root, SHAssets::Cube(), (K & 1) ? Red : White, P - FVector(0, 0, 55.f), FVector(8.f, 100.f, 30.f), Rot);
	}
	for (int32 K : {-1, 1})
	{
		const FVector Leg = Base + Right * (K * 520.f);
		SHAssets::AddShape(this, Root, SHAssets::Cube(), White, Leg + FVector(0, 0, 70.f), FVector(10.f, 10.f, 140.f), Rot);
		SHAssets::AddShape(this, Root, SHAssets::Cylinder(), Amber, Leg + FVector(0, 0, 150.f), FVector(20.f, 20.f, 14.f), Rot);
	}
	UTextRenderComponent* Text = NewObject<UTextRenderComponent>(this);
	Text->SetupAttachment(Root);
	Text->SetWorldLocation(Base + FVector(0, 0, 165.f) - Fwd * 6.f * Facing);
	Text->SetWorldRotation(FRotator(0, Yaw + (Facing > 0.f ? 0.f : 180.f), 0));
	Text->SetText(FText::FromString(TEXT("ROAD CLOSED  ·  NIGHT TRIAL")));
	Text->SetHorizontalAlignment(EHTA_Center);
	Text->SetVerticalAlignment(EVRTA_TextCenter);
	Text->SetWorldSize(34.f);
	Text->SetTextRenderColor(FColor(230, 230, 230));
	Text->RegisterComponent();
	AddInstanceComponent(Text);
	if (Barriers)
	{
		Barriers->AddInstance(FTransform(Rot, Base + FVector(0, 0, 90.f), FVector(0.4f, 26.f, 2.f)), true);
	}
}

void ASHRoad::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	LanternTime += DeltaSeconds;
	for (int32 K = 0; K < LanternLights.Num(); ++K)
	{
		if (!LanternLights[K]) continue;
		const float T = LanternTime + K * 2.7f;
		const float Flicker = 0.85f + 0.08f * FMath::Sin(T * 13.f) + 0.07f * FMath::Sin(T * 31.f + 1.3f);
		LanternLights[K]->SetIntensity(40.f * Flicker);
	}
}

// ---------------------------------------------------------------------------------------------
// Queries

FSHRoadQuery ASHRoad::Query(const FVector& Loc, int32 Hint) const
{
	FSHRoadQuery Q;
	const int32 N = SamplePos.Num();
	if (N < 2) return Q;

	auto D2At = [&](int32 I) { return FMath::Square(SamplePos[I].X - Loc.X) + FMath::Square(SamplePos[I].Y - Loc.Y); };

	int32 Best = -1;
	float BestD2 = TNumericLimits<float>::Max();
	if (Hint >= 0 && Hint < N)
	{
		for (int32 I = FMath::Max(0, Hint - 60); I <= FMath::Min(N - 1, Hint + 60); ++I)
		{
			const float D2 = D2At(I);
			if (D2 < BestD2) { BestD2 = D2; Best = I; }
		}
		if (BestD2 > FMath::Square(4000.f)) Best = -1;
	}
	if (Best < 0)
	{
		BestD2 = TNumericLimits<float>::Max();
		for (int32 I = 0; I < N; ++I)
		{
			const float D2 = D2At(I);
			if (D2 < BestD2) { BestD2 = D2; Best = I; }
		}
	}

	// Project onto the better of the two adjacent segments.
	float BestPerp = TNumericLimits<float>::Max();
	for (int32 Side = -1; Side <= 0; ++Side)
	{
		const int32 IA = Best + Side;
		const int32 IB = IA + 1;
		if (IA < 0 || IB >= N) continue;
		const FVector2D A(SamplePos[IA]), B(SamplePos[IB]), P(Loc);
		const FVector2D AB = B - A;
		const float T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.f), 0.f, 1.f);
		const FVector2D C = A + AB * T;
		const float Perp = (P - C).SizeSquared();
		if (Perp < BestPerp)
		{
			BestPerp = Perp;
			const FVector Right = FMath::Lerp(SampleRight[IA], SampleRight[IB], T).GetSafeNormal();
			Q.Tangent = FMath::Lerp(SampleTangent[IA], SampleTangent[IB], T).GetSafeNormal();
			Q.Lateral = FVector2D::DotProduct(P - C, FVector2D(Right));
			Q.Distance = (IA + T) * Step;
			Q.SampleIndex = IA;
		}
	}

	const float A = FMath::Abs(Q.Lateral);
	const float PadW = RestStopWidthAt(Q.Distance);
	if (PadW > 0.f && Q.Lateral * DriveSide > 0.f && A < AsphaltHalf + PadW + 50.f)
	{
		Q.Surface = ESHSurface::Asphalt;
		Q.bInRestStop = A > LaneWidth * 0.5f && FMath::Abs(Q.Distance - RestCenter) < RestHalfLength - 1000.f;
	}
	else if (A < LaneWidth) Q.Surface = ESHSurface::Asphalt;
	else if (A < RumbleOuter) Q.Surface = ESHSurface::Rumble;
	else if (A < ShoulderOuter) Q.Surface = ESHSurface::Gravel;
	else Q.Surface = ESHSurface::Grass;

	Q.bAtTimeControl = FMath::Abs(Q.Distance - StartTC) < 2500.f || FMath::Abs(Q.Distance - FinishTC) < 2500.f;
	return Q;
}

FVector ASHRoad::LocationAt(float Distance, float Lateral) const
{
	const int32 N = SamplePos.Num();
	if (N < 2) return FVector::ZeroVector;
	const float D = FMath::Clamp(ClampDistance(Distance) / Step, 0.f, N - 1.0001f);
	const int32 I = FMath::FloorToInt(D);
	const int32 J = I + 1;
	const float T = D - I;
	const FVector P = FMath::Lerp(SamplePos[I], SamplePos[J], T);
	const FVector R = FMath::Lerp(SampleRight[I], SampleRight[J], T).GetSafeNormal();
	return P + R * Lateral + FVector(0, 0, ProfileZ(Lateral));
}

float ASHRoad::YawAt(float Distance) const
{
	const int32 N = SamplePos.Num();
	if (N < 2) return 0.f;
	const float D = FMath::Clamp(ClampDistance(Distance) / Step, 0.f, N - 1.0001f);
	const int32 I = FMath::FloorToInt(D);
	const FVector T = FMath::Lerp(SampleTangent[I], SampleTangent[I + 1], D - I);
	return FMath::RadiansToDegrees(FMath::Atan2(T.Y, T.X));
}

float ASHRoad::CurvatureAt(float Distance) const
{
	const int32 N = SamplePos.Num();
	if (N < 2) return 0.f;
	const float D = FMath::Clamp(ClampDistance(Distance) / Step, 0.f, N - 1.0001f);
	const int32 I = FMath::FloorToInt(D);
	return FMath::Lerp(SampleCurvature[I], SampleCurvature[I + 1], D - I);
}

float ASHRoad::AdvisorySpeedKmh(float Distance, float Lookahead) const
{
	// Lateral grip of ~0.5 g through each bend, braking at ~4.5 m/s2 to get there.
	float V = 130.f / 3.6f;
	for (float Ahead = 0.f; Ahead <= Lookahead; Ahead += Step)
	{
		const float K = FMath::Abs(CurvatureAt(Distance + Ahead));
		if (K < 1e-4f) continue;
		const float VBend = FMath::Sqrt(0.5f * 9.81f / K);
		V = FMath::Min(V, FMath::Sqrt(VBend * VBend + 2.f * 4.5f * Ahead / 100.f));
	}
	return V * 3.6f;
}
