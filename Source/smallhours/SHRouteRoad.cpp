#include "SHRouteRoad.h"
#include "SHAssets.h"
#include "SHRoadMath.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "ProceduralMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Compression.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

using namespace SHRoadMath;

namespace
{
	float CatmullRom(float P0, float P1, float P2, float P3, float T)
	{
		const float T2 = T * T, T3 = T2 * T;
		return 0.5f * ((2.f * P1) + (-P0 + P2) * T + (2.f * P0 - 5.f * P1 + 4.f * P2 - P3) * T2 + (-P0 + 3.f * P1 - 3.f * P2 + P3) * T3);
	}

	/** Vertex colours are stored as 8-bit linear values: keep the square root (the material squares it back). */
	FLinearColor Enc(const FLinearColor& C)
	{
		return FLinearColor(FMath::Sqrt(FMath::Max(C.R, 0.f)), FMath::Sqrt(FMath::Max(C.G, 0.f)), FMath::Sqrt(FMath::Max(C.B, 0.f)), FMath::Clamp(C.A, 0.f, 1.f));
	}

	FLinearColor FromSRGB(int32 R, int32 G, int32 B)
	{
		return FLinearColor(FColor(uint8(R), uint8(G), uint8(B)));
	}

	/** min / max with the corner rounded over K (polynomial smooth min). */
	float RoundMin(float A, float B, float K)
	{
		if (K < 1.f) return FMath::Min(A, B);
		const float H = FMath::Max(K - FMath::Abs(A - B), 0.f) / K;
		return FMath::Min(A, B) - H * H * K * 0.25f;
	}

	float RoundMax(float A, float B, float K)
	{
		return -RoundMin(-A, -B, K);
	}

	struct FPalette
	{
		FLinearColor Grass, GrassGreen, Scrub, Floor, Canopy, Bare, Rock, Sand, Built, Bed;
	};

	// Big Sur in early autumn: golden grass on the bluffs, dark coastal scrub, oaks and redwoods in the canyons,
	// grey-brown Franciscan rock and dark sand.
	const FPalette& CoastPalette()
	{
		static const FPalette P = {
			FromSRGB(150, 126, 82), FromSRGB(112, 114, 66), FromSRGB(70, 80, 52), FromSRGB(70, 66, 44), FromSRGB(44, 62, 36),
			FromSRGB(146, 134, 116), FromSRGB(116, 106, 94), FromSRGB(150, 136, 112), FromSRGB(120, 118, 114), FromSRGB(96, 90, 78)};
		return P;
	}

	// Lake Tahoe's east shore in summer: decomposed granite and pine needles, manzanita, Jeffrey pine forest,
	// pale granite and white sand.
	const FPalette& SierraPalette()
	{
		static const FPalette P = {
			FromSRGB(128, 118, 78), FromSRGB(104, 114, 62), FromSRGB(78, 90, 54), FromSRGB(108, 88, 66), FromSRGB(38, 56, 34),
			FromSRGB(122, 106, 86), FromSRGB(126, 120, 110), FromSRGB(190, 174, 144), FromSRGB(112, 108, 102), FromSRGB(170, 156, 124)};
		return P;
	}

	constexpr float Bench = 750.f;   // the road's own ground: asphalt, shoulder and ditch (cm from the centreline)
}

ASHRouteRoad::ASHRouteRoad()
{
	NumTileLevels = 6;               // 256 m ... 8192 m tiles
	TileRangeCm = 2600000.0;         // terrain out to 26 km: the far side of the lake, the coast range
	bWhiteReflectors = true;
	ChevronCurvature = 1.f / 110.f;
}

// ---------------------------------------------------------------------------------------------
// Loading

bool ASHRouteRoad::LoadRoute()
{
	const FString Path = FPaths::ProjectContentDir() / TEXT("Routes") / (RouteId + TEXT(".shroute"));
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *Path) || Bytes.Num() < 12 || FMemory::Memcmp(Bytes.GetData(), "SHRT", 4) != 0)
	{
		UE_LOG(LogTemp, Error, TEXT("SmallHours route: could not read %s"), *Path);
		return false;
	}
	uint32 Version = 0, HLen = 0;
	FMemory::Memcpy(&Version, Bytes.GetData() + 4, 4);
	FMemory::Memcpy(&HLen, Bytes.GetData() + 8, 4);
	if (12 + int64(HLen) > Bytes.Num()) return false;
	const FString HeaderText = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Bytes.GetData() + 12), int32(HLen)));
	TSharedPtr<FJsonObject> H;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(HeaderText), H) || !H.IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("SmallHours route: bad header in %s"), *Path);
		return false;
	}
	const int64 BlobBase = 12 + int64(HLen);
	const TSharedPtr<FJsonObject> Blobs = H->GetObjectField(TEXT("blobs"));
	auto Blob = [&](const TCHAR* Name, int64 RawSize, void* Out) -> bool
	{
		const TSharedPtr<FJsonObject>* B = nullptr;
		if (!Blobs->TryGetObjectField(Name, B)) return false;
		const int64 Off = int64((*B)->GetNumberField(TEXT("offset"))), Size = int64((*B)->GetNumberField(TEXT("size")));
		if (BlobBase + Off + Size > Bytes.Num()) return false;
		return FCompression::UncompressMemory(NAME_Zlib, Out, RawSize, Bytes.GetData() + BlobBase + Off, Size);
	};
	auto LoadGrid = [&](const TCHAR* Field, const TCHAR* ZName, const TCHAR* CoverName, FGrid& G) -> bool
	{
		const TSharedPtr<FJsonObject> O = H->GetObjectField(Field);
		G.X0 = O->GetNumberField(TEXT("x0"));
		G.Y0 = O->GetNumberField(TEXT("y0"));
		G.Cell = O->GetNumberField(TEXT("cell"));
		G.NX = int32(O->GetNumberField(TEXT("nx")));
		G.NY = int32(O->GetNumberField(TEXT("ny")));
		G.ZMin = O->GetNumberField(TEXT("zmin"));
		G.ZScale = O->GetNumberField(TEXT("zscale"));
		G.Z.SetNumUninitialized(G.NX * G.NY);
		G.Cover.SetNumUninitialized(G.NX * G.NY);
		return Blob(ZName, int64(G.NX) * G.NY * 2, G.Z.GetData()) && Blob(CoverName, int64(G.NX) * G.NY, G.Cover.GetData());
	};
	if (!LoadGrid(TEXT("fine"), TEXT("fine"), TEXT("fine_cover"), Fine) || !LoadGrid(TEXT("far"), TEXT("far"), TEXT("far_cover"), Far))
	{
		UE_LOG(LogTemp, Error, TEXT("SmallHours route: bad grids in %s"), *Path);
		return false;
	}
	const int32 N = int32(H->GetNumberField(TEXT("count")));
	TArray<float> Raw;
	Raw.SetNumUninitialized(N * 4);
	if (N < 8 || !Blob(TEXT("samples"), int64(N) * 16, Raw.GetData())) return false;

	Title = H->GetStringField(TEXT("title"));
	Place = H->GetStringField(TEXT("place"));
	H->TryGetStringField(TEXT("attribution"), Attribution);
	H->TryGetStringField(TEXT("biome"), Biome);
	bCoast = Biome != TEXT("sierra");
	const TSharedPtr<FJsonObject> Origin = H->GetObjectField(TEXT("origin"));
	OriginLat = Origin->GetNumberField(TEXT("lat"));
	OriginLon = Origin->GetNumberField(TEXT("lon"));
	StartD = float(H->GetNumberField(TEXT("start"))) * 100.f;
	FinishD = float(H->GetNumberField(TEXT("finish"))) * 100.f;
	const TArray<TSharedPtr<FJsonValue>>& Water = H->GetArrayField(TEXT("water"));
	if (Water.Num() > 0)
	{
		const TSharedPtr<FJsonObject> W = Water[0]->AsObject();
		WaterLevel = float(W->GetNumberField(TEXT("z"))) * 100.f;
		bLake = W->GetStringField(TEXT("kind")) == TEXT("lake");
	}
	for (const TSharedPtr<FJsonValue>& V : H->GetArrayField(TEXT("bridges")))
	{
		const TSharedPtr<FJsonObject> B = V->AsObject();
		FSHRouteBridge Br;
		Br.Name = B->GetStringField(TEXT("name"));
		Br.D0 = float(B->GetNumberField(TEXT("d0"))) * 100.f;
		Br.D1 = float(B->GetNumberField(TEXT("d1"))) * 100.f;
		Br.Height = float(B->GetNumberField(TEXT("height"))) * 100.f;
		Bridges.Add(Br);
	}
	for (const TSharedPtr<FJsonValue>& V : H->GetArrayField(TEXT("features")))
	{
		const TSharedPtr<FJsonObject> F = V->AsObject();
		FSHRoutePlace P;
		P.Name = F->GetStringField(TEXT("name"));
		P.Kind = F->GetStringField(TEXT("kind"));
		P.Distance = float(F->GetNumberField(TEXT("d"))) * 100.f;
		P.Pos = FVector2D(F->GetNumberField(TEXT("x")), F->GetNumberField(TEXT("y"))) * 100.0;
		P.Offset = float(F->GetNumberField(TEXT("off"))) * 100.f;
		Places.Add(P);
	}

	Samples.Reset();
	Bridge.SetNumZeroed(N);
	for (int32 I = 0; I < N; ++I)
	{
		FSample S;
		S.P = FVector(Raw[I * 4] * 100.0, Raw[I * 4 + 1] * 100.0, Raw[I * 4 + 2] * 100.0);
		S.ZRaw = float(S.P.Z);
		S.Cliff = 0.f;
		S.Shelf = 0.f;
		Bridge[I] = Raw[I * 4 + 3] > 0.5f ? 1 : 0;
		Samples.Add(S);
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: %s (%s), %d samples, %.2f km, stage %.2f km, fine grid %dx%d @ %.0f m, far %dx%d @ %.0f m, %d bridges, %d places"),
		*Title, *Place, N, (N - 1) * ZenStep / 100000.f, (FinishD - StartD) / 100000.f, Fine.NX, Fine.NY, Fine.Cell, Far.NX, Far.NY, Far.Cell, Bridges.Num(), Places.Num());
	return true;
}

