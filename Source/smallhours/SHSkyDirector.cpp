#include "SHSkyDirector.h"
#include "SHAssets.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/Texture2D.h"
#include "StaticMeshResources.h"
#include "ProceduralMeshComponent.h"

namespace
{
	float SmoothStep(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / (B - A), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}
	const FRotator MoonRot(-38.f, -135.f, 0.f);

	// Small value noise on directions, for the Milky Way's clouds and dust lanes.
	float Hash3(int32 X, int32 Y, int32 Z)
	{
		uint32 H = uint32(X) * 73856093u ^ uint32(Y) * 19349663u ^ uint32(Z) * 83492791u;
		H ^= H >> 13; H *= 0x5bd1e995u; H ^= H >> 15;
		return float(H & 0xffffffu) / float(0xffffff);
	}
	float Noise3(const FVector3f& P)
	{
		const int32 X = FMath::FloorToInt(P.X), Y = FMath::FloorToInt(P.Y), Z = FMath::FloorToInt(P.Z);
		const float FX = P.X - X, FY = P.Y - Y, FZ = P.Z - Z;
		const float U = FX * FX * (3.f - 2.f * FX), V = FY * FY * (3.f - 2.f * FY), W = FZ * FZ * (3.f - 2.f * FZ);
		auto L = [](float A, float B, float T) { return A + (B - A) * T; };
		return L(L(L(Hash3(X, Y, Z), Hash3(X + 1, Y, Z), U), L(Hash3(X, Y + 1, Z), Hash3(X + 1, Y + 1, Z), U), V),
		         L(L(Hash3(X, Y, Z + 1), Hash3(X + 1, Y, Z + 1), U), L(Hash3(X, Y + 1, Z + 1), Hash3(X + 1, Y + 1, Z + 1), U), V), W);
	}
	float Fbm(FVector3f P)
	{
		float Sum = 0.f, Amp = 0.5f;
		for (int32 I = 0; I < 4; ++I) { Sum += Amp * Noise3(P); P *= 2.03f; Amp *= 0.5f; }
		return Sum / 0.9375f;
	}

	// Star map for the dome, made in two passes over the dome mesh's own UV layout (whatever it is):
	//  1. every texel learns the direction it shows, by rasterising the mesh's triangles in UV space.
	//     That gives the sky colour there (a faint blue, a warm glow of the valley towns low in the
	//     south, the Milky Way's band with its clouds and dark rift), and a chance of a star in
	//     proportion to the texel's share of the sky, so stars are spread evenly however the UVs stretch.
	//  2. the stars are drawn on top: most a single faint texel, the brightest few with a soft halo.
	// The dome: a unit UV sphere seen from inside, U round the horizon and V from zenith to nadir, so
	// the star map is a plain equirectangular image. Built here rather than read from an engine mesh:
	// a cooked build keeps no CPU copy of a static mesh's vertices to read.
	void BuildSkySphere(TArray<FVector3f>& Pos, TArray<FVector2f>& UV, TArray<uint32>& Tris)
	{
		const int32 NLon = 128, NLat = 64;
		for (int32 J = 0; J <= NLat; ++J)
		{
			const float V = float(J) / NLat, Theta = V * PI;
			for (int32 I = 0; I <= NLon; ++I)
			{
				const float U = float(I) / NLon, Phi = U * 2.f * PI;
				Pos.Add(FVector3f(FMath::Sin(Theta) * FMath::Cos(Phi), FMath::Sin(Theta) * FMath::Sin(Phi), FMath::Cos(Theta)));
				UV.Add(FVector2f(U, V));
			}
		}
		for (int32 J = 0; J < NLat; ++J)
		{
			for (int32 I = 0; I < NLon; ++I)
			{
				const uint32 A = J * (NLon + 1) + I, B = A + 1, C = A + NLon + 1, D = C + 1;
				Tris.Append({A, B, C, B, D, C});    // wound to face inwards
			}
		}
	}

