// Small Hours prototype - shared road and terrain maths: the road cross-section, the ground beside it
// (forest, wooded mountainside, cliff ledge) and the noise the terrain is built from. Used by the
// stage (ASHRoad) and the endless Zen road (ASHZenRoad), so both have the same rock cuts and drops.
#pragma once

#include "CoreMinimal.h"
#include "ProceduralMeshComponent.h"

namespace SHRoadMath
{
	constexpr float AsphaltHalf = 360.f;
	constexpr float ShoulderOuter = 500.f;

	/** Height of the road cross-section relative to the centreline (cm). */
	inline float ProfileZ(float Lateral)
	{
		const float A = FMath::Abs(Lateral);
		if (A <= AsphaltHalf) return 3.f * (1.f - A / AsphaltHalf);           // camber
		if (A <= ShoulderOuter) return FMath::GetMappedRangeValueClamped(FVector2f(360, 500), FVector2f(0, -4), A);
		if (A <= 900.f) return FMath::GetMappedRangeValueClamped(FVector2f(500, 900), FVector2f(-4, -45), A);   // ditch
		return FMath::GetMappedRangeValueClamped(FVector2f(900, 1400), FVector2f(-45, -12), A);
	}

	inline float SmoothStep01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	inline float SoftMax(float A, float B, float K)
	{
		const float H = FMath::Clamp(0.5f + 0.5f * (A - B) / K, 0.f, 1.f);
		return FMath::Lerp(B, A, H) + K * H * (1.f - H);
	}

	inline float Fbm(const FVector2D& P)
	{
		return 0.6f * FMath::PerlinNoise2D(P) + 0.28f * FMath::PerlinNoise2D(P * 2.13f + FVector2D(5.2, 1.3))
			+ 0.12f * FMath::PerlinNoise2D(P * 4.41f + FVector2D(-3.1, 7.7));
	}

	/** Sharp-crested noise (0..1) for mountain ridges. */
	inline float Ridged(const FVector2D& P)
	{
		const float A = 1.f - FMath::Abs(FMath::PerlinNoise2D(P));
		const float B = 1.f - FMath::Abs(FMath::PerlinNoise2D(P * 2.07f + FVector2D(11.3, -4.1)));
		return 0.65f * A * A + 0.35f * B * B;
	}

	/** Ground beside the road relative to the road (cm), at a signed lateral offset (cm, + = right/valley).
	 *  Cliff and Shelf weight the ledge and the wooded mountainside cross-sections (the rest is forest);
	 *  WallH and DropH are the rock cut above and the drop below a ledge (m). */
	inline float CrossSection(float Lateral, float Cliff, float Shelf, float WallH, float DropH)
	{
		const float A = FMath::Abs(Lateral) / 100.f;   // m
		const float F = FMath::Max(0.f, 1.f - Cliff - Shelf);
		auto PZ = [](float Am) { return ProfileZ(Am * 100.f) / 100.f; };
		float HF, HS, HC;
		if (Lateral < 0.f)
		{
			// Mountain side: gentle forest slope, steep wooded bank, or a rock cut.
			HF = A <= 14.f ? PZ(A) : PZ(14.f) + 0.12f * (A - 14.f);
			HS = A <= 11.f ? PZ(A) : PZ(11.f) + 0.50f * (A - 11.f);
			const float Ww = 0.3f * WallH + 3.f;
			HC = A <= 7.f ? PZ(A) : PZ(7.f) + WallH * SmoothStep01((A - 7.f) / Ww) + 0.75f * FMath::Max(0.f, A - 7.f - Ww);
		}
		else
		{
			// Valley side: falling forest, a steep wooded drop, or a narrow ledge and a sheer drop.
			HF = A <= 14.f ? PZ(A) : PZ(14.f) - 0.07f * (A - 14.f);
			HS = A <= 11.f ? PZ(A) : PZ(11.f) - 0.45f * (A - 11.f);
			const float Wd = 0.22f * DropH + 2.f;
			if (A <= 5.f) HC = PZ(A);
			else if (A <= 8.f) HC = -0.04f - 0.05f * (A - 5.f);
			else HC = -0.19f - DropH * SmoothStep01((A - 8.f) / Wd) - 0.7f * FMath::Max(0.f, A - 8.f - Wd);
		}
		return (F * HF + Shelf * HS + Cliff * HC) * 100.f;
	}

	/** Roughness (cm) added to the ground away from the road: rolling forest floor, broken rock near the ledges. */
	inline float Roughness(float X, float Y, float Lateral, float Cliff)
	{
		const float Rough = SmoothStep01((FMath::Abs(Lateral) / 100.f - 9.f) / 25.f);
		if (Rough <= 0.f) return 0.f;
		const FVector2D P(X / 100.f, Y / 100.f);
		return Rough * ((2.5f + 2.f * Cliff) * Fbm(P / 70.f) + Cliff * 1.2f * FMath::PerlinNoise2D(P / 9.f)) * 100.f;
	}

	struct FMeshBuffers
	{
		TArray<FVector> V;
		TArray<int32> T;
		TArray<FVector> N;
		TArray<FVector2D> UV;
		TArray<FLinearColor> C;
		TArray<FProcMeshTangent> Tan;

		int32 Add(const FVector& P, const FVector& Normal)
		{
			V.Add(P); N.Add(Normal); UV.Add(FVector2D(P.X / 400.f, P.Y / 400.f)); C.Add(FLinearColor::White);
			Tan.Add(FProcMeshTangent(1, 0, 0));
			return V.Num() - 1;
		}
		/** Quad with L0,R0 at one end and L1,R1 at the other (R is to the right of L, 1 is further along). */
		void Quad(int32 L0, int32 R0, int32 L1, int32 R1)
		{
			T.Add(L0); T.Add(R0); T.Add(L1);
			T.Add(R0); T.Add(R1); T.Add(L1);
		}
	};
}