void ASHRouteRoad::PrepareSamples()
{
	const int32 N = Samples.Num();
	// Tangents from the neighbours, curvature from the change of heading (smoothed over +-12 m).
	TArray<float> Psi;
	Psi.SetNum(N);
	for (int32 I = 0; I < N; ++I)
	{
		const FVector D = Samples[FMath::Min(I + 1, N - 1)].P - Samples[FMath::Max(I - 1, 0)].P;
		const FVector2D T = FVector2D(D.X, D.Y).GetSafeNormal();
		Samples[I].T = T.IsNearlyZero() ? FVector2D(1, 0) : T;
		Psi[I] = FMath::Atan2(Samples[I].T.Y, Samples[I].T.X);
	}
	TArray<float> K;
	K.SetNumZeroed(N);
	for (int32 I = 1; I < N - 1; ++I)
	{
		K[I] = FMath::FindDeltaAngleRadians(Psi[I - 1], Psi[I + 1]) / (2.f * ZenStep / 100.f);
	}
	for (int32 I = 0; I < N; ++I)
	{
		float Sum = 0.f, W = 0.f;
		for (int32 J = -3; J <= 3; ++J)
		{
			if (I + J < 0 || I + J >= N) continue;
			const float Wj = 4.f - FMath::Abs(J);
			Sum += K[I + J] * Wj;
			W += Wj;
		}
		Samples[I].K = Sum / W;
	}

	Base = 0;
	Hash.Reset();
	for (int32 I = 0; I < N; ++I) Hash.FindOrAdd(HashCell(Samples[I].P.X, Samples[I].P.Y)).Add(I);
	Finalized = N;
	for (int32 I = 0; I < N; ++I) ComputeExtents(I);

	// Guardrails where the ground falls away steeply beside the road (not on the bridges, which have parapets).
	Rails.SetNumZeroed(N);
	for (int32 I = 0; I < N; ++I)
	{
		if (Bridge[I]) continue;
		const FSample& S = Samples[I];
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector2D R = S.R() * float(Side);
			auto DropAt = [&](float L) { return float(S.P.Z) - DataHeight(S.P.X + R.X * L, S.P.Y + R.Y * L); };
			const bool bSteep = DropAt(1100.f) > 450.f || DropAt(1600.f) > 750.f || DropAt(2400.f) > 1300.f;
			const bool bWater = DataHeight(S.P.X + R.X * 1600.f, S.P.Y + R.Y * 1600.f) < WaterLevel + 50.f && float(S.P.Z) - WaterLevel < 1500.f;
			if (bSteep || bWater) Rails[I] |= Side < 0 ? 1 : 2;
		}
	}
	// No short pieces or short gaps.
	for (int32 Bit = 1; Bit <= 2; Bit <<= 1)
	{
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const bool bFill = Pass == 0;
			int32 I = 0;
			while (I < N)
			{
				const bool bOn = (Rails[I] & Bit) != 0;
				int32 J = I;
				while (J + 1 < N && ((Rails[J + 1] & Bit) != 0) == bOn) ++J;
				const int32 Len = J - I + 1;
				if (bFill && !bOn && Len < 10 && I > 0 && J < N - 1) for (int32 Q = I; Q <= J; ++Q) if (!Bridge[Q]) Rails[Q] |= Bit;
				if (!bFill && bOn && Len < 12) for (int32 Q = I; Q <= J; ++Q) Rails[Q] &= ~Bit;
				I = J + 1;
			}
		}
	}
	// Where the ground falls away beside the road (the sea side of a cliff road, a vista point), the road's own
	// smoothing can leave a lip of natural ground a little above the road. A real road would have graded it off,
	// and from the driver's seat it hides the view, so GroundZ keeps the ground there at road level.
	{
		TArray<FVector2f> Raw;
		Raw.SetNumZeroed(N);
		for (int32 I = 0; I < N; ++I)
		{
			const FSample& S = Samples[I];
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const FVector2D R = S.R() * float(Side);
				auto DropAt = [&](float L) { return float(S.P.Z) - DataHeight(S.P.X + R.X * L, S.P.Y + R.Y * L); };
				const float W = FMath::Clamp((0.5f * (DropAt(3000.f) + DropAt(4500.f)) - 300.f) / 600.f, 0.f, 1.f);
				(Side < 0 ? Raw[I].X : Raw[I].Y) = W;
			}
		}
		Downhill.SetNumZeroed(N);
		for (int32 I = 0; I < N; ++I)
		{
			FVector2f Sum(0.f, 0.f);
			int32 Count = 0;
			for (int32 J = FMath::Max(0, I - 8); J <= FMath::Min(N - 1, I + 8); ++J, ++Count) Sum += Raw[J];
			Downhill[I] = Sum / float(Count);
		}
	}
	int32 RailCount = 0;
	for (uint8 B : Rails) RailCount += (B & 1) + ((B >> 1) & 1);
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: guardrail along %.1f km"), RailCount * ZenStep / 100000.f);
}