	UTexture2D* MakeStarTexture(const TArray<FVector3f>& Pos, const TArray<FVector2f>& UV, const TArray<uint32>& Tris)
	{
		const int32 W = 4096, H = 2048;
		TArray<uint8> Data;
		Data.SetNumUninitialized(W * H * 4);
		for (int32 I = 0; I < W * H; ++I)
		{
			Data[I * 4 + 0] = 3; Data[I * 4 + 1] = 1; Data[I * 4 + 2] = 1; Data[I * 4 + 3] = 255;
		}

		// The Milky Way: a great circle that climbs to about 45 degrees, brightest towards its core.
		const FVector3f Pole = FVector3f(0.7f, 0.1f, 0.707f).GetSafeNormal();
		const FVector3f Core = FVector3f::CrossProduct(Pole, FVector3f(0.f, 0.f, 1.f)).GetSafeNormal();
		const FVector3f South(0.f, 1.f, 0.f);     // the valley side of the stage (+Y is right of the eastbound road)

		struct FStar { int32 X, Y; float B; FLinearColor Tint; };
		TArray<FStar> Stars;
		FRandomStream Rng(77);
		const float BaseDensity = 9000.f / (2.f * PI);     // stars per steradian over the whole sky
		const FLinearColor Blue(0.0019f, 0.0022f, 0.0044f), Glow(0.009f, 0.005f, 0.0026f), Milk(0.030f, 0.031f, 0.036f);

		for (int32 T = 0; T + 2 < Tris.Num(); T += 3)
		{
			const int32 I0 = Tris[T], I1 = Tris[T + 1], I2 = Tris[T + 2];
			const FVector2f A(UV[I0].X * W, UV[I0].Y * H), B(UV[I1].X * W, UV[I1].Y * H), C(UV[I2].X * W, UV[I2].Y * H);
			const float Area = (B.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (B.Y - A.Y);
			if (FMath::Abs(Area) < 1e-6f) continue;
			// The triangle's share of the sky (its solid angle), spread over its texels.
			const FVector3f DA = Pos[I0].GetSafeNormal(), DB = Pos[I1].GetSafeNormal(), DC = Pos[I2].GetSafeNormal();
			const float Num = FMath::Abs(FVector3f::DotProduct(DA, FVector3f::CrossProduct(DB, DC)));
			const float Den = 1.f + FVector3f::DotProduct(DA, DB) + FVector3f::DotProduct(DB, DC) + FVector3f::DotProduct(DC, DA);
			const float Solid = 2.f * FMath::Atan2(Num, Den);
			const float TexelSolid = Solid / FMath::Abs(Area * 0.5f);

			const int32 X0 = FMath::Max(0, FMath::FloorToInt(FMath::Min3(A.X, B.X, C.X))), X1 = FMath::Min(W - 1, FMath::CeilToInt(FMath::Max3(A.X, B.X, C.X)));
			const int32 Y0 = FMath::Max(0, FMath::FloorToInt(FMath::Min3(A.Y, B.Y, C.Y))), Y1 = FMath::Min(H - 1, FMath::CeilToInt(FMath::Max3(A.Y, B.Y, C.Y)));
			for (int32 Y = Y0; Y <= Y1; ++Y)
			{
				for (int32 X = X0; X <= X1; ++X)
				{
					const FVector2f P(X + 0.5f, Y + 0.5f);
					const float WB = ((P.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (P.Y - A.Y)) / Area;
					const float WC = ((B.X - A.X) * (P.Y - A.Y) - (P.X - A.X) * (B.Y - A.Y)) / Area;
					const float WA = 1.f - WB - WC;
					if (WA < -0.001f || WB < -0.001f || WC < -0.001f) continue;
					const FVector3f Dir = (Pos[I0] * WA + Pos[I1] * WB + Pos[I2] * WC).GetSafeNormal();
					if (Dir.Z < -0.05f) continue;    // below the horizon: leave the plain base

					FLinearColor Col = Blue * (0.75f + 0.45f * (1.f - FMath::Clamp(Dir.Z, 0.f, 1.f)));
					// Sodium glow of the valley towns, low in the south.
					const FVector2f Flat = FVector2f(Dir.X, Dir.Y).GetSafeNormal();
					const float Low = FMath::Exp(-FMath::Max(Dir.Z, 0.f) / 0.07f);
					Col += Glow * Low * (0.25f + 0.75f * FMath::Square(FMath::Max(0.f, FVector2f::DotProduct(Flat, FVector2f(South.X, South.Y)))));
					// The Milky Way.
					const float D = FVector3f::DotProduct(Dir, Pole);
					float Band = 0.f;
					if (FMath::Abs(D) < 0.4f)
					{
						const float Spread = FMath::Exp(-FMath::Square(D / 0.13f));
						const float CoreLift = 0.45f + 0.55f * FMath::Square(FMath::Max(0.f, FVector3f::DotProduct(Dir, Core)));
						const float Clouds = FMath::SmoothStep(0.3f, 0.75f, Fbm(Dir * 7.f + FVector3f(3.1f, 1.7f, 0.4f)));
						const float Rift = 1.f - 0.85f * FMath::Exp(-FMath::Square((D - 0.015f) / 0.03f)) * FMath::SmoothStep(0.35f, 0.65f, Fbm(Dir * 11.f + FVector3f(-2.f, 5.f, 1.f)));
						Band = Spread * CoreLift * (0.35f + 0.65f * Clouds) * Rift * FMath::SmoothStep(-0.02f, 0.25f, Dir.Z);
						Col += Milk * Band;
					}
					// Dither the 8-bit linear values so the faint gradients don't band.
					const float Dither = Rng.FRand() - 0.5f;
					uint8* Px = &Data[(Y * W + X) * 4];
					Px[0] = uint8(FMath::Clamp(Col.B * 255.f + Dither, 0.f, 255.f) + 0.5f);
					Px[1] = uint8(FMath::Clamp(Col.G * 255.f + Dither, 0.f, 255.f) + 0.5f);
					Px[2] = uint8(FMath::Clamp(Col.R * 255.f + Dither, 0.f, 255.f) + 0.5f);

					// A star here? Denser along the band; none in the haze just over the horizon.
					const float Density = BaseDensity * (1.f + 2.5f * Band) * FMath::SmoothStep(0.f, 0.08f, Dir.Z);
					if (Rng.FRand() < Density * TexelSolid)
					{
						const float U = Rng.FRand();
						const float Bright = 0.12f + 0.88f * FMath::Pow(U, 9.f);     // most faint, a few bright
						const float Warm = Rng.FRand();
						const FLinearColor Tint = Warm < 0.22f ? FLinearColor(1.f, 0.82f, 0.64f) : (Warm > 0.86f ? FLinearColor(0.78f, 0.87f, 1.f) : FLinearColor::White);
						Stars.Add({X, Y, Bright, Tint});
					}
				}
			}
		}

		auto Put = [&](int32 X, int32 Y, float V, const FLinearColor& Tint)
		{
			X = (X % W + W) % W;
			Y = FMath::Clamp(Y, 0, H - 1);
			uint8* P = &Data[(Y * W + X) * 4];
			P[0] = uint8(FMath::Clamp(FMath::Max(float(P[0]), float(P[0]) * 0.5f + V * Tint.B * 255.f), 0.f, 255.f));
			P[1] = uint8(FMath::Clamp(FMath::Max(float(P[1]), float(P[1]) * 0.5f + V * Tint.G * 255.f), 0.f, 255.f));
			P[2] = uint8(FMath::Clamp(FMath::Max(float(P[2]), float(P[2]) * 0.5f + V * Tint.R * 255.f), 0.f, 255.f));
		};
		int32 BrightCount = 0;
		for (const FStar& S : Stars)
		{
			Put(S.X, S.Y, S.B, S.Tint);
			if (S.B > 0.45f)
			{
				// Bright: a soft cross so it holds up under bilinear filtering on the big dome, and a
				// wider glow for the very brightest.
				const float Side = S.B * 0.4f, Corner = S.B * 0.15f;
				if (S.B > 0.8f)
				{
					const float Far = (S.B - 0.8f) * 0.6f;
					Put(S.X - 2, S.Y, Far, S.Tint); Put(S.X + 2, S.Y, Far, S.Tint); Put(S.X, S.Y - 2, Far, S.Tint); Put(S.X, S.Y + 2, Far, S.Tint);
				}
				Put(S.X - 1, S.Y, Side, S.Tint); Put(S.X + 1, S.Y, Side, S.Tint); Put(S.X, S.Y - 1, Side, S.Tint); Put(S.X, S.Y + 1, Side, S.Tint);
				Put(S.X - 1, S.Y - 1, Corner, S.Tint); Put(S.X + 1, S.Y - 1, Corner, S.Tint); Put(S.X - 1, S.Y + 1, Corner, S.Tint); Put(S.X + 1, S.Y + 1, Corner, S.Tint);
				++BrightCount;
			}
		}
		UE_LOG(LogTemp, Log, TEXT("SmallHours: sky mesh %d tris, %d stars (%d bright)"), Tris.Num() / 3, Stars.Num(), BrightCount);
		return SHAssets::MakeTexture(W, H, Data, true, TEXT("SHStars"));
	}
}

ASHSkyDirector::ASHSkyDirector()
{
	PrimaryActorTick.bCanEverTick = false;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	Moon = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Moon"));
	Moon->SetupAttachment(Root);
	Moon->SetWorldRotation(MoonRot);
	Moon->SetIntensity(0.5f);    // lux: a bright moonlit night
	Moon->SetLightColor(FLinearColor(0.62f, 0.72f, 1.f));
	Moon->SetCastShadows(true);
	Moon->SetAtmosphereSunLight(true);
	Moon->SetAtmosphereSunLightIndex(1);

	Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Sun"));
	Sun->SetupAttachment(Root);
	Sun->SetIntensity(0.f);
	Sun->SetLightColor(FLinearColor(1.f, 0.62f, 0.38f));
	Sun->SetCastShadows(true);
	Sun->SetAtmosphereSunLight(true);
	Sun->SetAtmosphereSunLightIndex(0);
	Sun->ForwardShadingPriority = 1;   // the sun wins forward shading and volumetric fog once it is up

	// The engine's sky atmosphere and volumetric clouds (default cloud material): a faint moonlit sky
	// and grey cloud banks at night, a real sunrise through the atmosphere at dawn.
	Atmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("Atmosphere"));
	Atmosphere->SetupAttachment(Root);
	Clouds = CreateDefaultSubobject<UVolumetricCloudComponent>(TEXT("Clouds"));
	Clouds->SetupAttachment(Root);
	Clouds->SetLayerBottomAltitude(1.6f);   // km
	Clouds->SetLayerHeight(3.5f);

	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(Root);
	SkyLight->SourceType = SLS_CapturedScene;
	SkyLight->bRealTimeCapture = false;
	SkyLight->SetIntensity(1.f);
	SkyLight->bLowerHemisphereIsBlack = true;

	Fog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("Fog"));
	Fog->SetupAttachment(Root);
	Fog->SetRelativeLocation(FVector(0, 0, 20000.f));   // the road runs at 150-390 m
	{
		// A second, dense layer lies in the basin far below the ledges.
		FExponentialHeightFogData Valley;
		Valley.FogDensity = 0.06f;
		Valley.FogHeightFalloff = 0.9f;
		Valley.FogHeightOffset = -15000.f;
		Fog->SetSecondFogData(Valley);
	}
	Fog->SetFogDensity(0.018f);
	Fog->SetFogHeightFalloff(0.12f);
	Fog->SetFogInscatteringColor(FLinearColor(0.006f, 0.008f, 0.014f));
	Fog->SetStartDistance(800.f);
	Fog->SetFogCutoffDistance(0.f);      // fog reaches the sky dome (dawn comes through it)
	Fog->SetFogMaxOpacity(0.55f);
	Fog->SetVolumetricFog(true);
	Fog->SetVolumetricFogScatteringDistribution(0.6f);
	Fog->SetVolumetricFogAlbedo(FColor(40, 42, 48));
	Fog->SetVolumetricFogExtinctionScale(0.8f);
	Fog->SetVolumetricFogDistance(8000.f);
	Fog->SetVolumetricFogStartDistance(250.f);   // none inside the car: its coarse cells show on the dash