// ---------------------------------------------------------------------------------------------
// Build

UMaterialInterface* ASHRouteRoad::Stone(const FLinearColor& Color, float Detail, float Layers, float Scale, float Roughness, float Metallic)
{
	static const TCHAR* Path = TEXT("/Game/Environment/Materials/M_SH_Stone.M_SH_Stone");
	UMaterialInterface* StoneBase = LoadObject<UMaterialInterface>(nullptr, Path);
	if (!StoneBase) return SHAssets::Lit(this, Color);
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(StoneBase, this);
	M->SetVectorParameterValue(TEXT("Color"), Color);
	M->SetScalarParameterValue(TEXT("Detail"), Detail);
	M->SetScalarParameterValue(TEXT("Layers"), Layers);
	M->SetScalarParameterValue(TEXT("Scale"), Scale);
	M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
	M->SetScalarParameterValue(TEXT("Metallic"), Metallic);
	return M;
}

void ASHRouteRoad::Build()
{
	const double T0 = FPlatformTime::Seconds();
	LoadAssets();
	if (UMaterialInterface* Terrain = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Terrain.M_SH_Terrain"))) GroundMat = Terrain;
	WaterMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Water.M_SH_Water"));
	if (!WaterMat) WaterMat = SHAssets::Lit(this, FLinearColor(0.01f, 0.05f, 0.09f));
	SHAssets::KeepTexturesResident(GroundMat);
	SHAssets::KeepTexturesResident(WaterMat);
	// Daylight road: grey Californian asphalt, white edge lines, double yellow centre line.
	AsphaltMat = SHAssets::Surface(this, FLinearColor(0.15f, 0.15f, 0.155f));
	ShoulderMat = SHAssets::Surface(this, FLinearColor(0.19f, 0.18f, 0.165f));
	MarksMat = SHAssets::Lit(this, FLinearColor(0.75f, 0.75f, 0.72f));
	CentreMat = SHAssets::Lit(this, FLinearColor(0.85f, 0.55f, 0.04f));
	// Weathered concrete, galvanized guardrail steel (M_SH_Stone, from Scripts/sh_build_route_materials.py).
	ConcreteMat = Stone(FLinearColor(0.30f, 0.29f, 0.27f), 0.45f, 0.f, 300.f, 0.9f, 0.f);
	PostMat = SHAssets::Lit(this, FLinearColor(0.70f, 0.70f, 0.68f));
	ChevronMat = SHAssets::Lit(this, FLinearColor(0.80f, 0.62f, 0.03f));   // yellow warning boards
	RailMat = Stone(FLinearColor(0.30f, 0.31f, 0.32f), 0.25f, 0.f, 400.f, 0.55f, 1.f);
	RailPostMat = Stone(FLinearColor(0.28f, 0.28f, 0.29f), 0.3f, 0.f, 300.f, 0.6f, 1.f);

	if (!LoadRoute())
	{
		// Nothing to drive on otherwise: a straight road over flat ground.
		Samples.Reset();
		Bridge.Reset();
		for (int32 I = 0; I < 600; ++I)
		{
			FSample S;
			S.P = FVector(I * ZenStep, 0.0, 0.0);
			Samples.Add(S);
			Bridge.Add(0);
		}
		Fine = FGrid();
		Far = FGrid();
		Far.NX = Far.NY = 2;
		Far.Z.SetNumZeroed(4);
		Far.Cover.Init(30, 4);
		Far.X0 = Far.Y0 = -10000.0;
		Far.Cell = 20000.0;
		StartD = 2000.f;
		FinishD = 200000.f;
		Title = TEXT("(route missing)");
	}
	else
	{
		bLoaded = true;
	}
	const FPalette& Pal = bCoast ? CoastPalette() : SierraPalette();
	VergeMat = SHAssets::Surface(this, Pal.Bare * 0.85f);
	// Big Sur's weathered sandstone and schist, the Sierra's pale granite.
	RockMat = bCoast ? Stone(FromSRGB(100, 93, 84), 1.f, 0.8f, 220.f, 0.88f, 0.f) : Stone(FromSRGB(118, 114, 106), 1.f, 0.15f, 260.f, 0.8f, 0.f);
	// Roadside trees: Big Sur's canyons are wooded, Tahoe's Jeffrey pine forest is open.
	if (!bNearTreeOverride) NearTreeKeep = bCoast ? 0.55f : 0.35f;
	PrepareSamples();
	BuildBridges();
	BuildEnds();
	BuildLandmarks();

	FocusIndex = FMath::Clamp(int32(StartD / ZenStep), 0, Samples.Num() - 1);
	Focus = Samples[FocusIndex].P;
	UpdateStreaming(0.0, true);
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: built in %.2fs  %s"), FPlatformTime::Seconds() - T0, *GetStats());
}

// ---------------------------------------------------------------------------------------------
// Terrain

float ASHRouteRoad::DataHeight(double X, double Y) const
{
	const double Xm = X / 100.0, Ym = Y / 100.0;
	float FarH = 0.f;
	if (Far.NX >= 2)
	{
		const double U = FMath::Clamp((Xm - Far.X0) / Far.Cell, 0.0, Far.NX - 1.001), V = FMath::Clamp((Ym - Far.Y0) / Far.Cell, 0.0, Far.NY - 1.001);
		const int32 IX = FMath::FloorToInt(U), IY = FMath::FloorToInt(V);
		const float TU = float(U - IX), TV = float(V - IY);
		FarH = FMath::Lerp(FMath::Lerp(Far.H(IX, IY), Far.H(IX + 1, IY), TU), FMath::Lerp(Far.H(IX, IY + 1), Far.H(IX + 1, IY + 1), TU), TV);
	}
	if (Fine.NX < 4) return FarH * 100.f;
	const double U = (Xm - Fine.X0) / Fine.Cell, V = (Ym - Fine.Y0) / Fine.Cell;
	if (U < 1.0 || V < 1.0 || U > Fine.NX - 3.0 || V > Fine.NY - 3.0) return FarH * 100.f;
	const int32 IX = FMath::FloorToInt(U), IY = FMath::FloorToInt(V);
	const float TU = float(U - IX), TV = float(V - IY);
	float Rows[4];
	for (int32 J = 0; J < 4; ++J)
	{
		const int32 Row = IY - 1 + J;
		Rows[J] = CatmullRom(Fine.H(IX - 1, Row), Fine.H(IX, Row), Fine.H(IX + 1, Row), Fine.H(IX + 2, Row), TU);
	}
	const float FineH = CatmullRom(Rows[0], Rows[1], Rows[2], Rows[3], TV);
	// Fade into the coarse grid over the last 300 m of the fine one.
	const double Edge = FMath::Min(FMath::Min(U - 1.0, Fine.NX - 3.0 - U), FMath::Min(V - 1.0, Fine.NY - 3.0 - V)) * Fine.Cell;
	return FMath::Lerp(FarH, FineH, SmoothStep01(float(Edge / 300.0))) * 100.f;
}

uint8 ASHRouteRoad::CoverAt(double X, double Y) const
{
	const double Xm = X / 100.0, Ym = Y / 100.0;
	if (Fine.NX > 0)
	{
		const int32 IX = FMath::RoundToInt((Xm - Fine.X0) / Fine.Cell), IY = FMath::RoundToInt((Ym - Fine.Y0) / Fine.Cell);
		if (IX >= 0 && IY >= 0 && IX < Fine.NX && IY < Fine.NY) return Fine.Cover[IY * Fine.NX + IX];
	}
	if (Far.NX > 0)
	{
		const int32 IX = FMath::Clamp(FMath::RoundToInt((Xm - Far.X0) / Far.Cell), 0, Far.NX - 1), IY = FMath::Clamp(FMath::RoundToInt((Ym - Far.Y0) / Far.Cell), 0, Far.NY - 1);
		return Far.Cover[IY * Far.NX + IX];
	}
	return 30;
}

float ASHRouteRoad::GroundZ(const FNearGrid& G, double X, double Y) const
{
	const float H = DataHeight(X, Y);
	int32 I; float Lat, Dist, RoadZ;
	if (!Nearest(G, X, Y, I, Lat, Dist, RoadZ)) return H;
	const FSample& S = At(I);
	const float Ext = Lat < 0.f ? S.ExtL : S.ExtR;
	if (Dist >= Ext) return H;
	if (IsBridge(I))
	{
		// Clear ground under the deck; the abutments close the gap at the ends.
		return Dist < 900.f ? FMath::Min(H, RoadZ - 300.f) : H;
	}
	const float A = FMath::Abs(Lat);
	float Near;
	if (A <= Bench)
	{
		Near = RoadZ + ProfileZ(Lat);
	}
	else
	{
		// Cut into the hillside above, filled below, at the steepest the ground stands at.
		const float D = A - Bench;
		const float Edge = RoadZ + ProfileZ(Bench);
		const float Cut = bCoast ? 1.5f : 1.25f, Fill = bCoast ? 1.25f : 0.95f;
		// On a side that falls away, no lip above the road within the first 25-45 m (see Downhill).
		const float Dn = Downhill.IsValidIndex(I - Base) ? (Lat < 0.f ? Downhill[I - Base].X : Downhill[I - Base].Y) * (1.f - SmoothStep01((D - 2500.f) / 2000.f)) : 0.f;
		const float Up = Edge + FMath::Lerp(Cut, 0.04f, Dn) * D, Down = Edge - Fill * D;
		// Rounded where the cut meets the hillside and the fill meets the slope below, so the crease never
		// zigzags along the terrain mesh's triangles.
		const float K = FMath::Min(400.f, D);
		Near = RoundMax(Down, RoundMin(H, Up, K), K);
	}
	// Back to the data towards the edge of the road's reach (halfway to another leg of the road).
	const float Blend = FMath::Min(4000.f, 0.5f * Ext);
	float Out = FMath::Lerp(Near, H, SmoothStep01((Dist - (Ext - Blend)) / Blend));
	if (Dist < 820.f) Out = FMath::Min(Out, RoadZ + ProfileZ(Lat) - 25.f);
	return Out;
}

float ASHRouteRoad::VergeZ(int32 G, float Lat) const
{
	return ProfileZ(Lat) - 6.f;
}

bool ASHRouteRoad::RailAt(int32 G, int32 Side) const
{
	const int32 L = G - Base;
	if (!Rails.IsValidIndex(L)) return false;
	return (Rails[L] & (Side < 0 ? 1 : 2)) != 0;
}

FLinearColor ASHRouteRoad::GroundColor(double X, double Y, float Z, float NormalZ, int32 Level) const
{
	const FPalette& P = bCoast ? CoastPalette() : SierraPalette();
	const uint8 Cover = CoverAt(X, Y);
	const FVector2D Pm(X / 100.0, Y / 100.0);
	const float Patch = FMath::PerlinNoise2D(Pm / 140.0) * 0.6f + FMath::PerlinNoise2D(Pm / 37.0) * 0.4f;   // -1..1
	FLinearColor C;
	switch (Cover)
	{
	case 10:  // trees: forest floor under them, canopy when seen from far away
		C = FMath::Lerp(P.Floor, P.Canopy, Level >= 3 ? 1.f : (Level == 2 ? 0.6f : 0.25f));
		break;
	case 20:  // shrubland
		C = FMath::Lerp(P.Scrub, P.Grass, 0.25f + 0.2f * Patch);
		break;
	case 30: case 40: case 90: case 100:  // grass, fields, wetland, moss
		C = FMath::Lerp(P.Grass, P.GrassGreen, FMath::Clamp(0.35f + 0.45f * Patch, 0.f, 1.f));
		break;
	case 50:
		C = P.Built;
		break;
	case 60: case 70:
		C = P.Bare;
		break;
	case 80:
		C = P.Bed;
		break;
	default:
		C = P.Grass;
		break;
	}
	// Steep ground is bare rock; the waterline is sand.
	const float Steep = SmoothStep01((0.82f - NormalZ) / 0.16f);
	C = FMath::Lerp(C, P.Rock * (0.9f + 0.2f * Patch), Steep);
	if (WaterLevel > -1e8f)
	{
		const float Above = Z - WaterLevel;
		const float Beach = 1.f - SmoothStep01((Above - (bLake ? 150.f : 250.f)) / 200.f);
		C = FMath::Lerp(C, bCoast ? FMath::Lerp(P.Sand, P.Rock, Steep) : FMath::Lerp(P.Sand, P.Bare, Steep), Beach * (Above > -100.f ? 1.f : 0.f));
		if (Above < -100.f) C = P.Bed;
	}
	return C * (0.92f + 0.16f * Patch);
}

void ASHRouteRoad::ColorTile(const FIntVector& Key, FMeshBuffers& B)
{
	for (int32 I = 0; I < B.V.Num(); ++I)
	{
		B.C[I] = Enc(GroundColor(B.V[I].X, B.V[I].Y, float(B.V[I].Z), float(B.N[I].Z), Key.X));
	}
}

void ASHRouteRoad::TileExtras(const FIntVector& Key, const FBox2D& Rect, double Cell, int32 N, const TArray<float>& Z, UProceduralMeshComponent* Mesh)
{
	if (WaterLevel < -1e8f || !Mesh) return;
	const int32 NR = N + 2;
	auto ZAt = [&](int32 IX, int32 IY) { return Z[(IY + 1) * NR + IX + 1]; };
	FMeshBuffers W;
	TArray<int32> Index;
	Index.Init(-1, N * N);
	const float Margin = 60.f;
	// Shallow water over sand is clear turquoise; deep water dark blue. The sea is greener near the rocks.
	// (Water's own colour is dark: the sky's reflection, from the material, does the rest.)
	const FLinearColor Shallow = bLake ? FromSRGB(40, 128, 126) : FromSRGB(56, 108, 98);
	const FLinearColor Mid = bLake ? FromSRGB(18, 84, 122) : FromSRGB(28, 78, 92);
	const FLinearColor Deep = bLake ? FromSRGB(8, 32, 78) : FromSRGB(14, 40, 64);
	auto Vertex = [&](int32 IX, int32 IY)
	{
		int32& Idx = Index[IY * N + IX];
		if (Idx >= 0) return Idx;
		const float Depth = (WaterLevel - ZAt(IX, IY)) / 100.f;   // m (negative: the vertex is over dry land)
		FLinearColor C = Depth < 4.f ? FMath::Lerp(Shallow, Mid, SmoothStep01(Depth / 4.f))
			: FMath::Lerp(Mid, Deep, SmoothStep01((Depth - 4.f) / (bLake ? 30.f : 25.f)));
		// Alpha: surf and ripples along the shore.
		C.A = 1.f - SmoothStep01(Depth / (bLake ? 0.6f : 2.5f));
		Idx = W.Add(FVector(Rect.Min.X + IX * Cell, Rect.Min.Y + IY * Cell, WaterLevel), FVector::UpVector);
		W.C[Idx] = Enc(C);
		return Idx;
	};
	for (int32 IY = 0; IY < N - 1; ++IY)
	{
		for (int32 IX = 0; IX < N - 1; ++IX)
		{
			const float Lo = FMath::Min(FMath::Min(ZAt(IX, IY), ZAt(IX + 1, IY)), FMath::Min(ZAt(IX, IY + 1), ZAt(IX + 1, IY + 1)));
			if (Lo > WaterLevel + Margin) continue;
			W.Quad(Vertex(IX, IY), Vertex(IX, IY + 1), Vertex(IX + 1, IY), Vertex(IX + 1, IY + 1));
		}
	}
	if (W.T.Num() == 0)
	{
		Mesh->ClearMeshSection(1);
		return;
	}
	Mesh->CreateMeshSection_LinearColor(1, W.V, W.T, W.N, W.UV, W.C, W.Tan, false);
	Mesh->SetMaterial(1, WaterMat);
}

// ---------------------------------------------------------------------------------------------
// Vegetation

struct ASHRouteRoad::FDress
{
	ASHRouteRoad* Road = nullptr;
	FChunk* Out = nullptr;
	UInstancedStaticMeshComponent* Conifers = nullptr;
	UInstancedStaticMeshComponent* Broadleaf = nullptr;
	UInstancedStaticMeshComponent* Shrubs = nullptr;
	UInstancedStaticMeshComponent* Plants = nullptr;
	UInstancedStaticMeshComponent* Rocks = nullptr;
	UInstancedStaticMeshComponent* RocksSolid = nullptr;
	UInstancedStaticMeshComponent* Trunks = nullptr;
	float ConiferH = 1.f, BroadleafH = 1.f, ShrubH = 1.f, PlantH = 1.f, RockSize = 1.f;

	UInstancedStaticMeshComponent* Make(UStaticMesh* Mesh, UMaterialInterface* Mat, bool bCollide, bool bShadow)
	{
		if (!Mesh) return nullptr;
		UInstancedStaticMeshComponent* C = Road->NewISM(Mesh, Mat, bCollide, bShadow, Out->Parts);
		Road->SetupTreeISM(C);
		return C;
	}
	void Init(ASHRouteRoad* InRoad, FChunk& InOut, bool bNearRoad)
	{
		Road = InRoad;
		Out = &InOut;
		Conifers = Make(Road->ConiferMesh, nullptr, false, true);
		Broadleaf = Make(Road->BroadleafMesh, nullptr, false, true);
		Shrubs = Make(Road->ShrubMesh, nullptr, false, true);
		Plants = bNearRoad ? Make(Road->PlantMesh, nullptr, false, false) : nullptr;
		Rocks = Make(Road->BoulderMesh, Road->RockMat, false, true);
		RocksSolid = bNearRoad ? Make(Road->BoulderMesh, Road->RockMat, true, true) : nullptr;
		if (bNearRoad)
		{
			Trunks = Road->NewISM(SHAssets::Cylinder(), Road->TrunkMat, true, false, Out->Parts);
			Trunks->SetHiddenInGame(true);
		}
		if (Plants) Plants->SetCullDistances(5000, 7000);
		if (Shrubs) Shrubs->SetCullDistances(bNearRoad ? 25000 : 18000, bNearRoad ? 32000 : 24000);
		auto Height = [](UStaticMesh* M) { return M ? FMath::Max(float(M->GetBoundingBox().GetSize().Z), 1.f) : 1.f; };
		ConiferH = Height(Road->ConiferMesh);
		BroadleafH = Height(Road->BroadleafMesh);
		ShrubH = Height(Road->ShrubMesh);
		PlantH = Height(Road->PlantMesh);
		if (Road->BoulderMesh)
		{
			const FBox BB = Road->BoulderMesh->GetBoundingBox();
			RockSize = FMath::Max3(float(BB.GetSize().X), float(BB.GetSize().Y), 1.f);
		}
	}
};

void ASHRouteRoad::PlantAt(FDress& D, double X, double Y, float RoadDist, float Z, float Slope, uint8 Cover, FRandomStream& R, bool bNearRoad)
{
	if (Z < WaterLevel + 40.f) return;
	auto BaseZ = [](UStaticMesh* M) { return M ? float(M->GetBoundingBox().Min.Z) : 0.f; };
	auto Tree = [&](bool bBroad, float MinH, float MaxH)
	{
		UInstancedStaticMeshComponent* C = bBroad ? D.Broadleaf : D.Conifers;
		if (!C || RoadDist < 760.f || Slope > 1.0f) return;
		if (bNearRoad && R.FRand() > NearTreeKeep) return;
		UStaticMesh* M = C->GetStaticMesh();
		const float Target = R.FRandRange(MinH, MaxH);
		const float S = Target / (bBroad ? D.BroadleafH : D.ConiferH);
		const FRotator Rot(R.FRandRange(-2.f, 2.f), R.FRandRange(0.f, 360.f), R.FRandRange(-2.f, 2.f));
		C->AddInstance(FTransform(Rot, FVector(X, Y, Z - 25.f - BaseZ(M) * S), FVector(S * R.FRandRange(0.9f, 1.15f), S * R.FRandRange(0.9f, 1.15f), S)), true);
		if (D.Trunks && RoadDist < 4500.f)
		{
			const float TrunkR = Target * 0.016f;
			D.Trunks->AddInstance(FTransform(FRotator::ZeroRotator, FVector(X, Y, Z + 200.f), FVector(TrunkR * 2 / 100.f, TrunkR * 2 / 100.f, 4.f)), true);
		}
	};
	auto Low = [&](UInstancedStaticMeshComponent* C, float MeshH, float MinH, float MaxH)
	{
		if (!C || RoadDist < 650.f || Slope > 1.3f) return;
		const float S = R.FRandRange(MinH, MaxH) / MeshH;
		C->AddInstance(FTransform(FRotator(0, R.FRandRange(0.f, 360.f), 0), FVector(X, Y, Z - 5.f - BaseZ(C->GetStaticMesh()) * S), FVector(S)), true);
	};
	auto Rock = [&](float MinS, float MaxS, float Sink)
	{
		if (!D.Rocks || RoadDist < 700.f) return;
		const float Size = R.FRandRange(MinS, MaxS);
		const float S = Size / D.RockSize;
		const FRotator Rot(R.FRandRange(-25.f, 25.f), R.FRandRange(0.f, 360.f), R.FRandRange(-25.f, 25.f));
		const FBox BB = BoulderMesh->GetBoundingBox();
		const FVector Loc(X, Y, Z - BB.Min.Z * S - Sink * Size);
		((D.RocksSolid && RoadDist < 1500.f) ? D.RocksSolid : D.Rocks)->AddInstance(FTransform(Rot, Loc, FVector(S, S, S * R.FRandRange(0.6f, 1.0f))), true);
	};
	const float U = R.FRand();
	if (bCoast)
	{
		switch (Cover)
		{
		case 10:
			if (U < 0.42f) Tree(false, 16.f * 100.f, 34.f * 100.f);          // redwood and cypress
			else if (U < 0.82f) Tree(true, 7.f * 100.f, 13.f * 100.f);       // coast live oak
			else if (U < 0.95f) Low(D.Shrubs, D.ShrubH, 150.f, 350.f);
			break;
		case 20:
			if (U < 0.62f) Low(D.Shrubs, D.ShrubH, 110.f, 260.f);
			else if (U < 0.68f) Tree(true, 5.f * 100.f, 9.f * 100.f);
			else if (U < 0.8f && bNearRoad) Low(D.Plants, D.PlantH, 40.f, 100.f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.10f) Low(D.Shrubs, D.ShrubH, 80.f, 180.f);
			else if (U < 0.45f && bNearRoad) Low(D.Plants, D.PlantH, 35.f, 80.f);
			else if (U < 0.465f) Tree(true, 6.f * 100.f, 11.f * 100.f);
			else if (U < 0.48f && Slope > 0.4f) Rock(120.f, 400.f, 0.35f);
			break;
		case 60:
			if (U < 0.3f) Rock(150.f, 600.f, 0.3f);
			else if (U < 0.42f) Low(D.Shrubs, D.ShrubH, 80.f, 160.f);
			break;
		default:
			break;
		}
	}
	else
	{
		switch (Cover)
		{
		case 10:
			if (U < 0.66f) Tree(false, 14.f * 100.f, 32.f * 100.f);          // Jeffrey pine, white fir
			else if (U < 0.70f) Tree(true, 7.f * 100.f, 12.f * 100.f);
			else if (U < 0.84f) Low(D.Shrubs, D.ShrubH, 80.f, 200.f);        // manzanita
			else if (U < 0.92f) Rock(150.f, 700.f, 0.3f);                    // granite
			break;
		case 20:
			if (U < 0.55f) Low(D.Shrubs, D.ShrubH, 80.f, 220.f);
			else if (U < 0.63f) Tree(false, 8.f * 100.f, 18.f * 100.f);
			else if (U < 0.75f) Rock(150.f, 500.f, 0.3f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.3f && bNearRoad) Low(D.Plants, D.PlantH, 30.f, 70.f);
			else if (U < 0.38f) Low(D.Shrubs, D.ShrubH, 70.f, 160.f);
			else if (U < 0.42f) Tree(false, 10.f * 100.f, 24.f * 100.f);
			break;
		case 60:
			if (U < 0.45f) Rock(200.f, 900.f, 0.3f);
			else if (U < 0.55f) Low(D.Shrubs, D.ShrubH, 70.f, 150.f);
			break;
		default:
			break;
		}
	}
}

void ASHRouteRoad::DressChunk(int32 G0, int32 G1, FChunk& Out, FRandomStream& R, const FNearGrid& NG)
{
	if (!ConiferMesh) return;
	FDress D;
	D.Init(this, Out, true);
	auto Ground = [&](double X, double Y) { return GroundZ(NG, X, Y); };
	auto Slope = [&](double X, double Y)
	{
		const float DX = Ground(X + 150.0, Y) - Ground(X - 150.0, Y);
		const float DY = Ground(X, Y + 150.0) - Ground(X, Y - 150.0);
		return FMath::Sqrt(DX * DX + DY * DY) / 300.f;
	};
	for (int32 G = G0; G < G1; ++G)
	{
		const FSample& S = At(G);
		const FVector2D T = S.T, Rt = S.R();
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const float Ext = Side < 0 ? S.ExtL : S.ExtR;
			for (int32 K = 0; K < 7; ++K)
			{
				const float Lat = K == 0 ? R.FRandRange(620.f, 1200.f) : R.FRandRange(1000.f + (K - 1) * 650.f, 1700.f + (K - 1) * 650.f);
				if (Lat > Ext + 3000.f) continue;
				const FVector2D P = FVector2D(S.P) + T * R.FRandRange(0.f, ZenStep) + Rt * (Side * Lat);
				int32 I; float L, Dist, RZ;
				const float RD = Nearest(NG, P.X, P.Y, I, L, Dist, RZ) ? Dist : 1e9f;
				const float Z = Ground(P.X, P.Y);
				PlantAt(D, P.X, P.Y, RD, Z, Slope(P.X, P.Y), CoverAt(P.X, P.Y), R, true);
			}
			// Granite boulders along the lake shore and in the shallows (Sand Harbor).
			if (bLake && R.FRand() < 0.5f)
			{
				const float Lat = R.FRandRange(1500.f, 9000.f);
				const FVector2D P = FVector2D(S.P) + T * R.FRandRange(0.f, ZenStep) + Rt * (Side * Lat);
				const float Z = DataHeight(P.X, P.Y);
				const float Above = Z - WaterLevel;
				if (Above > -250.f && Above < 400.f && D.Rocks)
				{
					const float Size = R.FRandRange(150.f, 650.f) * (Above < 0.f ? 0.8f : 1.f);
					const float Sc = Size / D.RockSize;
					const FBox BB = BoulderMesh->GetBoundingBox();
					D.Rocks->AddInstance(FTransform(FRotator(R.FRandRange(-20.f, 20.f), R.FRandRange(0.f, 360.f), R.FRandRange(-20.f, 20.f)),
						FVector(P.X, P.Y, Z - BB.Min.Z * Sc - 0.3f * Size), FVector(Sc, Sc, Sc * R.FRandRange(0.55f, 0.9f))), true);
				}
			}
		}
	}
}

void ASHRouteRoad::BuildForest(const FIntPoint& Cell)
{
	FChunk& Out = Forest.Add(Cell);
	if (!ConiferMesh) return;
	const double CellSize = 51200.0;
	const FBox2D Rect(FVector2D(Cell.X * CellSize, Cell.Y * CellSize), FVector2D((Cell.X + 1) * CellSize, (Cell.Y + 1) * CellSize));
	FNearGrid NG;
	MakeNearGrid(Rect, 17000.f + 500.f, NG);
	FRandomStream R(Cell.X * 92821 + Cell.Y * 68917 + 5);
	FDress D;
	D.Init(this, Out, false);
	for (int32 K = 0; K < 520; ++K)
	{
		const double X = R.FRandRange(Rect.Min.X, Rect.Max.X), Y = R.FRandRange(Rect.Min.Y, Rect.Max.Y);
		int32 I; float Lat, Dist, RZ;
		const float RD = Nearest(NG, X, Y, I, Lat, Dist, RZ) ? Dist : 1e9f;
		if (RD < 3800.f) continue;   // the road chunks plant the first 40 m
		const float Z = GroundZ(NG, X, Y);
		const float DX = GroundZ(NG, X + 150.0, Y) - GroundZ(NG, X - 150.0, Y), DY = GroundZ(NG, X, Y + 150.0) - GroundZ(NG, X, Y - 150.0);
		PlantAt(D, X, Y, RD, Z, FMath::Sqrt(DX * DX + DY * DY) / 300.f, CoverAt(X, Y), R, false);
		if (bLake && K % 4 == 0)
		{
			const float Above = Z - WaterLevel;
			if (Above > -250.f && Above < 350.f && D.Rocks)
			{
				const float Size = R.FRandRange(150.f, 600.f);
				const float Sc = Size / D.RockSize;
				const FBox BB = BoulderMesh->GetBoundingBox();
				D.Rocks->AddInstance(FTransform(FRotator(R.FRandRange(-20.f, 20.f), R.FRandRange(0.f, 360.f), 0.f), FVector(X, Y, Z - BB.Min.Z * Sc - 0.3f * Size), FVector(Sc, Sc, Sc * 0.7f)), true);
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Bridges, the ends of the road, landmarks

void ASHRouteRoad::BuildBridges()
{
	if (Bridges.Num() == 0) return;
	UInstancedStaticMeshComponent* Concrete = NewISM(SHAssets::Cube(), ConcreteMat, false, true, Fixed);
	UInstancedStaticMeshComponent* Walls = NewISM(SHAssets::Cube(), ConcreteMat, true, true, Fixed);
	auto Box = [](UInstancedStaticMeshComponent* C, const FVector& A, const FVector& B, float Width, float Depth, float Yaw = -1000.f)
	{
		// A box from A to B (its centreline), Width across, Depth up/down (cm).
		const FVector Dir = B - A;
		const float Len = float(Dir.Size());
		if (Len < 1.f) return;
		FRotator Rot = Dir.Rotation();
		if (Yaw > -999.f) Rot.Yaw = Yaw;
		C->AddInstance(FTransform(Rot, (A + B) * 0.5f, FVector(Len / 100.f, Width / 100.f, Depth / 100.f)), true);
	};
	auto Column = [](UInstancedStaticMeshComponent* C, const FVector& Bottom, float Top, float W, float L, float Yaw)
	{
		const float H = Top - float(Bottom.Z);
		if (H < 50.f) return;
		C->AddInstance(FTransform(FRotator(0, Yaw, 0), FVector(Bottom.X, Bottom.Y, Bottom.Z + H * 0.5f), FVector(L / 100.f, W / 100.f, H / 100.f)), true);
	};
	const float DeckHalf = 580.f;
	for (const FSHRouteBridge& Br : Bridges)
	{
		const int32 N = Samples.Num();
		const int32 GA = FMath::Clamp(FMath::CeilToInt(Br.D0 / ZenStep), 1, N - 2), GB = FMath::Clamp(FMath::FloorToInt(Br.D1 / ZenStep), GA + 1, N - 2);
		auto Pos = [&](int32 G, float Lat, float Up) { return At(G).P + FVector(At(G).R().X, At(G).R().Y, 0.0) * Lat + FVector(0, 0, Up); };
		auto Yaw = [&](int32 G) { return FMath::RadiansToDegrees(FMath::Atan2(At(G).T.Y, At(G).T.X)); };
		// Deck slab and parapets with posts.
		for (int32 G = GA - 1; G <= GB; ++G)
		{
			Box(Concrete, Pos(G, 0.f, -75.f), Pos(G + 1, 0.f, -75.f), DeckHalf * 2.f, 135.f);
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				// A balustrade, as on the 1932 arches: a curb, a top rail, open balusters, a pilaster every 12 m.
				const float L = Side * (DeckHalf - 20.f);
				Box(Walls, Pos(G, L, 12.f), Pos(G + 1, L, 12.f), 36.f, 44.f);
				Box(Walls, Pos(G, L, 92.f), Pos(G + 1, L, 92.f), 30.f, 20.f);
				for (float T : {0.25f, 0.75f})
				{
					const FVector B = FMath::Lerp(Pos(G, L, 30.f), Pos(G + 1, L, 30.f), T);
					Column(Concrete, B, float(B.Z) + 54.f, 20.f, 20.f, Yaw(G));
				}
				if ((G - GA) % 3 == 0) Column(Concrete, Pos(G, L, -10.f), float(At(G).P.Z) + 112.f, 44.f, 44.f, Yaw(G));
			}
		}
		// Abutments at both ends.
		for (int32 G : {GA - 1, GB + 1})
		{
			const FVector P = Pos(G, 0.f, 0.f);
			const float Ground = DataHeight(P.X, P.Y);
			Column(Concrete, FVector(P.X, P.Y, FMath::Min(Ground, float(P.Z)) - 600.f), float(P.Z) - 140.f, DeckHalf * 2.f + 60.f, 500.f, Yaw(G));
		}
		// Under the deck: an open-spandrel concrete arch over a deep canyon (Bixby Creek, Rocky Creek),
		// piers under a low one (Little Sur River).
		TArray<float> GroundZs;
		float Lowest = 1e9f;
		int32 GLow = GA;
		for (int32 G = GA; G <= GB; ++G)
		{
			const FVector P = Pos(G, 0.f, 0.f);
			GroundZs.Add(DataHeight(P.X, P.Y));
			if (GroundZs.Last() < Lowest) { Lowest = GroundZs.Last(); GLow = G; }
		}
		auto GroundOf = [&](int32 G) { return GroundZs[FMath::Clamp(G - GA, 0, GroundZs.Num() - 1)]; };
		const float DeckLow = float(At(GLow).P.Z);
		const float Height = DeckLow - Lowest;
		const float RibLat = 330.f;
		if (Height > 2500.f)
		{
			const float Spring = Lowest + 0.32f * Height;
			int32 SA = GLow, SB = GLow;
			while (SA > GA && GroundOf(SA - 1) < Spring) --SA;
			while (SB < GB && GroundOf(SB + 1) < Spring) ++SB;
			SA = FMath::Max(SA - 1, GA);
			SB = FMath::Min(SB + 1, GB);
			const float SpringA = FMath::Max(GroundOf(SA), Lowest), SpringB = FMath::Max(GroundOf(SB), Lowest);
			const int32 Segs = FMath::Max(12, (SB - SA) * 2);
			auto ArchAt = [&](float T, float Lat)
			{
				const float GF = FMath::Lerp(float(SA), float(SB), T);
				const int32 G = FMath::Clamp(FMath::FloorToInt(GF), SA, SB - 1);
				const FVector Deck = FMath::Lerp(Pos(G, Lat, 0.f), Pos(G + 1, Lat, 0.f), GF - G);
				const float Crown = float(Deck.Z) - 260.f;
				const float SpringZ = FMath::Lerp(SpringA, SpringB, T);
				return FVector(Deck.X, Deck.Y, SpringZ + (Crown - SpringZ) * (1.f - FMath::Square(2.f * T - 1.f)));
			};
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				for (int32 K = 0; K < Segs; ++K)
				{
					Box(Concrete, ArchAt(float(K) / Segs, Side * RibLat), ArchAt(float(K + 1) / Segs, Side * RibLat), 210.f, 280.f);
				}
				// Footings where the arch meets the canyon walls.
				for (float T : {0.f, 1.f})
				{
					const FVector F = ArchAt(T, Side * RibLat);
					Column(Concrete, F - FVector(0, 0, 500.f), float(F.Z) + 150.f, 420.f, 520.f, Yaw(T < 0.5f ? SA : SB));
				}
			}
			// Spandrel columns from the arch to the deck; tall piers outside it down to the canyon walls.
			for (int32 G = GA + 1; G < GB; G += 2)
			{
				const bool bOverArch = G > SA && G < SB;
				const float T = bOverArch ? float(G - SA) / float(SB - SA) : 0.f;
				for (int32 Side = -1; Side <= 1; Side += 2)
				{
					const FVector Top = Pos(G, Side * RibLat, -140.f);
					const float Foot = bOverArch ? float(ArchAt(T, Side * RibLat).Z) + 120.f : GroundOf(G) - 200.f;
					if (float(Top.Z) - Foot < 120.f) continue;
					Column(Concrete, FVector(Top.X, Top.Y, Foot), float(Top.Z), bOverArch ? 85.f : 150.f, bOverArch ? 85.f : 150.f, Yaw(G));
				}
				// Cross beams tying each pair of columns.
				const float Foot = bOverArch ? float(ArchAt(T, 0.f).Z) + 150.f : GroundOf(G);
				for (float Z = float(At(G).P.Z) - 160.f; Z > Foot + 300.f; Z -= bOverArch ? 1e9f : 1500.f)
				{
					Box(Concrete, FVector(Pos(G, -RibLat, 0.f).X, Pos(G, -RibLat, 0.f).Y, Z), FVector(Pos(G, RibLat, 0.f).X, Pos(G, RibLat, 0.f).Y, Z), 70.f, 70.f);
				}
			}
		}
		else
		{
			// Girders and piers.
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				for (int32 G = GA - 1; G <= GB; ++G) Box(Concrete, Pos(G, Side * 280.f, -190.f), Pos(G + 1, Side * 280.f, -190.f), 70.f, 150.f);
			}
			for (int32 G = GA + 5; G < GB - 3; G += 6)
			{
				const FVector P = Pos(G, 0.f, 0.f);
				Column(Concrete, FVector(P.X, P.Y, GroundOf(G) - 300.f), float(P.Z) - 260.f, 760.f, 160.f, Yaw(G));
			}
		}
		UE_LOG(LogTemp, Log, TEXT("SmallHours route: bridge %s, %.0f m, deck %.0f m above the ground (%s)"), *Br.Name, (Br.D1 - Br.D0) / 100.f, Height / 100.f, Height > 2500.f ? TEXT("arch") : TEXT("piers"));
	}
}

void ASHRouteRoad::BuildEnds()
{
	// Barricades across the road at both ends of the data, with a hidden wall behind them.
	UMaterialInterface* White = SHAssets::Lit(this, FLinearColor(0.8f, 0.8f, 0.78f));
	UMaterialInterface* Orange = SHAssets::Lit(this, FLinearColor(0.9f, 0.25f, 0.02f));
	UInstancedStaticMeshComponent* W = NewISM(SHAssets::Cube(), White, false, true, Fixed);
	UInstancedStaticMeshComponent* O = NewISM(SHAssets::Cube(), Orange, false, true, Fixed);
	UInstancedStaticMeshComponent* Wall = NewISM(SHAssets::Cube(), HiddenMat, true, false, Fixed);
	Wall->SetHiddenInGame(true);
	const int32 N = Samples.Num();
	for (int32 G : {4, N - 5})
	{
		const FSample& S = At(G);
		const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(S.T.Y, S.T.X));
		const FVector R3(S.R().X, S.R().Y, 0.0);
		for (float Lat = -420.f; Lat <= 420.f; Lat += 840.f)
		{
			W->AddInstance(FTransform(FRotator(0, Yaw, 0), S.P + R3 * Lat + FVector(0, 0, 75.f), FVector(0.12f, 0.12f, 1.5f)), true);
		}
		for (int32 Board = 0; Board < 3; ++Board)
		{
			for (int32 K = 0; K < 8; ++K)
			{
				const float Lat = -420.f + (K + 0.5f) * 105.f;
				((K + Board) % 2 ? W : O)->AddInstance(FTransform(FRotator(0, Yaw, 0), S.P + R3 * Lat + FVector(0, 0, 55.f + Board * 40.f), FVector(0.04f, 1.05f, 0.25f)), true);
			}
		}
		Wall->AddInstance(FTransform(FRotator(0, Yaw, 0), S.P + FVector(0, 0, 150.f), FVector(0.5f, 20.f, 4.f)), true);
	}
}