	Dome = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Dome"));
	Dome->SetupAttachment(Root);
	Dome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Dome->SetCastShadow(false);
	Dome->bVisibleInRayTracing = false;
}

void ASHSkyDirector::BeginPlay()
{
	Super::BeginPlay();
	const float SkyRadius = 1500000.f;   // 15 km, beyond the fog cutoff

	// Dome: a sphere with a generated star map (dark blue sky, stars) as emissive.
	{
		TArray<FVector3f> Pos;
		TArray<FVector2f> UV;
		TArray<uint32> Tris;
		BuildSkySphere(Pos, UV, Tris);
		StarTex = MakeStarTexture(Pos, UV, Tris);
		const float Radius = SkyRadius * 1.2f;
		TArray<FVector> Verts, Normals;
		TArray<FVector2D> UV0;
		TArray<int32> Indices;
		for (int32 I = 0; I < Pos.Num(); ++I)
		{
			Verts.Add(FVector(Pos[I]) * Radius);
			Normals.Add(-FVector(Pos[I]));
			UV0.Add(FVector2D(UV[I]));
		}
		for (uint32 T : Tris) Indices.Add(int32(T));
		Dome->CreateMeshSection_LinearColor(0, Verts, Indices, Normals, UV0, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
		DomeMID = SHAssets::Emissive(this, FLinearColor::White, StarTex);
		Dome->SetMaterial(0, DomeMID);
	}

	// The moon, where the moonlight comes from.
	MoonDisc = NewObject<UStaticMeshComponent>(this);
	MoonDisc->SetStaticMesh(SHAssets::Sphere());
	MoonMID = SHAssets::Emissive(this, FLinearColor(0.9f, 0.92f, 1.f) * 8.f);
	MoonDisc->SetMaterial(0, MoonMID);
	MoonDisc->SetupAttachment(Root);
	MoonDisc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MoonDisc->SetCastShadow(false);
	MoonDisc->SetWorldLocation(-MoonRot.Vector() * SkyRadius);
	MoonDisc->SetWorldScale3D(FVector(220.f));
	MoonDisc->RegisterComponent();
	AddInstanceComponent(MoonDisc);
}

void ASHSkyDirector::SolarPosition(double LatDeg, double LonDeg, int32 DayOfYear, double HoursUtc, float& OutAzimuth, float& OutElevation)
{
	const double G = 2.0 * PI / 365.0 * (DayOfYear - 1 + (HoursUtc - 12.0) / 24.0);
	const double EqTime = 229.18 * (0.000075 + 0.001868 * FMath::Cos(G) - 0.032077 * FMath::Sin(G) - 0.014615 * FMath::Cos(2 * G) - 0.040849 * FMath::Sin(2 * G));
	const double Decl = 0.006918 - 0.399912 * FMath::Cos(G) + 0.070257 * FMath::Sin(G) - 0.006758 * FMath::Cos(2 * G) + 0.000907 * FMath::Sin(2 * G)
		- 0.002697 * FMath::Cos(3 * G) + 0.00148 * FMath::Sin(3 * G);
	const double SolarMinutes = HoursUtc * 60.0 + EqTime + 4.0 * LonDeg;
	const double HourAngle = FMath::DegreesToRadians(SolarMinutes / 4.0 - 180.0);
	const double Lat = FMath::DegreesToRadians(LatDeg);
	const double CosZenith = FMath::Sin(Lat) * FMath::Sin(Decl) + FMath::Cos(Lat) * FMath::Cos(Decl) * FMath::Cos(HourAngle);
	OutElevation = float(90.0 - FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(CosZenith, -1.0, 1.0))));
	const double Az = FMath::Atan2(FMath::Sin(HourAngle), FMath::Cos(HourAngle) * FMath::Sin(Lat) - FMath::Tan(Decl) * FMath::Cos(Lat));
	OutAzimuth = float(FMath::Fmod(FMath::RadiansToDegrees(Az) + 180.0 + 360.0, 360.0));
}

void ASHSkyDirector::SetDaylight(float AzimuthDeg, float ElevationDeg, float GroundZ, float Haze, bool bClouds)
{
	bDayMode = true;
	DayCaptures = 0;
	CaptureDelay = 0.2f;
	// The world is X east, Y south: the light travels away from the sun.
	const float A = FMath::DegreesToRadians(AzimuthDeg), E = FMath::DegreesToRadians(ElevationDeg);
	const FVector ToSun(FMath::Sin(A) * FMath::Cos(E), -FMath::Cos(A) * FMath::Cos(E), FMath::Sin(E));
	Sun->SetWorldRotation((-ToSun).Rotation());
	Sun->SetVisibility(true);
	Sun->SetCastShadows(true);
	// Low sun: warmer and weaker through more air.
	const float Low = 1.f - SmoothStep(4.f, 35.f, ElevationDeg);
	Sun->SetLightColor(FMath::Lerp(FLinearColor(1.f, 0.96f, 0.90f), FLinearColor(1.f, 0.78f, 0.55f), Low));
	const float SunI = FMath::Lerp(7.5f, 5.5f, Low);
	Sun->SetIntensity(SunI);
	// Expose for the light on the ground (the sun on level ground plus the sky), nearly all the way, as eyes
	// do. 1.9 EV suits Big Sur's 18 degree September sun.
	const float Illum = SunI * FMath::Max(FMath::Sin(E), 0.08f) + 0.5f;
	DayExposureEV = FMath::Clamp(1.9f - 0.95f * FMath::Log2(Illum / 2.42f), 0.f, 3.f);
	DayGroundZ = GroundZ;
	DaySunI = SunI;
	DaySunSin = FMath::Max(FMath::Sin(E), 0.08f);
	Sun->SetSpecularScale(1.f);
	Sun->SetAtmosphereSunDiskColorScale(FLinearColor::White);
	Atmosphere->SetMieScatteringScale(0.003996f);
	Atmosphere->SetRayleighScattering(FLinearColor(0.175287f, 0.409607f, 1.f));
	Sun->SetShadowAmount(1.f);
	Moon->SetVisibility(false);
	Moon->SetIntensity(0.f);
	if (MoonDisc) MoonDisc->SetVisibility(false);
	Dome->SetVisibility(false);
	Atmosphere->SetAerialPespectiveViewDistanceScale(0.8f + 1.5f * Haze);
	Atmosphere->SetSkyLuminanceFactor(FLinearColor::White);
	Atmosphere->SetHeightFogContribution(1.f);
	SkyLight->SetIntensity(1.f);
	SkyLight->bLowerHemisphereIsBlack = false;
	SkyLight->SetLowerHemisphereColor(FLinearColor(0.08f, 0.07f, 0.06f));
	// Haze: a thin layer over the water and the low ground, coloured by the sky; no volumetric fog by day.
	Fog->SetWorldLocation(FVector(0, 0, GroundZ));
	Fog->SetFogDensity(0.0008f + 0.007f * Haze);
	Fog->SetFogHeightFalloff(0.18f);
	FExponentialHeightFogData Low2;
	Low2.FogDensity = 0.006f * Haze;
	Low2.FogHeightFalloff = 0.6f;
	Low2.FogHeightOffset = 0.f;
	Fog->SetSecondFogData(Low2);
	Fog->SetFogInscatteringColor(FLinearColor(0.32f, 0.40f, 0.52f));
	Fog->SetDirectionalInscatteringExponent(6.f);
	Fog->SetDirectionalInscatteringStartDistance(2000.f);
	Fog->SetDirectionalInscatteringColor(FLinearColor(0.45f, 0.36f, 0.24f) * (0.4f + 0.6f * Low));
	Fog->SetStartDistance(3000.f);
	Fog->SetFogMaxOpacity(0.6f);
	Fog->SetVolumetricFog(false);
	Clouds->SetVisibility(bClouds);
	Clouds->SetLayerBottomAltitude(GroundZ / 100000.f + 2.6f);
	Clouds->SetLayerHeight(3.f);
	Sun->SetDiffuseScale(1.f);
	Sun->SetSpecularScale(1.f);
	if (ElevationDeg < 0.5f)
	{
		// Twilight (a midsummer night in the north): the sun is under the horizon. It still lights the sky (the
		// atmosphere scatters its light round the curve of the earth), but nothing on the ground; the land is lit
		// by the glowing sky alone, a pale, shadowless, blue-grey light, brightest to the north.
		const float Deep = FMath::Clamp(-ElevationDeg / 6.f, 0.f, 1.f);   // 0 at the horizon, 1 at the end of civil twilight
		Sun->SetDiffuseScale(0.f);
		Sun->SetSpecularScale(0.f);
		Sun->SetCastShadows(false);
		Sun->SetIntensity(10.f);
		Sun->SetLightColor(FLinearColor(0.92f, 0.94f, 1.f));
		// The atmosphere's twilight comes out rose and violet; the northern summer night is a deep clear blue
		// overhead over a pale band of yellow and green on the northern horizon.
		Atmosphere->SetSkyLuminanceFactor(FLinearColor(0.72f, 0.88f, 1.2f) * TwilightSkyBoost);
		SkyLight->SetIntensity(TwilightSkyLight);
		SkyLight->SetLowerHemisphereColor(FLinearColor(0.004f, 0.004f, 0.005f));
		DayExposureEV = TwilightEV + 1.5f * Deep;
		// The haze takes the sky's dim colour, not the day's.
		Fog->SetFogInscatteringColor(FLinearColor(0.32f, 0.40f, 0.52f) * TwilightFog);
		Fog->SetDirectionalInscatteringColor(FLinearColor(0.45f, 0.30f, 0.20f) * TwilightFog * 2.f);
		Fog->SetDirectionalInscatteringExponent(3.f);
		FParse::Value(FCommandLine::Get(), TEXT("shtwev="), DayExposureEV);   // testing
		UE_LOG(LogTemp, Log, TEXT("SmallHours sky: twilight, sun %.1f degrees down, exposure %.2f EV"), -ElevationDeg, DayExposureEV);
	}
}