void ASHRouteRoad::BuildLandmarks()
{
	// Point Sur Light Station on its volcanic rock above the sea.
	for (const FSHRoutePlace& P : Places)
	{
		if (P.Kind != TEXT("peak") || P.Name != TEXT("Point Sur")) continue;
		// The light stands a little seaward of the summit.
		float Best = -1e9f;
		FVector2D Top = P.Pos;
		for (int32 K = 0; K < 200; ++K)
		{
			const FVector2D Q = P.Pos + FVector2D(FMath::Cos(K * 0.37f), FMath::Sin(K * 0.37f)) * (K * 40.f);
			const float H = DataHeight(Q.X, Q.Y);
			if (H > Best) { Best = H; Top = Q; }
		}
		const FVector Base(Top.X - 1800.0, Top.Y, DataHeight(Top.X - 1800.0, Top.Y));
		UMaterialInterface* Stone = SHAssets::Lit(this, FLinearColor(0.62f, 0.56f, 0.46f));
		UMaterialInterface* Roof = SHAssets::Lit(this, FLinearColor(0.32f, 0.08f, 0.05f));
		UMaterialInterface* Glass = SHAssets::Lit(this, FLinearColor(0.05f, 0.06f, 0.06f));
		SHAssets::AddShape(this, nullptr, SHAssets::Cube(), Stone, Base + FVector(0, 0, 200.f), FVector(1300.f, 800.f, 600.f));
		SHAssets::AddShape(this, nullptr, SHAssets::Cone(), Roof, Base + FVector(0, 0, 640.f), FVector(1350.f, 850.f, 300.f));
		const FVector Tower = Base + FVector(-900.f, 0, 0);
		SHAssets::AddShape(this, nullptr, SHAssets::Cylinder(), Stone, Tower + FVector(0, 0, 600.f), FVector(420.f, 420.f, 1300.f));
		SHAssets::AddShape(this, nullptr, SHAssets::Cylinder(), Glass, Tower + FVector(0, 0, 1380.f), FVector(330.f, 330.f, 260.f));
		SHAssets::AddShape(this, nullptr, SHAssets::Cone(), Roof, Tower + FVector(0, 0, 1600.f), FVector(400.f, 400.f, 200.f));
		UE_LOG(LogTemp, Log, TEXT("SmallHours route: Point Sur light station at %.0f m"), Base.Z / 100.f);
		break;
	}
}