void ASHSkyDirector::SetDayWeather(float InOvercast, float FogAmt, float ValleyFog, float ValleyTopZ)
{
	if (!bDayMode) return;
	const float Ov = FMath::Clamp(InOvercast, 0.f, 1.f);
	FogAmt = FMath::Clamp(FogAmt, 0.f, 1.f);
	ValleyFog = FMath::Clamp(ValleyFog, 0.f, 1.f);
	if (Ov > 0.f)
	{
		// A lid of cloud: the sun only brightens the grey; no shadows to speak of, no glints; the sky goes white-grey
		// (the atmosphere's blue scattering drained, its haze turned up) and the light comes from all of it.
		const float SunI = DaySunI * (1.f - 0.8f * Ov);
		Sun->SetIntensity(SunI);
		Sun->SetShadowAmount(1.f - 0.82f * Ov);
		Sun->SetSpecularScale(1.f - 0.85f * Ov);
		Sun->SetAtmosphereSunDiskColorScale(FLinearColor::White * FMath::Pow(1.f - Ov, 3.f));   // no disc through the cloud
		Sun->SetLightColor(FMath::Lerp(FLinearColor(1.f, 0.96f, 0.90f), FLinearColor(0.86f, 0.9f, 1.f), Ov));
		Atmosphere->SetRayleighScattering(FMath::Lerp(FLinearColor(0.175287f, 0.409607f, 1.f), FLinearColor(0.42f, 0.45f, 0.5f), 0.85f * Ov));
		Atmosphere->SetMieScatteringScale(0.003996f * (1.f + 9.f * Ov));
		Clouds->SetVisibility(false);
		SkyLight->SetIntensity(1.f + 0.6f * Ov);
		Fog->SetFogInscatteringColor(FMath::Lerp(FLinearColor(0.32f, 0.40f, 0.52f), FLinearColor(0.36f, 0.38f, 0.41f), Ov));
		Fog->SetDirectionalInscatteringColor(FLinearColor(0.45f, 0.36f, 0.24f) * 0.4f * (1.f - Ov));
		Fog->SetFogDensity(0.002f + 0.004f * Ov);
		Fog->SetFogMaxOpacity(0.6f + 0.25f * Ov);
		// Expose for the dimmer, flatter light: a fifth of the sun's, plus the bright sky.
		const float Illum = SunI * DaySunSin + 0.5f + 1.8f * Ov;
		DayExposureEV = FMath::Clamp(1.9f - 0.95f * FMath::Log2(Illum / 2.42f), 0.f, 3.4f);
	}
	if (FogAmt > 0.f)
	{
		// Fog on the road: the air thickens to a few hundred metres, pale and lit from everywhere.
		Fog->SetFogDensity(0.002f + 0.004f * Ov + 0.012f * FogAmt);
		Fog->SetFogHeightFalloff(0.05f);
		Fog->SetStartDistance(500.f);
		Fog->SetFogMaxOpacity(FMath::Max(Fog->FogMaxOpacity, 0.75f + 0.23f * FogAmt));
		Fog->SetFogInscatteringColor(FMath::Lerp(Fog->FogInscatteringLuminance, FLinearColor(0.5f, 0.52f, 0.55f), FMath::Min(1.f, 2.f * FogAmt)));
	}
	if (ValleyFog > 0.f)
	{
		// Fog lying in the hollows below the road: dense under its top, thinning fast above it, so the ridges stand
		// out of a white sea and fade one behind another.
		FExponentialHeightFogData Valley;
		Valley.FogDensity = 0.05f * ValleyFog;
		Valley.FogHeightFalloff = 1.2f;
		Valley.FogHeightOffset = ValleyTopZ - DayGroundZ;
		Fog->SetSecondFogData(Valley);
		Fog->SetFogMaxOpacity(0.97f);
		Fog->SetFogInscatteringColor(FMath::Lerp(Fog->FogInscatteringLuminance, FLinearColor(0.56f, 0.58f, 0.62f), 0.7f * ValleyFog));
		Fog->SetDirectionalInscatteringColor(FLinearColor(0.5f, 0.42f, 0.3f));
		// The white sea below would otherwise light everything from underneath (the sky light captures it).
		SkyLight->bLowerHemisphereIsBlack = true;
		SkyLight->SetLowerHemisphereColor(FLinearColor(0.07f, 0.065f, 0.055f));
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours sky: weather overcast %.2f, fog %.2f, valley fog %.2f (top %.0f m), exposure %.2f EV"), Ov, FogAmt, ValleyFog, ValleyTopZ / 100.f, DayExposureEV);
}

void ASHSkyDirector::UpdateDay(float DeltaSeconds)
{
	// Capture the sky light a few times while the atmosphere and the streamed terrain settle.
	CaptureDelay -= DeltaSeconds;
	if (CaptureDelay <= 0.f && DayCaptures < 4)
	{
		++DayCaptures;
		CaptureDelay = 1.0f;
		SkyLight->RecaptureSky();
	}
}

void ASHSkyDirector::UpdateSky(double Clock, float Darkness, float DeltaSeconds)
{
	if (bDayMode)
	{
		UpdateDay(DeltaSeconds);
		return;
	}
	const float Hours = float(FMath::Fmod(Clock / 3600.0, 24.0));
	const bool bMorning = Hours < 12.f;
	const float Dawn = bMorning ? SmoothStep(4.0f, 5.0f, Hours) : 0.f;           // first light 04:00, sunrise ~04:45
	const float Elevation = bMorning ? (Hours - 4.75f) * 12.f : -30.f;          // degrees

	// The sun turns in quarter-degree steps: a directional light that moves at all redraws its whole virtual
	// shadow map, which over a forest costs more than the rest of the frame. Below the horizon it casts none.
	const float SunStep = FMath::RoundToFloat(Elevation * 4.f) / 4.f;
	if (!FMath::IsNearlyEqual(SunStep, LastSunStep))
	{
		LastSunStep = SunStep;
		Sun->SetWorldRotation(FRotator(-SunStep, 95.f, 0.f));
	}
	const bool bSunShadows = Elevation > -2.f;
	if (Sun->CastShadows != bSunShadows) Sun->SetCastShadows(bSunShadows);
	Sun->SetIntensity(5.f * SmoothStep(-6.f, 6.f, Elevation));
	Sun->SetVisibility(Elevation > -8.f);

	const float NightSense = 1.f - 0.9f * Darkness;   // fatigue drains the world outside the headlights
	const float RainCloud = FMath::Clamp(Overcast, 0.f, 1.f);
	const float Fogginess = FMath::Clamp(Mist, 0.f, 1.f);
	const float Cloud = FMath::Max(RainCloud, Fogginess);   // either hides the sky
	Moon->SetIntensity(0.13f * NightSense * (1.f - 0.6f * Dawn) * (1.f - 0.8f * Cloud));
	// The atmosphere's moonlit sky (the star dome is added on top of it) comes out a bright royal
	// blue; keep the night sky deep, and give the atmosphere back for the sunrise.
	if (FMath::Abs(Dawn - LastAerialDawn) > 0.01f)
	{
		LastAerialDawn = Dawn;
		Atmosphere->SetAerialPespectiveViewDistanceScale(FMath::Lerp(0.35f, 1.f, Dawn));
		Atmosphere->SetSkyLuminanceFactor(FLinearColor::White * FMath::Lerp(0.3f, 1.f, SmoothStep(0.f, 0.6f, Dawn)));
	}
	SkyLight->SetIntensity((1.0f + 3.f * Dawn) * NightSense * (1.f - 0.4f * Cloud));
	if (FMath::Abs(RainCloud - LastFogOvercast) > 0.01f || FMath::Abs(Fogginess - LastMist) > 0.01f)
	{
		// Rain thickens the air: the far trees go first. A fog bank closes in to a few car lengths,
		// and the volumetric fog turns the headlight beams into solid shafts (main beam worst).
		LastFogOvercast = RainCloud;
		LastMist = Fogginess;
		Fog->SetFogDensity(0.018f * (1.f + 2.2f * RainCloud) + 0.42f * FMath::Pow(Fogginess, 1.3f));
		Fog->SetStartDistance(FMath::Lerp(800.f, 300.f, Fogginess));
		Fog->SetVolumetricFogExtinctionScale(0.8f + 5.f * Fogginess);
		const uint8 Albedo = uint8(FMath::Lerp(40.f, 54.f, Fogginess));
		Fog->SetVolumetricFogAlbedo(FColor(Albedo, Albedo + 2, Albedo + 8));
	}
	Fog->SetFogInscatteringColor(FMath::Lerp(FLinearColor(0.0019f, 0.0024f, 0.0048f), FLinearColor(0.10f, 0.10f, 0.13f), Dawn) * NightSense);
	Fog->SetFogMaxOpacity(FMath::Min(0.98f, FMath::Lerp(0.55f, 0.8f, Dawn) + 0.25f * RainCloud + 0.4f * Fogginess));

	if (DomeMID)
	{
		// The star map's sky is ~0.004 blue; stars up to 1. At dawn the map fades and the height fog,
		// which now reaches the dome, brightens into the morning sky (thinnest overhead, so the last
		// stars hang on at the zenith).
		const FLinearColor Night(0.7f, 0.85f, 1.f);
		DomeMID->SetVectorParameterValue(TEXT("Color"), Night * (1.f - 0.85f * Darkness) * (1.f - 0.95f * Dawn) * NightSense * (1.f - 0.93f * Cloud));
		// Once it is light, the dome steps aside so the atmosphere draws the morning sky itself.
		Dome->SetVisibility(Dawn < 0.75f);
	}
	if (MoonMID)
	{
		MoonMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.9f, 0.92f, 1.f) * 8.f * NightSense * (1.f - 0.97f * Cloud));
	}

	// Re-capture the sky light when the sky has changed noticeably.
	CaptureDelay -= DeltaSeconds;
	if (CaptureDelay <= 0.f && FMath::Abs(Dawn - LastCaptureDawn) > 0.04f)
	{
		LastCaptureDawn = Dawn;
		SkyLight->RecaptureSky();
	}
}
