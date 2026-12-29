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

	// The Escalante canyons in October: pale tan sand flats and grey blackbrush, cream and buff Navajo sandstone
	// slickrock, orange where it breaks away, pink sand in the washes, dark pinyon and juniper.
	const FPalette& DesertPalette()
	{
		static const FPalette P = {
			FromSRGB(150, 134, 104), FromSRGB(118, 114, 88), FromSRGB(96, 92, 72), FromSRGB(146, 114, 84), FromSRGB(66, 72, 50),
			FromSRGB(178, 146, 112), FromSRGB(184, 140, 102), FromSRGB(188, 146, 106), FromSRGB(130, 126, 120), FromSRGB(138, 108, 80)};
		return P;
	}

	// Glacier in July: green subalpine meadows, alder and huckleberry, dark cedar, hemlock and fir, red and
	// green-grey Belt argillite in layers, grey scree.
	const FPalette& GlacierPalette()
	{
		static const FPalette P = {
			FromSRGB(102, 116, 60), FromSRGB(80, 106, 50), FromSRGB(64, 84, 46), FromSRGB(66, 58, 42), FromSRGB(30, 46, 30),
			FromSRGB(124, 108, 100), FromSRGB(116, 98, 92), FromSRGB(142, 132, 118), FromSRGB(110, 108, 104), FromSRGB(92, 86, 76)};
		return P;
	}

	// Isterdalen at midsummer: lush grass, birch scrub and heather, grey gneiss walls and scree, river gravel.
	const FPalette& FjordPalette()
	{
		static const FPalette P = {
			FromSRGB(98, 124, 58), FromSRGB(78, 118, 52), FromSRGB(72, 92, 52), FromSRGB(72, 80, 48), FromSRGB(46, 70, 36),
			FromSRGB(120, 120, 114), FromSRGB(98, 100, 100), FromSRGB(132, 130, 122), FromSRGB(112, 112, 110), FromSRGB(72, 72, 66)};
		return P;
	}

	// The Icefields Parkway in September: tawny subalpine meadow, willow and dwarf birch gone gold, dark spruce and
	// fir, grey limestone in beds, pale glacial gravel on the flats.
	const FPalette& RockiesPalette()
	{
		static const FPalette P = {
			FromSRGB(146, 132, 86), FromSRGB(104, 112, 64), FromSRGB(122, 102, 58), FromSRGB(64, 60, 46), FromSRGB(30, 44, 34),
			FromSRGB(150, 147, 140), FromSRGB(132, 130, 124), FromSRGB(158, 154, 144), FromSRGB(112, 108, 102), FromSRGB(126, 124, 116)};
		return P;
	}

	// The Blue Ridge in October: grass fading on the mown verges, rhododendron thickets, leaf litter, the hardwood
	// canopy turning (see FLook::bFallCanopy), grey quartzite.
	const FPalette& AppalachianPalette()
	{
		static const FPalette P = {
			FromSRGB(108, 112, 64), FromSRGB(88, 108, 54), FromSRGB(54, 68, 40), FromSRGB(92, 78, 58), FromSRGB(118, 84, 46),
			FromSRGB(134, 130, 120), FromSRGB(126, 124, 118), FromSRGB(140, 128, 104), FromSRGB(112, 110, 106), FromSRGB(88, 80, 64)};
		return P;
	}

	// The Columbia Gorge in November rain: moss, sword fern and salal, dark Douglas fir, black basalt talus.
	const FPalette& CascadiaPalette()
	{
		static const FPalette P = {
			FromSRGB(84, 104, 52), FromSRGB(62, 100, 46), FromSRGB(52, 72, 38), FromSRGB(56, 62, 36), FromSRGB(28, 44, 28),
			FromSRGB(76, 76, 72), FromSRGB(70, 68, 64), FromSRGB(112, 106, 94), FromSRGB(100, 100, 98), FromSRGB(70, 68, 60)};
		return P;
	}

	// The Atlantic Road's skerries in October: wet grass, heather gone brown, bare grey gneiss, shell sand, wrack.
	const FPalette& AtlanticPalette()
	{
		static const FPalette P = {
			FromSRGB(100, 104, 62), FromSRGB(82, 98, 54), FromSRGB(90, 78, 62), FromSRGB(70, 70, 50), FromSRGB(50, 64, 42),
			FromSRGB(116, 114, 108), FromSRGB(104, 102, 98), FromSRGB(146, 138, 118), FromSRGB(112, 112, 110), FromSRGB(56, 54, 44)};
		return P;
	}

	// Chapman's Peak in March: grey-green fynbos and tawny restio, sandy soil, dark milkwood, orange-brown Table
	// Mountain sandstone and pale scree, white quartz sand.
	const FPalette& FynbosPalette()
	{
		static const FPalette P = {
			FromSRGB(102, 102, 74), FromSRGB(84, 94, 62), FromSRGB(68, 78, 56), FromSRGB(112, 102, 86), FromSRGB(46, 58, 40),
			FromSRGB(126, 114, 98), FromSRGB(120, 108, 96), FromSRGB(222, 214, 196), FromSRGB(126, 124, 120), FromSRGB(90, 82, 70)};
		return P;
	}

	// The Otway coast in December: straw-and-green verges, dark tea-tree scrub, gum-leaf litter, the blue-grey
	// eucalypt canopy, yellow-grey sandstone and mudstone, golden sand.
	const FPalette& EucalyptPalette()
	{
		static const FPalette P = {
			FromSRGB(132, 128, 78), FromSRGB(100, 112, 60), FromSRGB(76, 86, 56), FromSRGB(112, 96, 72), FromSRGB(68, 80, 62),
			FromSRGB(150, 140, 118), FromSRGB(124, 116, 100), FromSRGB(200, 180, 140), FromSRGB(124, 122, 118), FromSRGB(84, 78, 66)};
		return P;
	}

	/** Everything that differs between the routes' countries. */
	struct FLook
	{
		const FPalette* Pal = nullptr;
		FLinearColor Rock;                         // M_SH_Stone colour for the boulders and crags
		float RockLayers = 0.f, RockScale = 250.f, RockRough = 0.85f;
		float Cut = 1.5f, Fill = 1.25f;            // the steepest the road's cut stands above it, and its fill below
		float NearTrees = 0.45f;                   // share of roadside tree spots that get a tree
		float SnowLine = -1.f, SnowFull = 0.f;     // m: snow patches begin; the ground is white
		bool bStoneWalls = false;
		FLinearColor Wall;
		FLinearColor Asphalt, Shoulder;
		float CanyonFloor = -1e9f;                 // m: below this, trees are the cottonwoods by the water
		float RockFrom = 0.82f;                    // normal Z: steeper than this is bare rock
		float Strata = 0.f, StrataHeight = 10.f;   // bands in the rock: strength, thickness (m)
		FLinearColor StrataColor;                  // the other colour of the bands
		bool bFallCanopy = false;                  // the far forest in autumn colours: red, orange, yellow, the odd evergreen
		bool bRockyShore = false;                  // the waterline is rock and wrack, not sand
		bool bWhiteCentre = false;                 // a white centre line (South Africa, Australia), not double yellow
		bool bYellowEdge = false;                  // yellow edge lines (South Africa)
		// Lakes (or the river) here: shallow, middle and deep water colours; the sea's likewise.
		FLinearColor LakeShallow = FromSRGB(40, 128, 126), LakeMid = FromSRGB(18, 84, 122), LakeDeep = FromSRGB(8, 32, 78);
		FLinearColor SeaShallow = FromSRGB(56, 108, 98), SeaMid = FromSRGB(28, 78, 92), SeaDeep = FromSRGB(14, 40, 64);
	};

	const FLook& LookFor(ESHBiome B)
	{
		static FLook Looks[int32(ESHBiome::Count)];
		static bool bInit = false;
		if (!bInit)
		{
			bInit = true;
			FLook& C = Looks[int32(ESHBiome::Coast)];
			C.Pal = &CoastPalette();
			C.Rock = FromSRGB(100, 93, 84); C.RockLayers = 0.8f; C.RockScale = 220.f; C.RockRough = 0.88f;   // sandstone and schist
			C.Cut = 1.5f; C.Fill = 1.25f; C.NearTrees = 0.55f;
			C.Asphalt = FLinearColor(0.15f, 0.15f, 0.155f); C.Shoulder = FLinearColor(0.19f, 0.18f, 0.165f);
			FLook& S = Looks[int32(ESHBiome::Sierra)];
			S = C;
			S.Pal = &SierraPalette();
			S.Rock = FromSRGB(118, 114, 106); S.RockLayers = 0.15f; S.RockScale = 260.f; S.RockRough = 0.8f;   // pale granite
			S.Cut = 1.25f; S.Fill = 0.95f; S.NearTrees = 0.35f;
			FLook& D = Looks[int32(ESHBiome::Desert)];
			D = C;
			D.Pal = &DesertPalette();
			D.Rock = FromSRGB(184, 136, 96); D.RockLayers = 1.f; D.RockScale = 420.f; D.RockRough = 0.85f;    // cross-bedded sandstone
			D.Cut = 2.4f; D.Fill = 1.0f; D.NearTrees = 0.3f;   // sandstone stands nearly sheer
			D.Asphalt = FLinearColor(0.17f, 0.16f, 0.15f); D.Shoulder = FLinearColor(0.24f, 0.21f, 0.18f);   // chip seal
			D.CanyonFloor = 1660.f;
			D.RockFrom = 0.95f;                          // slickrock shows on any slope
			D.Strata = 0.55f; D.StrataHeight = 7.f; D.StrataColor = FromSRGB(170, 100, 62);   // cream and orange cross-beds
			FLook& G = Looks[int32(ESHBiome::Glacier)];
			G = C;
			G.Pal = &GlacierPalette();
			G.Rock = FromSRGB(120, 98, 92); G.RockLayers = 0.9f; G.RockScale = 240.f; G.RockRough = 0.82f;    // red argillite in beds
			G.Cut = 2.0f; G.Fill = 1.1f; G.NearTrees = 0.5f;
			G.SnowLine = 2080.f; G.SnowFull = 2700.f;   // mid-July: a few patches round Logan Pass, the peaks still white
			G.bStoneWalls = true; G.Wall = FromSRGB(118, 108, 98);
			G.RockFrom = 0.86f;
			G.Strata = 0.6f; G.StrataHeight = 16.f; G.StrataColor = FromSRGB(96, 104, 94);     // red and green argillite
			G.Asphalt = FLinearColor(0.14f, 0.14f, 0.145f); G.Shoulder = FLinearColor(0.17f, 0.16f, 0.15f);
			FLook& F = Looks[int32(ESHBiome::Fjord)];
			F = C;
			F.Pal = &FjordPalette();
			F.Rock = FromSRGB(100, 101, 100); F.RockLayers = 0.35f; F.RockScale = 220.f; F.RockRough = 0.75f;  // banded gneiss
			F.Cut = 1.9f; F.Fill = 1.0f; F.NearTrees = 0.45f;
			F.SnowLine = 700.f; F.SnowFull = 1150.f;    // midsummer: snow lying on the plateau and the tops
			F.bStoneWalls = true; F.Wall = FromSRGB(112, 112, 108);
			F.RockFrom = 0.84f;
			F.Strata = 0.2f; F.StrataHeight = 5.f; F.StrataColor = FromSRGB(76, 78, 80);       // banded gneiss
			F.Asphalt = FLinearColor(0.13f, 0.13f, 0.135f); F.Shoulder = FLinearColor(0.17f, 0.17f, 0.16f);
			FLook& K = Looks[int32(ESHBiome::Rockies)];
			K = C;
			K.Pal = &RockiesPalette();
			K.Rock = FromSRGB(126, 124, 118); K.RockLayers = 0.9f; K.RockScale = 300.f; K.RockRough = 0.85f;  // bedded limestone
			K.Cut = 1.8f; K.Fill = 1.1f; K.NearTrees = 0.5f;
			K.SnowLine = 2450.f; K.SnowFull = 3000.f;   // last night's snow on the peaks, the glaciers above
			K.RockFrom = 0.85f;
			K.Strata = 0.5f; K.StrataHeight = 14.f; K.StrataColor = FromSRGB(100, 96, 90);   // limestone and shale
			K.Asphalt = FLinearColor(0.15f, 0.15f, 0.155f); K.Shoulder = FLinearColor(0.21f, 0.2f, 0.19f);
			K.LakeShallow = FromSRGB(92, 152, 142); K.LakeMid = FromSRGB(52, 130, 140); K.LakeDeep = FromSRGB(28, 92, 112);   // glacial flour
			FLook& A = Looks[int32(ESHBiome::Appalachian)];
			A = C;
			A.Pal = &AppalachianPalette();
			A.Rock = FromSRGB(130, 128, 122); A.RockLayers = 0.4f; A.RockScale = 240.f; A.RockRough = 0.85f;  // quartzite
			A.Cut = 1.5f; A.Fill = 1.2f; A.NearTrees = 0.62f;
			A.bStoneWalls = true; A.Wall = FromSRGB(118, 110, 98);   // the Parkway's stone guard walls
			A.RockFrom = 0.8f;
			A.Strata = 0.15f; A.StrataHeight = 6.f; A.StrataColor = FromSRGB(108, 104, 96);
			A.bFallCanopy = true;
			A.Asphalt = FLinearColor(0.14f, 0.14f, 0.145f); A.Shoulder = FLinearColor(0.18f, 0.17f, 0.16f);
			A.LakeShallow = FromSRGB(52, 72, 60); A.LakeMid = FromSRGB(28, 52, 50); A.LakeDeep = FromSRGB(12, 30, 36);
			FLook& W = Looks[int32(ESHBiome::Cascadia)];
			W = C;
			W.Pal = &CascadiaPalette();
			W.Rock = FromSRGB(72, 72, 64); W.RockLayers = 0.3f; W.RockScale = 200.f; W.RockRough = 0.7f;      // wet, mossy basalt
			W.Cut = 2.4f; W.Fill = 1.2f; W.NearTrees = 0.62f;   // the basalt stands in cliffs
			W.bStoneWalls = true; W.Wall = FromSRGB(96, 96, 86);    // 1915 rubble masonry, moss in the joints
			W.RockFrom = 0.8f;
			W.Strata = 0.35f; W.StrataHeight = 25.f; W.StrataColor = FromSRGB(64, 74, 50);   // stacked lava flows, moss on the ledges
			W.Asphalt = FLinearColor(0.12f, 0.12f, 0.125f); W.Shoulder = FLinearColor(0.15f, 0.15f, 0.14f);
			W.LakeShallow = FromSRGB(64, 86, 78); W.LakeMid = FromSRGB(42, 66, 66); W.LakeDeep = FromSRGB(26, 46, 52);   // the grey-green Columbia
			W.SeaShallow = W.LakeShallow; W.SeaMid = W.LakeMid; W.SeaDeep = W.LakeDeep;   // (the river is near sea level)
			FLook& T = Looks[int32(ESHBiome::Atlantic)];
			T = C;
			T.Pal = &AtlanticPalette();
			T.Rock = FromSRGB(106, 104, 100); T.RockLayers = 0.35f; T.RockScale = 200.f; T.RockRough = 0.7f;   // wet gneiss
			T.Cut = 1.4f; T.Fill = 1.0f; T.NearTrees = 0.2f;
			T.RockFrom = 0.82f;
			T.Strata = 0.2f; T.StrataHeight = 4.f; T.StrataColor = FromSRGB(80, 82, 84);
			T.bRockyShore = true;
			T.Asphalt = FLinearColor(0.12f, 0.12f, 0.125f); T.Shoulder = FLinearColor(0.16f, 0.16f, 0.155f);
			T.SeaShallow = FromSRGB(64, 94, 88); T.SeaMid = FromSRGB(36, 62, 68); T.SeaDeep = FromSRGB(18, 36, 46);   // a grey-green storm sea
			T.LakeShallow = FromSRGB(52, 70, 64); T.LakeMid = FromSRGB(30, 50, 52); T.LakeDeep = FromSRGB(16, 30, 36);
			FLook& Y = Looks[int32(ESHBiome::Fynbos)];
			Y = C;
			Y.Pal = &FynbosPalette();
			Y.Rock = FromSRGB(120, 108, 96); Y.RockLayers = 0.8f; Y.RockScale = 260.f; Y.RockRough = 0.85f;   // weathered sandstone, grey granite
			Y.Cut = 2.4f; Y.Fill = 1.2f; Y.NearTrees = 0.15f;
			Y.RockFrom = 0.86f;                    // the mountain is crags and boulder slopes wherever it is steep
			Y.Strata = 0.6f; Y.StrataHeight = 9.f; Y.StrataColor = FromSRGB(150, 112, 82);    // iron-stained orange beds
			Y.bWhiteCentre = true; Y.bYellowEdge = true;
			Y.Asphalt = FLinearColor(0.12f, 0.12f, 0.12f); Y.Shoulder = FLinearColor(0.18f, 0.17f, 0.15f);
			Y.SeaShallow = FromSRGB(70, 142, 140); Y.SeaMid = FromSRGB(30, 98, 122); Y.SeaDeep = FromSRGB(12, 48, 82);   // the cold, clear Benguela
			FLook& E = Looks[int32(ESHBiome::Eucalypt)];
			E = C;
			E.Pal = &EucalyptPalette();
			E.Rock = FromSRGB(124, 116, 100); E.RockLayers = 0.6f; E.RockScale = 200.f; E.RockRough = 0.8f;   // Otway sandstone and mudstone
			E.Cut = 1.8f; E.Fill = 1.2f; E.NearTrees = 0.55f;
			E.RockFrom = 0.78f;
			E.Strata = 0.4f; E.StrataHeight = 3.f; E.StrataColor = FromSRGB(102, 98, 88);
			E.bWhiteCentre = true;
			E.Asphalt = FLinearColor(0.13f, 0.13f, 0.13f); E.Shoulder = FLinearColor(0.2f, 0.18f, 0.15f);
			E.SeaShallow = FromSRGB(60, 132, 128); E.SeaMid = FromSRGB(24, 86, 108); E.SeaDeep = FromSRGB(10, 44, 72);   // the Southern Ocean
		}
		return Looks[FMath::Clamp(int32(B), 0, int32(ESHBiome::Count) - 1)];
	}

	const FLinearColor SnowColor = FLinearColor(0.80f, 0.83f, 0.88f);

	constexpr float Bench = 750.f;   // the road's own ground: asphalt, shoulder and ditch (cm from the centreline)
	constexpr float TunnelHalf = 420.f;   // half the tunnel bore, wall to wall (cm)
	constexpr float TunnelRoof = 1000.f;  // the least ground over the road in a tunnel (cm): bore and rock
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
	H->TryGetStringField(TEXT("biome"), BiomeName);
	Biome = BiomeName == TEXT("sierra") ? ESHBiome::Sierra : BiomeName == TEXT("desert") ? ESHBiome::Desert
		: BiomeName == TEXT("glacier") ? ESHBiome::Glacier : BiomeName == TEXT("fjord") ? ESHBiome::Fjord
		: BiomeName == TEXT("rockies") ? ESHBiome::Rockies : BiomeName == TEXT("appalachian") ? ESHBiome::Appalachian
		: BiomeName == TEXT("cascadia") ? ESHBiome::Cascadia : BiomeName == TEXT("atlantic") ? ESHBiome::Atlantic
		: BiomeName == TEXT("fynbos") ? ESHBiome::Fynbos : BiomeName == TEXT("eucalypt") ? ESHBiome::Eucalypt : ESHBiome::Coast;
	const TSharedPtr<FJsonObject> Origin = H->GetObjectField(TEXT("origin"));
	OriginLat = Origin->GetNumberField(TEXT("lat"));
	OriginLon = Origin->GetNumberField(TEXT("lon"));
	StartD = float(H->GetNumberField(TEXT("start"))) * 100.f;
	FinishD = float(H->GetNumberField(TEXT("finish"))) * 100.f;
	// The water: the sea or the big lake the route is about first, then the lakes found in the land cover.
	for (const TSharedPtr<FJsonValue>& V : H->GetArrayField(TEXT("water")))
	{
		const TSharedPtr<FJsonObject> W = V->AsObject();
		FWaterBody Body;
		Body.Level = float(W->GetNumberField(TEXT("z"))) * 100.f;
		Body.bLake = W->GetStringField(TEXT("kind")) == TEXT("lake");
		bool bAuto = false;
		W->TryGetBoolField(TEXT("auto"), bAuto);
		if (!bAuto && WaterLevel < -1e8f)
		{
			WaterLevel = Body.Level;
			bLake = Body.bLake;
		}
		Waters.Add(Body);
	}
	// Which water body each cell is in or next to (older route files have one body and no grids).
	{
		auto LoadWater = [&](const TCHAR* Name, FGrid& G)
		{
			G.Water.SetNumUninitialized(G.NX * G.NY);
			if (!Blob(Name, int64(G.NX) * G.NY, G.Water.GetData())) G.Water.Reset();
		};
		LoadWater(TEXT("fine_water"), Fine);
		LoadWater(TEXT("far_water"), Far);
		bWaterGrids = Far.Water.Num() > 0;
	}
	const TArray<TSharedPtr<FJsonValue>>* TunnelList = nullptr;
	if (H->TryGetArrayField(TEXT("tunnels"), TunnelList))
	{
		for (const TSharedPtr<FJsonValue>& V : *TunnelList)
		{
			const TSharedPtr<FJsonObject> T = V->AsObject();
			FSHRouteTunnel Tn;
			Tn.D0 = float(T->GetNumberField(TEXT("d0"))) * 100.f;
			Tn.D1 = float(T->GetNumberField(TEXT("d1"))) * 100.f;
			Tn.Cover = float(T->GetNumberField(TEXT("cover"))) * 100.f;
			Tunnels.Add(Tn);
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* GalleryList = nullptr;
	if (H->TryGetArrayField(TEXT("galleries"), GalleryList))
	{
		for (const TSharedPtr<FJsonValue>& V : *GalleryList)
		{
			FSHRouteGallery Gy;
			Gy.D0 = float(V->AsObject()->GetNumberField(TEXT("d0"))) * 100.f;
			Gy.D1 = float(V->AsObject()->GetNumberField(TEXT("d1"))) * 100.f;
			Galleries.Add(Gy);
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* StreamList = nullptr;
	if (H->TryGetArrayField(TEXT("streams"), StreamList))
	{
		for (const TSharedPtr<FJsonValue>& V : *StreamList)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			FStream St;
			O->TryGetStringField(TEXT("name"), St.Name);
			O->TryGetBoolField(TEXT("river"), St.bRiver);
			const TArray<TSharedPtr<FJsonValue>>& Pts = O->GetArrayField(TEXT("pts"));
			for (int32 K = 0; K + 1 < Pts.Num(); K += 2) St.Pts.Add(FVector2D(Pts[K]->AsNumber(), Pts[K + 1]->AsNumber()) * 100.0);
			if (St.Pts.Num() >= 3) Streams.Add(MoveTemp(St));
		}
	}
	for (const TSharedPtr<FJsonValue>& V : H->GetArrayField(TEXT("bridges")))
	{
		const TSharedPtr<FJsonObject> B = V->AsObject();
		FSHRouteBridge Br;
		Br.Name = B->GetStringField(TEXT("name"));
		Br.D0 = float(B->GetNumberField(TEXT("d0"))) * 100.f;
		Br.D1 = float(B->GetNumberField(TEXT("d1"))) * 100.f;
		Br.Height = float(B->GetNumberField(TEXT("height"))) * 100.f;
		double Year = 0.0;
		if (B->TryGetNumberField(TEXT("built"), Year)) Br.Built = int32(Year);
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
		double D0 = 0.0, D1 = 0.0;
		P.D0 = F->TryGetNumberField(TEXT("d0"), D0) ? float(D0) * 100.f : P.Distance;
		P.D1 = F->TryGetNumberField(TEXT("d1"), D1) ? float(D1) * 100.f : P.Distance;
		Places.Add(P);
	}

	Samples.Reset();
	Bridge.SetNumZeroed(N);
	Tunnel.SetNumZeroed(N);
	for (int32 I = 0; I < N; ++I)
	{
		FSample S;
		S.P = FVector(Raw[I * 4] * 100.0, Raw[I * 4 + 1] * 100.0, Raw[I * 4 + 2] * 100.0);
		S.ZRaw = float(S.P.Z);
		S.Cliff = 0.f;
		S.Shelf = 0.f;
		const float Flag = Raw[I * 4 + 3];   // 1 a bridge deck, 2 in a tunnel
		Bridge[I] = (Flag > 0.5f && Flag < 1.5f) ? 1 : 0;
		Tunnel[I] = Flag > 1.5f ? 1 : 0;
		Samples.Add(S);
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: %s (%s), %s, %d samples, %.2f km, stage %.2f km, fine grid %dx%d @ %.0f m, far %dx%d @ %.0f m, %d bridges, %d tunnels, %d places, %d water bodies, %d streams"),
		*Title, *Place, *BiomeName, N, (N - 1) * ZenStep / 100000.f, (FinishD - StartD) / 100000.f, Fine.NX, Fine.NY, Fine.Cell, Far.NX, Far.NY, Far.Cell,
		Bridges.Num(), Tunnels.Num(), Places.Num(), Waters.Num(), Streams.Num());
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
		if (Bridge[I] || Tunnel[I]) continue;
		const FSample& S = Samples[I];
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector2D R = S.R() * float(Side);
			auto DropAt = [&](float L) { return float(S.P.Z) - DataHeight(S.P.X + R.X * L, S.P.Y + R.Y * L); };
			const bool bSteep = DropAt(1100.f) > 450.f || DropAt(1600.f) > 750.f || DropAt(2400.f) > 1300.f;
			const double WX = S.P.X + R.X * 1600.f, WY = S.P.Y + R.Y * 1600.f;
			const float WL = WaterLevelAt(WX, WY);
			const bool bWater = DataHeight(WX, WY) < WL + 50.f && float(S.P.Z) - WL < 1500.f;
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
				if (bFill && !bOn && Len < 10 && I > 0 && J < N - 1) for (int32 Q = I; Q <= J; ++Q) if (!Bridge[Q] && !Tunnel[Q]) Rails[Q] |= Bit;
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
	const FLook& L = LookFor(Biome);
	const FPalette& Pal = *L.Pal;
	// The country's road markings.
	const FLinearColor White(0.75f, 0.75f, 0.72f), Yellow(0.85f, 0.55f, 0.04f);
	MarksMat = SHAssets::Lit(this, L.bYellowEdge ? Yellow : White);
	CentreMat = SHAssets::Lit(this, L.bWhiteCentre ? White : Yellow);
	// Daylight road: the country's asphalt, white edge lines, double yellow centre line (Norway's are yellow too).
	AsphaltMat = SHAssets::Surface(this, L.Asphalt);
	ShoulderMat = SHAssets::Surface(this, L.Shoulder);
	VergeMat = SHAssets::Surface(this, Pal.Bare * 0.85f);
	RockMat = Stone(L.Rock, 1.f, L.RockLayers, L.RockScale, L.RockRough, 0.f);
	TunnelMat = Stone(L.Rock * 0.55f, 1.f, L.RockLayers, L.RockScale * 0.6f, 0.95f, 0.f);
	FallsMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Falls.M_SH_Falls"));
	if (Autumn > 0.f)
	{
		// The broadleaf trees turn: the leaves tinted (an overlay, 0.5 grey leaves them be) one autumn colour, and
		// the other in patches across the hillsides, a tree or a stand at a time. The conifers keep their needles.
		if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/MI_SH_LeafAutumn.MI_SH_LeafAutumn")))
		{
			LeafMat = UMaterialInstanceDynamic::Create(Base, this);
			SetLeafTint(Autumn, LeafTiling);
		}
		EvergreenMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/MI_SH_ConiferEvergreen.MI_SH_ConiferEvergreen"));
	}
	if (Storm > 0.f && WaterMat)
	{
		// A gale: steep chop and whitecaps out on the open water.
		UMaterialInstanceDynamic* Sea = UMaterialInstanceDynamic::Create(WaterMat, this);
		Sea->SetScalarParameterValue(TEXT("Chop"), 1.f + 1.8f * Storm);
		Sea->SetScalarParameterValue(TEXT("Whitecaps"), 0.75f * Storm);
		WaterMat = Sea;
	}
	bStoneWalls = L.bStoneWalls;
	if (bStoneWalls) WallMat = Stone(L.Wall, 1.f, 0.25f, 110.f, 0.88f, 0.f);
	// Roadside trees: Big Sur's canyons are wooded, Tahoe's Jeffrey pine forest is open, the desert sparse.
	if (!bNearTreeOverride) NearTreeKeep = L.NearTrees;
	PrepareSamples();
	BuildBridges();
	BuildTunnels();
	BuildGalleries();
	BuildEnds();
	BuildLandmarks();
	BuildFalls();
	BuildBreakers();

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

const ASHRouteRoad::FWaterBody* ASHRouteRoad::WaterAt(double X, double Y) const
{
	if (Waters.Num() == 0) return nullptr;
	if (!bWaterGrids) return &Waters[0];
	const double Xm = X / 100.0, Ym = Y / 100.0;
	auto In = [&](const FGrid& G) -> int32
	{
		if (G.Water.Num() != G.NX * G.NY || G.NX == 0) return -1;
		const int32 IX = FMath::RoundToInt((Xm - G.X0) / G.Cell), IY = FMath::RoundToInt((Ym - G.Y0) / G.Cell);
		if (IX < 0 || IY < 0 || IX >= G.NX || IY >= G.NY) return -1;
		return G.Water[IY * G.NX + IX];
	};
	int32 W = In(Fine);
	if (W < 0) W = In(Far);
	return (W > 0 && W <= Waters.Num()) ? &Waters[W - 1] : nullptr;
}

float ASHRouteRoad::WaterLevelAt(double X, double Y) const
{
	const FWaterBody* W = WaterAt(X, Y);
	return W ? W->Level : -1e9f;
}

float ASHRouteRoad::SnowAt(double X, double Y, float Z, const FVector& Nrm, uint8 Cover) const
{
	const FLook& L = LookFor(Biome);
	if (L.SnowLine < 0.f) return 0.f;
	if (Cover == 70) return 1.f;   // glaciers and snowfields in the land cover
	const float H = (Z / 100.f - L.SnowLine) / (L.SnowFull - L.SnowLine);   // 0 at the snow line, 1 where it lies everywhere
	if (H < -0.6f) return 0.f;
	// Patches: snow lasts in the hollows and on ground that faces north (Y is south), and slides off the crags.
	const FVector2D Pm(X / 100.0, Y / 100.0);
	const float Patch = FMath::PerlinNoise2D(Pm / 110.0) * 0.6f + FMath::PerlinNoise2D(Pm / 29.0) * 0.4f;
	const float North = float(-Nrm.Y);
	const float Steep = 1.f - float(Nrm.Z);
	const float V = H + 0.4f * Patch + 0.3f * North - 3.f * Steep;
	return SmoothStep01((V - 0.15f) / 0.2f);
}

float ASHRouteRoad::SprayAt(float Distance) const
{
	// Meltwater pouring off a cliff onto the road (the Weeping Wall): a cliff that runs along the road.
	float S = 0.f;
	for (const FSHRoutePlace& P : Places)
	{
		if (P.Kind != TEXT("cliff") || P.D1 <= P.D0 + 1000.f || P.Offset > 3000.f) continue;
		S = FMath::Max(S, FMath::Clamp(FMath::Min(Distance - (P.D0 - 2500.f), (P.D1 + 2500.f) - Distance) / 3000.f, 0.f, 1.f));
	}
	return S;
}

bool ASHRouteRoad::TerrainHole(const FNearGrid& G, double X, double Y, double Cell) const
{
	// The terrain cells across a tunnel mouth: the ground steps there from the road's cut to the rock over the
	// bore, which the portal's wall stands in front of.
	const FVector2D P(X, Y);
	bool bNear = false;
	for (const FSHRouteTunnel& T : Tunnels)
	{
		for (const float D : {T.D0, T.D1})
		{
			if (FVector2D::DistSquared(P, FVector2D(At(FMath::RoundToInt(D / ZenStep)).P)) < FMath::Square(2500.0 + Cell)) bNear = true;
		}
	}
	if (!bNear) return false;
	int32 I; float Lat, Dist, RZ;
	if (!Nearest(G, X, Y, I, Lat, Dist, RZ) || FMath::Abs(Lat) > 800.f) return false;
	const FSample& S = At(I);
	const float Along = I * ZenStep + float(FVector2D::DotProduct(P - FVector2D(S.P), S.T));
	for (const FSHRouteTunnel& T : Tunnels)
	{
		const int32 GA = FMath::CeilToInt(T.D0 / ZenStep), GB = FMath::FloorToInt(T.D1 / ZenStep);
		for (const float Portal : {(GA - 0.5f) * ZenStep, (GB + 0.5f) * ZenStep})
		{
			if (FMath::Abs(Along - Portal) < 0.75f * float(Cell) + 50.f) return true;
		}
	}
	return false;
}

float ASHRouteRoad::GroundZ(const FNearGrid& G, double X, double Y) const
{
	const float H = DataHeight(X, Y);
	int32 I; float Lat, Dist, RoadZ;
	if (!Nearest(G, X, Y, I, Lat, Dist, RoadZ)) return H;
	const FSample& S = At(I);
	const float Ext = Lat < 0.f ? S.ExtL : S.ExtR;
	if (Dist >= Ext) return H;
	if (IsTunnel(I))
	{
		// Rock over the tunnel: at least the bore and a few metres above it, whatever the data says (the
		// elevation data rounds off the narrow spur the West Side Tunnel goes through).
		const float W = 1.f - SmoothStep01((FMath::Abs(Lat) - 900.f) / 1600.f);
		return H + FMath::Max(0.f, RoadZ + TunnelRoof - H) * W;
	}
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
		const float Cut = LookFor(Biome).Cut, Fill = LookFor(Biome).Fill;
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

FLinearColor ASHRouteRoad::GroundColor(double X, double Y, float Z, const FVector& Normal, int32 Level) const
{
	const FLook& L = LookFor(Biome);
	const FPalette& P = *L.Pal;
	const float NormalZ = float(Normal.Z);
	const uint8 Cover = CoverAt(X, Y);
	const FVector2D Pm(X / 100.0, Y / 100.0);
	const float Patch = FMath::PerlinNoise2D(Pm / 140.0) * 0.6f + FMath::PerlinNoise2D(Pm / 37.0) * 0.4f;   // -1..1
	// The rock, banded where the country is layered: the beds run level, warped a little over the distance.
	FLinearColor Rock = P.Rock * (0.9f + 0.2f * Patch);
	if (L.Strata > 0.f)
	{
		const float T = Z / 100.f + 5.f * FMath::PerlinNoise2D(Pm / 400.0) + 1.5f * FMath::PerlinNoise2D(Pm / 60.0);
		const float Band = FMath::Sin(T * 2.f * PI / L.StrataHeight) * 0.7f + FMath::Sin(T * 2.f * PI / (L.StrataHeight * 0.37f)) * 0.3f;
		Rock = FMath::Lerp(Rock, L.StrataColor * (0.9f + 0.2f * Patch), L.Strata * SmoothStep01(Band * 1.5f + 0.5f));
	}
	FLinearColor C;
	switch (Cover)
	{
	case 10:  // trees: forest floor under them, canopy when seen from far away
	{
		FLinearColor Canopy = P.Canopy;
		if (L.bFallCanopy)
		{
			// The hardwoods turning in patches, a tree or a stand at a time: red maple, orange sugar maple, yellow
			// hickory and birch, brown oak, and the dark hemlock and rhododendron that stay green.
			const float A = FMath::PerlinNoise2D(Pm / 55.0) * 0.7f + FMath::PerlinNoise2D(Pm / 17.0) * 0.3f;
			const float B = FMath::PerlinNoise2D(Pm / 43.0 + FVector2D(31.7, 11.3));
			const FLinearColor Fall = A < -0.15f ? FMath::Lerp(FromSRGB(126, 44, 28), FromSRGB(150, 70, 30), SmoothStep01(A + 0.6f))
				: A < 0.2f ? FMath::Lerp(FromSRGB(168, 96, 34), FromSRGB(150, 122, 46), SmoothStep01((A + 0.15f) / 0.35f))
				: FMath::Lerp(FromSRGB(156, 132, 50), FromSRGB(112, 82, 48), SmoothStep01((A - 0.2f) / 0.4f));
			Canopy = FMath::Lerp(Fall, FromSRGB(44, 62, 38), SmoothStep01((B - 0.25f) / 0.2f));
		}
		C = FMath::Lerp(P.Floor, Canopy, Level >= 3 ? 1.f : (Level == 2 ? 0.6f : 0.25f));
		break;
	}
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
		C = P.Bare * (0.92f + 0.12f * Patch);
		if (Biome == ESHBiome::Desert) C = FMath::Lerp(C, Rock, 0.6f);   // bare ground here is slickrock
		break;
	case 80:
		C = P.Bed;
		break;
	default:
		C = P.Grass;
		break;
	}
	// Steep ground is bare rock; the waterline is sand.
	const float Steep = SmoothStep01((L.RockFrom - NormalZ) / 0.16f);
	C = FMath::Lerp(C, Rock, Steep);
	const float Snow = SnowAt(X, Y, Z, Normal, Cover);
	if (Snow > 0.f) C = FMath::Lerp(C, SnowColor * (1.06f - 0.1f * Patch), Snow);
	if (const FWaterBody* W = WaterAt(X, Y))
	{
		const float Above = Z - W->Level;
		const float Beach = 1.f - SmoothStep01((Above - (W->bLake ? 150.f : 250.f)) / 200.f);
		const FLinearColor Shore = L.bRockyShore ? FMath::Lerp(P.Bed, P.Rock * 0.7f, 0.4f + 0.3f * Patch)
			: Biome == ESHBiome::Coast ? FMath::Lerp(P.Sand, P.Rock, Steep) : FMath::Lerp(P.Sand, P.Bare, Steep);
		C = FMath::Lerp(C, Shore, Beach * (Above > -100.f ? 1.f : 0.f));
		if (Above < -100.f) C = P.Bed;
	}
	return C * (0.92f + 0.16f * Patch);
}

void ASHRouteRoad::ColorTile(const FIntVector& Key, FMeshBuffers& B)
{
	for (int32 I = 0; I < B.V.Num(); ++I)
	{
		B.C[I] = Enc(GroundColor(B.V[I].X, B.V[I].Y, float(B.V[I].Z), FVector(B.N[I]), Key.X));
	}
}

void ASHRouteRoad::TileExtras(const FIntVector& Key, const FBox2D& Rect, double Cell, int32 N, const TArray<float>& Z, UProceduralMeshComponent* Mesh)
{
	if (Waters.Num() == 0 || !Mesh) return;
	const int32 NR = N + 2;
	auto ZAt = [&](int32 IX, int32 IY) { return Z[(IY + 1) * NR + IX + 1]; };
	// Which water body each vertex is in or beside (-1: none).
	TArray<int16> Body;
	Body.SetNumUninitialized(N * N);
	bool bAny = false;
	for (int32 IY = 0; IY < N; ++IY)
	{
		for (int32 IX = 0; IX < N; ++IX)
		{
			const FWaterBody* W = WaterAt(Rect.Min.X + IX * Cell, Rect.Min.Y + IY * Cell);
			Body[IY * N + IX] = W ? int16(W - Waters.GetData()) : int16(-1);
			bAny |= W != nullptr;
		}
	}
	if (!bAny)
	{
		Mesh->ClearMeshSection(1);
		return;
	}
	FMeshBuffers W;
	TArray<int32> Index;
	Index.Init(-1, N * N);
	TArray<int16> IndexBody;
	IndexBody.Init(-1, N * N);
	const float Margin = 60.f;
	auto Vertex = [&](int32 IX, int32 IY, int32 Wi)
	{
		const int32 K = IY * N + IX;
		if (Index[K] >= 0 && IndexBody[K] == Wi) return Index[K];
		const FWaterBody& WB = Waters[Wi];
		// Shallow water over sand is clear turquoise; deep water dark blue. The sea is greener near the rocks.
		// (Water's own colour is dark: the sky's reflection, from the material, does the rest.)
		const FLook& Lk = LookFor(Biome);
		const FLinearColor Shallow = WB.bLake ? Lk.LakeShallow : Lk.SeaShallow;
		const FLinearColor Mid = WB.bLake ? Lk.LakeMid : Lk.SeaMid;
		const FLinearColor Deep = WB.bLake ? Lk.LakeDeep : Lk.SeaDeep;
		const float Depth = (WB.Level - ZAt(IX, IY)) / 100.f;   // m (negative: the vertex is over dry land)
		FLinearColor C = Depth < 4.f ? FMath::Lerp(Shallow, Mid, SmoothStep01(Depth / 4.f))
			: FMath::Lerp(Mid, Deep, SmoothStep01((Depth - 4.f) / (WB.bLake ? 30.f : 25.f)));
		// Alpha: surf and ripples along the shore.
		C.A = 1.f - SmoothStep01(Depth / (WB.bLake ? 0.6f : 2.5f));
		const int32 Idx = W.Add(FVector(Rect.Min.X + IX * Cell, Rect.Min.Y + IY * Cell, WB.Level), FVector::UpVector);
		W.C[Idx] = Enc(C);
		Index[K] = Idx;
		IndexBody[K] = int16(Wi);
		return Idx;
	};
	for (int32 IY = 0; IY < N - 1; ++IY)
	{
		for (int32 IX = 0; IX < N - 1; ++IX)
		{
			// The water of this cell: the highest body any corner is in.
			int32 Wi = -1;
			for (const int32 K : {IY * N + IX, IY * N + IX + 1, (IY + 1) * N + IX, (IY + 1) * N + IX + 1})
			{
				if (Body[K] >= 0 && (Wi < 0 || Waters[Body[K]].Level > Waters[Wi].Level)) Wi = Body[K];
			}
			if (Wi < 0) continue;
			const float Lo = FMath::Min(FMath::Min(ZAt(IX, IY), ZAt(IX + 1, IY)), FMath::Min(ZAt(IX, IY + 1), ZAt(IX + 1, IY + 1)));
			if (Lo > Waters[Wi].Level + Margin) continue;
			W.Quad(Vertex(IX, IY, Wi), Vertex(IX, IY + 1, Wi), Vertex(IX + 1, IY, Wi), Vertex(IX + 1, IY + 1, Wi));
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
		// Autumn: the broadleaf trees and the shrubs turn; the conifers keep their needles green.
		auto Foliage = [](UInstancedStaticMeshComponent* C, UMaterialInterface* Mat)
		{
			if (!C || !Mat) return;
			for (int32 K = 0; K < C->GetNumMaterials(); ++K)
			{
				if (UMaterialInterface* M = C->GetMaterial(K); M && M->GetName().Contains(TEXT("Foliage"))) C->SetMaterial(K, Mat);
			}
		};
		Foliage(Broadleaf, Road->LeafMat);
		Foliage(Shrubs, Road->Biome == ESHBiome::Appalachian ? nullptr : Road->LeafMat);   // rhododendron and laurel stay green
		Foliage(Conifers, Road->EvergreenMat);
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

void ASHRouteRoad::PlantAt(FDress& D, double X, double Y, float RoadDist, float Z, float Slope, uint8 Cover, FRandomStream& R, bool bNearRoad, float RoadZ)
{
	if (Z < WaterLevelAt(X, Y) + 40.f) return;
	const FLook& Lk = LookFor(Biome);
	// Nothing grows through the snow (but trees stand in it).
	const float Nz = 1.f / FMath::Sqrt(1.f + Slope * Slope);
	const float Snow = Lk.SnowLine > 0.f ? SnowAt(X, Y, Z, FVector(0.f, 0.f, Nz), Cover) : 0.f;
	auto BaseZ = [](UStaticMesh* M) { return M ? float(M->GetBoundingBox().Min.Z) : 0.f; };
	auto Tree = [&](bool bBroad, float MinH, float MaxH, float Wide = 1.f)
	{
		UInstancedStaticMeshComponent* C = bBroad ? D.Broadleaf : D.Conifers;
		if (!C || RoadDist < 760.f || Slope > 1.0f) return;
		if (bNearRoad && R.FRand() > NearTreeKeep) return;
		UStaticMesh* M = C->GetStaticMesh();
		const float Target = R.FRandRange(MinH, MaxH);
		const float S = Target / (bBroad ? D.BroadleafH : D.ConiferH);
		const FRotator Rot(R.FRandRange(-2.f, 2.f), R.FRandRange(0.f, 360.f), R.FRandRange(-2.f, 2.f));
		C->AddInstance(FTransform(Rot, FVector(X, Y, Z - 25.f - BaseZ(M) * S), FVector(S * Wide * R.FRandRange(0.9f, 1.15f), S * Wide * R.FRandRange(0.9f, 1.15f), S)), true);
		if (D.Trunks && RoadDist < 4500.f)
		{
			const float TrunkR = Target * 0.016f;
			D.Trunks->AddInstance(FTransform(FRotator::ZeroRotator, FVector(X, Y, Z + 200.f), FVector(TrunkR * 2 / 100.f, TrunkR * 2 / 100.f, 4.f)), true);
		}
	};
	auto Low = [&](UInstancedStaticMeshComponent* C, float MeshH, float MinH, float MaxH)
	{
		if (!C || RoadDist < 650.f || Slope > 1.3f || Snow > 0.4f) return;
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
	if (Biome == ESHBiome::Desert)
	{
		// Cottonwoods on the canyon floor by the river and the creek; pinyon and juniper (squat, dark, round)
		// on the benches and in the cracks of the slickrock; blackbrush, sage and rabbitbrush between.
		const bool bFloor = Z < Lk.CanyonFloor * 100.f;
		switch (Cover)
		{
		case 10:
			if (bFloor) { if (U < 0.7f) Tree(true, 9.f * 100.f, 16.f * 100.f); else if (U < 0.85f) Low(D.Shrubs, D.ShrubH, 100.f, 250.f); }
			else if (U < 0.55f) Tree(false, 3.5f * 100.f, 7.f * 100.f, 1.7f);
			else if (U < 0.78f) Low(D.Shrubs, D.ShrubH, 60.f, 140.f);
			else if (U < 0.84f) Rock(150.f, 500.f, 0.35f);
			break;
		case 20:
			if (U < 0.36f) Low(D.Shrubs, D.ShrubH, 50.f, 130.f);
			else if (U < 0.66f) Tree(false, 2.5f * 100.f, 6.f * 100.f, 1.8f);
			else if (U < 0.72f) Rock(120.f, 450.f, 0.35f);
			else if (U < 0.78f && bNearRoad) Low(D.Plants, D.PlantH, 30.f, 70.f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.24f) Low(D.Shrubs, D.ShrubH, 40.f, 100.f);
			else if (U < 0.40f) Tree(false, 2.5f * 100.f, 5.5f * 100.f, 1.8f);
			else if (U < 0.52f && bNearRoad) Low(D.Plants, D.PlantH, 25.f, 60.f);
			break;
		case 60:
			if (U < 0.16f) Tree(false, 2.f * 100.f, 5.f * 100.f, 1.9f);
			else if (U < 0.28f) Low(D.Shrubs, D.ShrubH, 35.f, 90.f);
			else if (U < 0.35f) Rock(150.f, 600.f, 0.4f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Glacier)
	{
		// Old western redcedar and hemlock low down; subalpine fir and spruce, narrow spires, higher up; alder
		// and huckleberry thickets; meadows of beargrass; krummholz clumps near the pass; scree and crags.
		const bool bLow = Z < 1500.f * 100.f;
		switch (Cover)
		{
		case 10:
			if (bLow) { if (U < 0.62f) Tree(false, 18.f * 100.f, 38.f * 100.f); else if (U < 0.7f) Tree(true, 8.f * 100.f, 15.f * 100.f); else if (U < 0.84f) Low(D.Shrubs, D.ShrubH, 100.f, 250.f); }
			else if (U < 0.62f) Tree(false, 7.f * 100.f, 18.f * 100.f, 0.7f);
			else if (U < 0.8f) Low(D.Shrubs, D.ShrubH, 80.f, 200.f);
			else if (U < 0.86f) Rock(150.f, 500.f, 0.35f);
			break;
		case 20:
			if (U < 0.55f) Low(D.Shrubs, D.ShrubH, 80.f, 220.f);
			else if (U < 0.66f) Tree(false, 4.f * 100.f, 10.f * 100.f, 0.7f);
			else if (U < 0.72f) Rock(150.f, 500.f, 0.35f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.35f && bNearRoad) Low(D.Plants, D.PlantH, 40.f, 90.f);
			else if (U < 0.42f) Low(D.Shrubs, D.ShrubH, 60.f, 150.f);
			else if (U < 0.47f && Snow < 0.3f) Tree(false, 3.f * 100.f, 9.f * 100.f, 0.75f);
			else if (U < 0.5f) Rock(120.f, 400.f, 0.35f);
			break;
		case 60: case 70:
			if (U < 0.3f && Snow < 0.5f) Rock(150.f, 700.f, 0.3f);
			else if (U < 0.36f) Low(D.Shrubs, D.ShrubH, 40.f, 110.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Fjord)
	{
		// Birch in the valley and up the lower wall, a few pines and spruces on the valley floor, willow and
		// juniper scrub, grass and heather; the gneiss shed into boulders and scree.
		switch (Cover)
		{
		case 10:
			if (U < 0.6f) Tree(true, 6.f * 100.f, 13.f * 100.f, 0.85f);
			else if (U < 0.74f && Z < 500.f * 100.f) Tree(false, 10.f * 100.f, 20.f * 100.f);
			else if (U < 0.88f) Low(D.Shrubs, D.ShrubH, 70.f, 200.f);
			break;
		case 20:
			if (U < 0.5f) Low(D.Shrubs, D.ShrubH, 60.f, 200.f);
			else if (U < 0.62f) Tree(true, 3.f * 100.f, 7.f * 100.f, 0.9f);
			else if (U < 0.68f) Rock(120.f, 450.f, 0.35f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.35f && bNearRoad) Low(D.Plants, D.PlantH, 30.f, 80.f);
			else if (U < 0.42f) Low(D.Shrubs, D.ShrubH, 50.f, 140.f);
			else if (U < 0.45f && Snow < 0.3f) Tree(true, 4.f * 100.f, 8.f * 100.f, 0.9f);
			else if (U < 0.48f) Rock(120.f, 500.f, 0.35f);
			break;
		case 60: case 70:
			if (U < 0.35f && Snow < 0.5f) Rock(150.f, 800.f, 0.3f);
			else if (U < 0.45f) Low(D.Shrubs, D.ShrubH, 40.f, 100.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Rockies)
	{
		// Lodgepole pine and white spruce on the valley floor, a few aspens gone yellow; Engelmann spruce and
		// subalpine fir, narrow spires, up to the treeline, stunted near it; willow and dwarf birch on the flats
		// and in the wet meadows; limestone scree under the cliffs.
		const float Up = SmoothStep01((Z / 100.f - 1750.f) / 400.f);    // 0 valley floor .. 1 near the treeline
		const float Stunt = 1.f - 0.6f * SmoothStep01((Z / 100.f - 2050.f) / 200.f);
		switch (Cover)
		{
		case 10:
			if (U < 0.68f) Tree(false, FMath::Lerp(16.f, 10.f, Up) * 100.f * Stunt, FMath::Lerp(28.f, 20.f, Up) * 100.f * Stunt, FMath::Lerp(0.75f, 0.58f, Up));
			else if (U < 0.74f && Up < 0.5f) Tree(true, 8.f * 100.f, 15.f * 100.f, 0.8f);
			else if (U < 0.88f) Low(D.Shrubs, D.ShrubH, 60.f, 180.f);
			else if (U < 0.92f) Rock(150.f, 500.f, 0.35f);
			break;
		case 20:
			if (U < 0.6f) Low(D.Shrubs, D.ShrubH, 50.f, 170.f);
			else if (U < 0.68f) Tree(false, 3.f * 100.f * Stunt, 9.f * 100.f * Stunt, 0.6f);
			else if (U < 0.74f) Rock(120.f, 450.f, 0.35f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.3f && bNearRoad) Low(D.Plants, D.PlantH, 30.f, 70.f);
			else if (U < 0.42f) Low(D.Shrubs, D.ShrubH, 40.f, 130.f);
			else if (U < 0.45f && Snow < 0.3f) Tree(false, 3.f * 100.f * Stunt, 12.f * 100.f * Stunt, 0.6f);
			else if (U < 0.5f) Rock(120.f, 400.f, 0.35f);
			break;
		case 60: case 70:
			if (U < 0.34f && Snow < 0.5f) Rock(150.f, 800.f, 0.3f);
			else if (U < 0.4f) Low(D.Shrubs, D.ShrubH, 30.f, 90.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Appalachian)
	{
		// Northern hardwoods: red and sugar maple, yellow birch, beech, oak and hickory, turning; hemlock in the
		// coves, red spruce and Fraser fir on the high shoulders of Grandfather; rhododendron and mountain laurel
		// thickets; the Parkway's mown grass verges; quartzite boulders.
		const bool bHigh = Z > 1400.f * 100.f;
		switch (Cover)
		{
		case 10:
			if (U < (bHigh ? 0.38f : 0.68f)) Tree(true, 12.f * 100.f, 24.f * 100.f, 0.95f);
			else if (U < 0.82f) Tree(false, bHigh ? 8.f * 100.f : 14.f * 100.f, bHigh ? 16.f * 100.f : 26.f * 100.f, bHigh ? 0.65f : 0.85f);
			else if (U < 0.95f) Low(D.Shrubs, D.ShrubH, 150.f, 350.f);
			break;
		case 20:
			if (U < 0.55f) Low(D.Shrubs, D.ShrubH, 120.f, 300.f);
			else if (U < 0.72f) Tree(true, 5.f * 100.f, 11.f * 100.f, 1.f);
			else if (U < 0.78f) Rock(120.f, 400.f, 0.35f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.38f && bNearRoad) Low(D.Plants, D.PlantH, 25.f, 60.f);
			else if (U < 0.46f) Low(D.Shrubs, D.ShrubH, 80.f, 200.f);
			else if (U < 0.52f) Tree(true, 8.f * 100.f, 16.f * 100.f, 1.05f);
			break;
		case 60:
			if (U < 0.4f) Rock(150.f, 700.f, 0.3f);
			else if (U < 0.55f) Low(D.Shrubs, D.ShrubH, 80.f, 220.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Cascadia)
	{
		// Douglas fir, western redcedar and hemlock, tall and dark; bigleaf maple and red alder, yellow and half bare;
		// vine maple, sword fern and salal underneath; moss on everything; talus under the basalt cliffs.
		switch (Cover)
		{
		case 10:
			if (U < 0.58f) Tree(false, 26.f * 100.f, 48.f * 100.f, 0.8f);
			else if (U < 0.82f) Tree(true, 12.f * 100.f, 22.f * 100.f, 1.f);
			else if (U < 0.96f) Low(D.Shrubs, D.ShrubH, 100.f, 280.f);
			break;
		case 20:
			if (U < 0.6f) Low(D.Shrubs, D.ShrubH, 80.f, 250.f);
			else if (U < 0.75f) Tree(true, 6.f * 100.f, 12.f * 100.f, 1.f);
			else if (U < 0.8f) Tree(false, 8.f * 100.f, 20.f * 100.f, 0.8f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.42f && bNearRoad) Low(D.Plants, D.PlantH, 40.f, 90.f);
			else if (U < 0.56f) Low(D.Shrubs, D.ShrubH, 70.f, 180.f);
			else if (U < 0.6f) Tree(true, 8.f * 100.f, 16.f * 100.f, 1.f);
			break;
		case 60:
			if (U < 0.32f) Rock(150.f, 600.f, 0.3f);
			else if (U < 0.44f) Low(D.Shrubs, D.ShrubH, 50.f, 150.f);
			else if (U < 0.47f) Tree(false, 10.f * 100.f, 24.f * 100.f, 0.75f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Atlantic)
	{
		// Bare skerries: grass, heather and juniper low against the wind, the odd wind-bent birch or rowan in a
		// hollow, a spruce shelterbelt by a farm; gneiss boulders and slabs.
		switch (Cover)
		{
		case 10:
			if (U < 0.45f) Tree(true, 3.f * 100.f, 7.f * 100.f, 1.15f);
			else if (U < 0.62f) Tree(false, 6.f * 100.f, 12.f * 100.f, 0.8f);
			else if (U < 0.85f) Low(D.Shrubs, D.ShrubH, 50.f, 140.f);
			break;
		case 20:
			if (U < 0.5f) Low(D.Shrubs, D.ShrubH, 30.f, 80.f);
			else if (U < 0.6f) Rock(120.f, 400.f, 0.4f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.32f && bNearRoad) Low(D.Plants, D.PlantH, 20.f, 50.f);
			else if (U < 0.44f) Low(D.Shrubs, D.ShrubH, 25.f, 70.f);
			else if (U < 0.5f) Rock(120.f, 450.f, 0.45f);
			break;
		case 60:
			if (U < 0.42f) Rock(150.f, 700.f, 0.4f);
			else if (U < 0.5f) Low(D.Shrubs, D.ShrubH, 20.f, 60.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Fynbos)
	{
		// Fynbos: knee- to head-high protea, erica and restio, sandy and open, granite boulders everywhere under the
		// sandstone; dark milkwood and the odd stone pine or gum only in the gullies and above Hout Bay.
		switch (Cover)
		{
		case 10:
			if (U < 0.35f) Tree(true, 4.f * 100.f, 8.f * 100.f, 1.25f);
			else if (U < 0.55f) Tree(false, 10.f * 100.f, 18.f * 100.f, 1.f);
			else if (U < 0.85f) Low(D.Shrubs, D.ShrubH, 80.f, 220.f);
			else if (U < 0.92f) Rock(120.f, 450.f, 0.35f);
			break;
		case 20:
			if (U < 0.74f) Low(D.Shrubs, D.ShrubH, 50.f, 200.f);
			else if (U < 0.84f && bNearRoad) Low(D.Plants, D.PlantH, 40.f, 90.f);
			else if (U < 0.93f) Rock(100.f, 450.f, 0.35f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.3f && bNearRoad) Low(D.Plants, D.PlantH, 30.f, 80.f);
			else if (U < 0.64f) Low(D.Shrubs, D.ShrubH, 40.f, 150.f);
			else if (U < 0.73f) Rock(100.f, 400.f, 0.35f);
			break;
		case 60:
			if (U < 0.45f) Rock(150.f, 800.f, 0.3f);
			else if (U < 0.64f) Low(D.Shrubs, D.ShrubH, 30.f, 110.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Eucalypt)
	{
		// The Otways: tall, open-crowned blue gum, messmate and mountain ash on pale trunks, blackwood and tree-fern
		// beneath; wind-shorn tea-tree and coast banksia on the cliff tops; paddock gums in the farmland.
		// Between the road and the sea, the salt wind keeps it to scrub and the odd stunted tree: the sea shows.
		if (Z < RoadZ - 150.f && Z < 3500.f && RoadDist < 20000.f && (Cover == 10 || Cover == 20))
		{
			if (U < 0.62f) Low(D.Shrubs, D.ShrubH, 70.f, 240.f);
			else if (U < 0.7f) Tree(true, 3.5f * 100.f, 7.f * 100.f, 1.3f);
			else if (U < 0.76f) Rock(100.f, 350.f, 0.4f);
			return;
		}
		switch (Cover)
		{
		case 10:
			if (U < 0.62f) Tree(true, 22.f * 100.f, 42.f * 100.f, 0.62f);
			else if (U < 0.8f) Tree(true, 6.f * 100.f, 12.f * 100.f, 0.9f);
			else if (U < 0.96f) Low(D.Shrubs, D.ShrubH, 120.f, 320.f);
			break;
		case 20:
			if (U < 0.62f) Low(D.Shrubs, D.ShrubH, 80.f, 260.f);
			else if (U < 0.76f) Tree(true, 5.f * 100.f, 11.f * 100.f, 1.f);
			else if (U < 0.84f && bNearRoad) Low(D.Plants, D.PlantH, 40.f, 90.f);
			break;
		case 30: case 40: case 90: case 100:
			if (U < 0.4f && bNearRoad) Low(D.Plants, D.PlantH, 30.f, 70.f);
			else if (U < 0.5f) Low(D.Shrubs, D.ShrubH, 70.f, 180.f);
			else if (U < 0.53f) Tree(true, 14.f * 100.f, 28.f * 100.f, 0.8f);
			break;
		case 60:
			if (U < 0.34f) Rock(150.f, 550.f, 0.3f);
			else if (U < 0.5f) Low(D.Shrubs, D.ShrubH, 60.f, 160.f);
			break;
		default:
			break;
		}
		return;
	}
	if (Biome == ESHBiome::Coast)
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
			for (int32 K = 0; K < FMath::RoundToInt(7.f * GTreeDensity); ++K)
			{
				const float Lat = K == 0 ? R.FRandRange(620.f, 1200.f) : R.FRandRange(1000.f + (K - 1) * 650.f, 1700.f + (K - 1) * 650.f);
				if (Lat > Ext + 3000.f) continue;
				const FVector2D P = FVector2D(S.P) + T * R.FRandRange(0.f, ZenStep) + Rt * (Side * Lat);
				int32 I; float L, Dist, RZ;
				const float RD = Nearest(NG, P.X, P.Y, I, L, Dist, RZ) ? Dist : 1e9f;
				const float Z = Ground(P.X, P.Y);
				PlantAt(D, P.X, P.Y, RD, Z, Slope(P.X, P.Y), CoverAt(P.X, P.Y), R, true, RD < 1e8f ? RZ : 1e9f);
			}
			// Granite boulders along the lake shore and in the shallows (Sand Harbor).
			if (bLake && Biome == ESHBiome::Sierra && R.FRand() < 0.5f)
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
	const int32 Count = FMath::RoundToInt(520.f * GTreeDensity);
	for (int32 K = 0; K < Count; ++K)
	{
		const double X = R.FRandRange(Rect.Min.X, Rect.Max.X), Y = R.FRandRange(Rect.Min.Y, Rect.Max.Y);
		int32 I; float Lat, Dist, RZ;
		const float RD = Nearest(NG, X, Y, I, Lat, Dist, RZ) ? Dist : 1e9f;
		if (RD < 3800.f) continue;   // the road chunks plant the first 40 m
		const float Z = GroundZ(NG, X, Y);
		const float DX = GroundZ(NG, X + 150.0, Y) - GroundZ(NG, X - 150.0, Y), DY = GroundZ(NG, X, Y + 150.0) - GroundZ(NG, X, Y - 150.0);
		PlantAt(D, X, Y, RD, Z, FMath::Sqrt(DX * DX + DY * DY) / 300.f, CoverAt(X, Y), R, false, RD < 1e8f ? RZ : 1e9f);
		if (bLake && Biome == ESHBiome::Sierra && K % 4 == 0)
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
		const FVector MidP = Pos((GA + GB) / 2, 0.f, 0.f);
		const bool bOverWater = Lowest < WaterLevelAt(MidP.X, MidP.Y) + 100.f;
		if (bOverWater && (GB - GA) * ZenStep > 12000.f)
		{
			// A cantilever over a sound (Storseisundet): a box girder, deepest over its two piers in the water,
			// thinning to the middle of the main span and to the abutments.
			const int32 PA = GA + (GB - GA) / 4, PB = GB - (GB - GA) / 4;
			for (int32 G = GA - 1; G <= GB; ++G)
			{
				const float ToPier = float(FMath::Min(FMath::Abs(G - PA), FMath::Abs(G - PB))) / float(FMath::Max(1, (PB - PA) / 2));
				const float Depth = FMath::Lerp(650.f, 230.f, SmoothStep01(ToPier));
				Box(Concrete, Pos(G, 0.f, -100.f - Depth * 0.5f), Pos(G + 1, 0.f, -100.f - Depth * 0.5f), 820.f, Depth);
			}
			for (const int32 G : {PA, PB})
			{
				const FVector P = Pos(G, 0.f, 0.f);
				Column(Concrete, FVector(P.X, P.Y, GroundOf(G) - 300.f), float(P.Z) - 700.f, 700.f, 380.f, Yaw(G));
			}
			UE_LOG(LogTemp, Log, TEXT("SmallHours route: bridge %s, %.0f m, deck %.0f m above the water (cantilever)"), *Br.Name, (Br.D1 - Br.D0) / 100.f, (DeckLow - WaterLevelAt(MidP.X, MidP.Y)) / 100.f);
			continue;
		}
		if (Height > 2500.f && !bOverWater)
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

void ASHRouteRoad::BuildGalleries()
{
	// Chapman's Peak's rock-fall shelters: a concrete roof slab over the road, a wall against the cliff on the
	// uphill side, square columns on the side that falls to the sea, so the light comes in in bars.
	if (Galleries.Num() == 0) return;
	UInstancedStaticMeshComponent* Concrete = NewISM(SHAssets::Cube(), ConcreteMat, true, true, Fixed);
	constexpr float Roof = 580.f, Slab = 70.f;
	for (const FSHRouteGallery& Gy : Galleries)
	{
		// Which side the ground falls away on.
		const float Mid = 0.5f * (Gy.D0 + Gy.D1);
		const FVector Pa = LocationAt(Mid, 1500.f), Pb = LocationAt(Mid, -1500.f);
		const float Open = DataHeight(Pa.X, Pa.Y) < DataHeight(Pb.X, Pb.Y) ? 1.f : -1.f;
		const float InnerLat = -Open * (AsphaltHalf + 140.f), OuterLat = Open * (AsphaltHalf + 70.f);
		const int32 Pieces = FMath::Max(1, FMath::CeilToInt((Gy.D1 - Gy.D0) / 300.f));
		for (int32 K = 0; K < Pieces; ++K)
		{
			const float D0 = FMath::Lerp(Gy.D0, Gy.D1, float(K) / Pieces), D1 = FMath::Lerp(Gy.D0, Gy.D1, float(K + 1) / Pieces);
			const FVector A = LocationAt(D0, 0.f), B = LocationAt(D1, 0.f);
			const FVector X = (B - A).GetSafeNormal();
			const FRotator Rot = FRotationMatrix::MakeFromXZ(X, FVector::UpVector).Rotator();
			const float Len = float(FVector::Dist(A, B)) + 6.f;
			const float Width = FMath::Abs(OuterLat - InnerLat) + 80.f;
			const FVector RoofMid = (LocationAt(D0, 0.5f * (InnerLat + OuterLat)) + LocationAt(D1, 0.5f * (InnerLat + OuterLat))) * 0.5f;
			Concrete->AddInstance(FTransform(Rot, RoofMid + FVector(0, 0, Roof + Slab * 0.5f), FVector(Len / 100.f, Width / 100.f, Slab / 100.f)), true);
			const FVector WallMid = (LocationAt(D0, InnerLat) + LocationAt(D1, InnerLat)) * 0.5f;
			Concrete->AddInstance(FTransform(Rot, WallMid + FVector(0, 0, Roof * 0.5f - 50.f), FVector(Len / 100.f, 0.8f, (Roof + 100.f) / 100.f)), true);
			// A beam along the open edge, and a column every 6 m.
			const FVector EdgeMid = (LocationAt(D0, OuterLat) + LocationAt(D1, OuterLat)) * 0.5f;
			Concrete->AddInstance(FTransform(Rot, EdgeMid + FVector(0, 0, Roof - 45.f), FVector(Len / 100.f, 0.7f, 0.9f)), true);
		}
		for (float D = Gy.D0; D <= Gy.D1 + 1.f; D += 600.f)
		{
			const FVector P = LocationAt(FMath::Min(D, Gy.D1), OuterLat);
			Concrete->AddInstance(FTransform(FRotator(0.f, YawAt(D), 0.f), P + FVector(0, 0, Roof * 0.5f - 100.f), FVector(0.6f, 0.6f, (Roof + 200.f) / 100.f)), true);
		}
		UE_LOG(LogTemp, Log, TEXT("SmallHours route: gallery %.0f m long, open to the %s"), (Gy.D1 - Gy.D0) / 100.f, Open > 0.f ? TEXT("right") : TEXT("left"));
	}
}

void ASHRouteRoad::BuildTunnels()
{
	// A bore through the rock: walls and an arched roof of dark rock, and at each end a portal, a wall of rock
	// round the arch that stands in front of the step the terrain takes from the road's cut to the rock above.
	if (Tunnels.Num() == 0) return;
	UInstancedStaticMeshComponent* Lining = NewISM(SHAssets::Cube(), TunnelMat, true, true, Fixed);
	UInstancedStaticMeshComponent* Portal = NewISM(SHAssets::Cube(), RockMat, true, true, Fixed);
	UInstancedStaticMeshComponent* Crags = BoulderMesh ? NewISM(BoulderMesh, RockMat, false, true, Fixed) : nullptr;
	auto Pos = [&](float D, float Lat, float Up)
	{
		const FVector P = LocationAt(D, Lat);
		return P + FVector(0, 0, Up);
	};
	auto Tan = [&](float D) { return (LocationAt(D + 100.f, 0.f) - LocationAt(D - 100.f, 0.f)).GetSafeNormal(); };
	constexpr float Spring = 430.f, Crown = 610.f;   // the arch springs from the walls at 4.3 m and rises to 6.1 m
	for (const FSHRouteTunnel& T : Tunnels)
	{
		const int32 GA = FMath::CeilToInt(T.D0 / ZenStep), GB = FMath::FloorToInt(T.D1 / ZenStep);
		const float PA = (GA - 0.5f) * ZenStep, PB = (GB + 0.5f) * ZenStep;   // the portals
		// The bore, in 2 m pieces from portal to portal.
		const int32 Pieces = FMath::Max(1, FMath::CeilToInt((PB - PA) / 200.f));
		for (int32 K = 0; K < Pieces; ++K)
		{
			const float D0 = FMath::Lerp(PA, PB, float(K) / Pieces), D1 = FMath::Lerp(PA, PB, float(K + 1) / Pieces);
			const FVector X = (LocationAt(D1, 0.f) - LocationAt(D0, 0.f)).GetSafeNormal();
			const float Len = float(FVector::Dist(LocationAt(D0, 0.f), LocationAt(D1, 0.f))) + 4.f;
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const FVector Mid = (Pos(D0, Side * (TunnelHalf + 60.f), 0.f) + Pos(D1, Side * (TunnelHalf + 60.f), 0.f)) * 0.5f;
				Lining->AddInstance(FTransform(FRotationMatrix::MakeFromXZ(X, FVector::UpVector).Rotator(), Mid + FVector(0, 0, (Spring - 120.f) * 0.5f),
					FVector(Len / 100.f, 1.2f, (Spring + 120.f) / 100.f)), true);
			}
			// The roof: an arch of eight facets.
			const FVector Right = FVector::CrossProduct(FVector::UpVector, X).GetSafeNormal();
			const FVector Centre = (LocationAt(D0, 0.f) + LocationAt(D1, 0.f)) * 0.5f;
			for (int32 F = 0; F < 8; ++F)
			{
				const float A0 = PI * F / 8.f, A1 = PI * (F + 1) / 8.f;
				const FVector2D P0(TunnelHalf * FMath::Cos(A0), Spring + (Crown - Spring) * FMath::Sin(A0));
				const FVector2D P1(TunnelHalf * FMath::Cos(A1), Spring + (Crown - Spring) * FMath::Sin(A1));
				const FVector2D M = (P0 + P1) * 0.5f, Dir = (P1 - P0).GetSafeNormal(), Out(-Dir.Y, Dir.X);
				const FVector Across = Right * Dir.X + FVector::UpVector * Dir.Y;
				const FVector Up3 = -(Right * Out.X + FVector::UpVector * Out.Y);   // away from the bore
				const FVector C3 = Centre + Right * M.X + FVector::UpVector * M.Y + Up3 * 60.f;
				Lining->AddInstance(FTransform(FRotationMatrix::MakeFromXY(X, Across).Rotator(), C3, FVector(Len / 100.f, float(FVector2D::Distance(P0, P1)) / 100.f + 0.06f, 1.2f)), true);
			}
		}
		// The portals: piers either side of the arch, the spandrels over it stepped to follow its curve, and a
		// face of rock up to the ground above.
		FNearGrid NG;
		{
			FBox2D Box(ForceInit);
			Box += FVector2D(LocationAt(PA, 0.f));
			Box += FVector2D(LocationAt(PB, 0.f));
			MakeNearGrid(Box.ExpandBy(6000.0), 17500.f, NG);
		}
		for (int32 End = 0; End < 2; ++End)
		{
			const float P = End == 0 ? PA : PB;
			const float Inward = End == 0 ? 1.f : -1.f;
			const float FaceD = P - Inward * 80.f;   // the wall stands just outside the bore
			const FVector X = Tan(P) * Inward;
			const FRotator Rot = FRotationMatrix::MakeFromXZ(X, FVector::UpVector).Rotator();
			const FVector Base = LocationAt(FaceD, 0.f);
			// The face reaches up to the highest ground just inside the portal (where the terrain is cut away).
			float Top = float(Base.Z) + TunnelRoof;
			for (float Lat = -900.f; Lat <= 900.f; Lat += 150.f)
			{
				const FVector Q = LocationAt(P + Inward * 450.f, Lat);
				Top = FMath::Max(Top, GroundZ(NG, Q.X, Q.Y));
			}
			Top += 150.f;
			const FVector Right = FVector::CrossProduct(FVector::UpVector, X).GetSafeNormal();
			auto Block = [&](float L0, float L1, float Z0, float Z1)
			{
				const FVector C = Base + Right * ((L0 + L1) * 0.5f);
				Portal->AddInstance(FTransform(Rot, FVector(C.X, C.Y, float(Base.Z) + (Z0 + Z1) * 0.5f), FVector(1.6f, (L1 - L0) / 100.f, (Z1 - Z0) / 100.f)), true);
			};
			const float Outer = TunnelHalf + 520.f;
			Block(-Outer, -TunnelHalf, -250.f, Top - float(Base.Z));
			Block(TunnelHalf, Outer, -250.f, Top - float(Base.Z));
			Block(-TunnelHalf, TunnelHalf, Crown, Top - float(Base.Z));
			for (int32 Step = 0; Step < 4; ++Step)
			{
				const float L = TunnelHalf * (1.f - 0.25f * (Step + 1));
				const float Z = Spring + (Crown - Spring) * FMath::Sqrt(FMath::Max(0.f, 1.f - FMath::Square(L / TunnelHalf)));
				Block(L, TunnelHalf * (1.f - 0.25f * Step), Z, Crown + 10.f);
				Block(-TunnelHalf * (1.f - 0.25f * Step), -L, Z, Crown + 10.f);
			}
			// Boulders heaped round the face and along its top, so it reads as broken rock and not a wall.
			if (BoulderMesh)
			{
				FRandomStream BR(int32(P) + 31 * End);
				const float BSize = float(BoulderMesh->GetBoundingBox().GetSize().GetMax());
				for (int32 K = 0; K < 22; ++K)
				{
					const float Lat = BR.FRandRange(-Outer - 200.f, Outer + 200.f);
					// Over the arch: along the top of the face; beside it: down the sides to the ground.
					const bool bSide = FMath::Abs(Lat) > TunnelHalf + 150.f;
					const float Z = bSide ? BR.FRandRange(-100.f, Top - float(Base.Z)) : Top - float(Base.Z) - BR.FRandRange(0.f, 200.f);
					const float Size = BR.FRandRange(350.f, 900.f);
					const FVector Q = Base + Right * Lat - X * BR.FRandRange(-120.f, 160.f) + FVector(0, 0, Z);
					const FRotator BRot(BR.FRandRange(-40.f, 40.f), BR.FRandRange(0.f, 360.f), BR.FRandRange(-40.f, 40.f));
					Crags->AddInstance(FTransform(BRot, Q, FVector(Size / BSize) * FVector(1.f, 1.f, BR.FRandRange(0.6f, 1.f))), true);
				}
			}
			// A cap of rock over the cut-away cells just inside the portal.
			const FVector CapC = LocationAt(P + Inward * 260.f, 0.f);
			Portal->AddInstance(FTransform(Rot, FVector(CapC.X, CapC.Y, float(CapC.Z) + (Crown + 40.f + Top - float(CapC.Z)) * 0.5f),
				FVector(5.6f, Outer * 2.f / 100.f, FMath::Max(0.5f, (Top - float(CapC.Z) - Crown - 40.f) / 100.f))), true);
		}
		UE_LOG(LogTemp, Log, TEXT("SmallHours route: tunnel %.0f - %.0f m (%.0f m)"), PA / 100.f, PB / 100.f, (PB - PA) / 100.f);
	}
}

void ASHRouteRoad::BuildFalls()
{
	// White water where the mapped streams drop steeply (Stigfossen beside the Troll's Ladder, Haystack Creek,
	// the cascades off the Garden Wall), laid over the rock as ribbons that widen where the fall is hardest;
	// and the meltwater streaming down the Weeping Wall onto the road.
	if (!FallsMat) return;
	FMeshBuffers M;
	int32 FallPoints = 0;
	for (const FStream& St : Streams)
	{
		const int32 N = St.Pts.Num();
		if (N < 4) continue;
		FBox2D Box(ForceInit);
		for (const FVector2D& P : St.Pts) Box += P;
		FNearGrid NG;
		MakeNearGrid(Box.ExpandBy(3000.0), 17500.f, NG);
		TArray<float> Zs;
		Zs.SetNumUninitialized(N);
		for (int32 I = 0; I < N; ++I) Zs[I] = DataHeight(St.Pts[I].X, St.Pts[I].Y);
		int32 PrevL = -1, PrevC = -1, PrevR = -1;
		float U = 0.f;
		for (int32 I = 0; I < N; ++I)
		{
			const int32 IA = FMath::Max(I - 1, 0), IB = FMath::Min(I + 1, N - 1);
			const float Run = float(FVector2D::Distance(St.Pts[IA], St.Pts[IB]));
			const float Drop = FMath::Abs(Zs[IA] - Zs[IB]);
			const float Slope = Run > 1.f ? Drop / Run : 0.f;
			// White water where the bed is steep (a river shows it sooner); broken up along its length, as a
			// creek shows in flashes between the rocks and the trees.
			float Strength = St.bRiver ? SmoothStep01((Slope - 0.2f) / 0.4f) : SmoothStep01((Slope - 0.5f) / 0.5f);
			Strength *= FMath::Clamp(0.55f + 0.9f * FMath::PerlinNoise1D(U * 2.3f + St.Pts[0].X * 1e-3f), 0.f, 1.f);
			int32 RI; float RL, RD, RZ;
			if (Nearest(NG, St.Pts[I].X, St.Pts[I].Y, RI, RL, RD, RZ) && RD < 1500.f) Strength = 0.f;   // under the road and its bridges
			if (I > 0) U += float(FVector2D::Distance(St.Pts[I - 1], St.Pts[I])) / 1500.f;
			if (Strength < 0.03f)
			{
				PrevL = PrevC = PrevR = -1;
				continue;
			}
			const FVector2D T = (St.Pts[IB] - St.Pts[IA]).GetSafeNormal();
			const FVector2D Nm(-T.Y, T.X);
			const float W = (St.bRiver ? 800.f : 220.f) * (0.6f + 0.8f * Strength);
			const float Lift = 30.f + 150.f * FMath::Min(Slope, 1.5f);
			auto V = [&](const FVector2D& Q, float Alpha)
			{
				const int32 Idx = M.Add(FVector(Q.X, Q.Y, DataHeight(Q.X, Q.Y) + Lift), FVector::UpVector);
				M.C[Idx] = FLinearColor(1.f, 1.f, 1.f, Alpha);
				return Idx;
			};
			const int32 L = V(St.Pts[I] - Nm * (W * 0.5f), 0.85f * Strength);
			const int32 C = V(St.Pts[I], 0.85f * Strength);
			const int32 R = V(St.Pts[I] + Nm * (W * 0.5f), 0.85f * Strength);
			M.UV[L] = FVector2D(U, 0.f);
			M.UV[C] = FVector2D(U, 0.5f);
			M.UV[R] = FVector2D(U, 1.f);
			if (PrevC >= 0)
			{
				M.Quad(PrevL, L, PrevC, C);
				M.Quad(PrevC, C, PrevR, R);
			}
			PrevL = L; PrevC = C; PrevR = R;
			++FallPoints;
		}
	}
	// The Weeping Wall: water streaming down the cut above the road in threads, a couple of metres apart.
	FRandomStream Rng(77);
	int32 Threads = 0;
	for (const FSHRoutePlace& P : Places)
	{
		if (P.Kind != TEXT("cliff") || P.D1 <= P.D0 + 1000.f || P.Offset > 3000.f) continue;
		FNearGrid NG;
		{
			FBox2D Box(ForceInit);
			for (float D = P.D0; D <= P.D1; D += 2000.f) Box += FVector2D(LocationAt(D, 0.f));
			Box += FVector2D(LocationAt(P.D1, 0.f));
			MakeNearGrid(Box.ExpandBy(8000.0), 17500.f, NG);
		}
		const FVector Lf = LocationAt(0.5f * (P.D0 + P.D1), -2000.f), Rt = LocationAt(0.5f * (P.D0 + P.D1), 2000.f);
		const float Up = DataHeight(Lf.X, Lf.Y) > DataHeight(Rt.X, Rt.Y) ? -1.f : 1.f;   // the side the cliff rises on
		for (float D = P.D0; D <= P.D1; D += Rng.FRandRange(150.f, 380.f))
		{
			const float W = Rng.FRandRange(50.f, 160.f);
			const float Height = Rng.FRandRange(1400.f, 3200.f);
			const float Alpha = Rng.FRandRange(0.55f, 1.f);
			int32 PL = -1, PR = -1;
			float U = 0.f;
			// From the top down to the foot of the cut beside the road.
			for (float Lat = Height; Lat >= 760.f; Lat -= 160.f)
			{
				const FVector A = LocationAt(D - W * 0.5f, Up * Lat), B = LocationAt(D + W * 0.5f, Up * Lat);
				const int32 IL = M.Add(FVector(A.X, A.Y, GroundZ(NG, A.X, A.Y) + 14.f), FVector::UpVector);
				const int32 IR = M.Add(FVector(B.X, B.Y, GroundZ(NG, B.X, B.Y) + 14.f), FVector::UpVector);
				M.C[IL] = M.C[IR] = FLinearColor(1.f, 1.f, 1.f, Alpha * SmoothStep01((Height - Lat) / 400.f + 0.2f));
				M.UV[IL] = FVector2D(U, 0.f);
				M.UV[IR] = FVector2D(U, 1.f);
				if (PL >= 0) M.Quad(PL, IL, PR, IR);
				PL = IL; PR = IR;
				U += 160.f / 1500.f;
			}
			++Threads;
		}
		UE_LOG(LogTemp, Log, TEXT("SmallHours route: %s, water down the %s side from %.0f to %.0f m (%d threads)"), *P.Name, Up < 0.f ? TEXT("left") : TEXT("right"), P.D0 / 100.f, P.D1 / 100.f, Threads);
	}
	if (M.T.Num() == 0) return;
	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(this);
	Mesh->SetupAttachment(GetRootComponent());
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->RegisterComponent();
	AddInstanceComponent(Mesh);
	Mesh->CreateMeshSection_LinearColor(0, M.V, M.T, M.N, M.UV, M.C, M.Tan, false);
	Mesh->SetMaterial(0, FallsMat);
	Fixed.Add(Mesh);
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: falls and cascades along %d stream points, %d triangles"), FallPoints, M.T.Num() / 3);
}

void ASHRouteRoad::BuildBreakers()
{
	// In a gale the swell breaks on the skerries and throws white water up and over the low causeways. Where the
	// open sea comes within 45 m of a low stretch of road, a wave breaks every 7 to 13 seconds.
	if (Storm <= 0.f || WaterLevel < -1e8f || bLake || !FallsMat) return;
	FRandomStream R(9127);
	const int32 N = Samples.Num();
	float LastD[2] = {-1e9f, -1e9f};
	for (int32 I = 2; I < N - 2; I += 2)
	{
		const float D = I * ZenStep;
		if (D < StartD - 30000.f || D > FinishD + 30000.f || IsTunnel(I)) continue;
		const FSample& S = At(I);
		if (float(S.P.Z) - WaterLevel > 700.f) continue;   // the road stands high here (the bridges)
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector2D Rt = S.R() * float(Side);
			float SeaLat = -1.f;
			for (float Lat = 900.f; Lat <= 3000.f; Lat += 250.f)
			{
				const FVector2D Q = FVector2D(S.P) + Rt * Lat;
				if (DataHeight(Q.X, Q.Y) < WaterLevel - 120.f) { SeaLat = Lat; break; }
			}
			if (SeaLat < 0.f || D - LastD[Side > 0] < R.FRandRange(25000.f, 50000.f)) continue;   // a few exposed spots
			LastD[Side > 0] = D;
			FBreaker B;
			const FVector2D Q = FVector2D(S.P) + Rt * FMath::Max(SeaLat - 200.f, 900.f);
			B.Pos = FVector(Q.X, Q.Y, FMath::Max(WaterLevel, DataHeight(Q.X, Q.Y)));
			B.Toward = -Rt;
			B.RoadDist = D;
			B.Period = R.FRandRange(7.f, 13.f);
			B.Phase = R.FRandRange(0.f, B.Period);
			B.Size = R.FRandRange(0.75f, 1.3f) * FMath::Clamp(1.5f - SeaLat / 4000.f, 0.6f, 1.2f);
			Breakers.Add(B);
		}
	}
	// One sheet of thrown water, built once in its own frame (X towards the road, Z up) and scaled per breaker:
	// a fan of ribbons that shoot up from the rocks and fall over towards the road, white streaks pouring down them.
	FMeshBuffers M;
	const int32 Ribbons = 9, Segs = 10;
	for (int32 K = 0; K < Ribbons; ++K)
	{
		const float A = FMath::DegreesToRadians(-55.f + 110.f * K / (Ribbons - 1));
		const FVector2D Dir(FMath::Cos(A), FMath::Sin(A));
		const float Reach = 1000.f * (0.75f + 0.25f * FMath::Cos(A * 1.4f)), Top = 1000.f * (0.7f + 0.3f * FMath::Cos(A));
		int32 PL = -1, PR = -1;
		for (int32 J = 0; J <= Segs; ++J)
		{
			const float T = float(J) / Segs;
			const float X = Reach * T, Zh = Top * 4.f * T * (1.f - T * 0.85f) * (1.f - 0.15f * T);
			const float W = 90.f + 260.f * T;
			const FVector C(Dir.X * X, Dir.Y * X, Zh);
			const FVector Side(-Dir.Y * W, Dir.X * W, 0.f);
			const int32 IL = M.Add(C - Side, FVector::UpVector), IR = M.Add(C + Side, FVector::UpVector);
			const float Alpha = 0.7f * (1.f - SmoothStep01((T - 0.55f) / 0.45f)) * SmoothStep01(T / 0.08f + 0.3f);
			M.C[IL] = M.C[IR] = FLinearColor(1.f, 1.f, 1.f, Alpha);
			// U runs down the sheet (the streaks pour from the crest back down), V across.
			M.UV[IL] = FVector2D(1.f - T, 0.f) * 2.f;
			M.UV[IR] = FVector2D((1.f - T) * 2.f, 1.f);
			if (PL >= 0) M.Quad(PL, IL, PR, IR);
			PL = IL; PR = IR;
		}
	}
	for (FBreaker& B : Breakers)
	{
		UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(this);
		Mesh->SetupAttachment(GetRootComponent());
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(false);
		Mesh->bUseAsyncCooking = true;
		Mesh->RegisterComponent();
		AddInstanceComponent(Mesh);
		Mesh->CreateMeshSection_LinearColor(0, M.V, M.T, M.N, M.UV, M.C, M.Tan, false);
		Mesh->SetMaterial(0, FallsMat);
		Mesh->SetWorldLocationAndRotation(B.Pos, FRotator(0.f, FMath::RadiansToDegrees(FMath::Atan2(B.Toward.Y, B.Toward.X)), 0.f));
		Mesh->SetWorldScale3D(FVector(0.01f));
		Mesh->SetVisibility(false);
		Fixed.Add(Mesh);
		B.Mesh = Mesh;
	}
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: %d places where the waves break over the road"), Breakers.Num());
}

void ASHRouteRoad::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (Breakers.Num() == 0) return;
	BreakerClock += DeltaSeconds;
	const FVector2D Near(Focus);
	for (FBreaker& B : Breakers)
	{
		const float Away = float(FVector2D::Distance(Near, FVector2D(B.Pos)));
		float Burst = 0.f;
		if (Away < 70000.f)
		{
			// Thrown up in half a second, hanging, then falling back over two.
			const float P = FMath::Fmod(BreakerClock + B.Phase, B.Period);
			const float Cycle = FMath::FloorToFloat((BreakerClock + B.Phase) / B.Period);
			const float Big = 0.7f + 0.3f * FMath::Frac(FMath::Sin(Cycle * 12.9898f + B.Period * 78.233f) * 43758.5453f);
			Burst = (P < 0.55f ? SmoothStep01(P / 0.55f) : P < 1.0f ? 1.f : 1.f - SmoothStep01((P - 1.0f) / 1.8f)) * Big;
		}
		B.Burst = Burst;
		if (!B.Mesh) continue;
		const bool bShow = Burst > 0.02f;
		if (B.Mesh->IsVisible() != bShow) B.Mesh->SetVisibility(bShow);
		if (bShow)
		{
			const float S = B.Size * Storm;
			B.Mesh->SetWorldScale3D(FVector(S * (0.55f + 0.45f * Burst), S * (0.6f + 0.4f * Burst), S * Burst));
		}
	}
}

float ASHRouteRoad::SurfHitAt(const FVector& Pos) const
{
	float Hit = 0.f;
	for (const FBreaker& B : Breakers)
	{
		if (B.Burst < 0.25f) continue;
		const FVector2D To = FVector2D(Pos) - FVector2D(B.Pos);
		const float Reach = 1100.f * B.Size * Storm;
		const float Along = float(FVector2D::DotProduct(To, B.Toward));
		const float Across = float(FMath::Abs(FVector2D::CrossProduct(B.Toward, To)));
		if (Along < 0.f || Along > Reach * 1.2f || Across > 900.f) continue;
		Hit = FMath::Max(Hit, B.Burst * (1.f - SmoothStep01((Along - Reach * 0.7f) / (Reach * 0.5f))) * (1.f - SmoothStep01((Across - 500.f) / 400.f)));
	}
	return Hit;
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

void ASHRouteRoad::SetLeafTint(float Amount, float Tiling)
{
	UMaterialInstanceDynamic* Leaf = Cast<UMaterialInstanceDynamic>(LeafMat);
	if (!Leaf) return;
	const FLinearColor Grey(0.5f, 0.5f, 0.5f, 0.f);
	const FLinearColor A = FMath::Lerp(Grey, AutumnA, Amount), B = FMath::Lerp(Grey, AutumnB, Amount);
	Leaf->SetVectorParameterValue(TEXT("BaseColor Tint"), A);
	Leaf->SetVectorParameterValue(TEXT("BaseColor Tint Leaves"), A);
	Leaf->SetVectorParameterValue(TEXT("BaseColor Noise Tint"), B);
	Leaf->SetScalarParameterValue(TEXT("Noise Tint Tiling"), Tiling);
	// Lit from behind, turned leaves glow orange; a cool tint (grey-green gum, fynbos) does not.
	const float Warm = FMath::Clamp((AutumnA.R - AutumnA.B - 0.1f) * 3.f, 0.f, 1.f);
	Leaf->SetVectorParameterValue(TEXT("Translucency Tint Leaves"), FMath::Lerp(Grey, FLinearColor(0.8f, 0.45f, 0.1f, 0.f), 0.6f * Amount * Warm));
}

void ASHRouteRoad::BuildVistaHouse(const FSHRoutePlace& P)
{
	// Vista House (1918) on the summit of Crown Point, the road looping round it: an octagon of grey sandstone
	// two storeys high, a band of windows under the eaves, a green copper dome and a lantern.
	const float Ground = FMath::Max(DataHeight(P.Pos.X, P.Pos.Y), float(LocationAt(P.Distance, 0.f).Z) - 100.f);
	const FVector Base(P.Pos.X, P.Pos.Y, Ground);
	UMaterialInterface* Sandstone = Stone(FromSRGB(150, 144, 128), 1.f, 0.6f, 120.f, 0.9f, 0.f);
	UMaterialInterface* Glass = SHAssets::Lit(this, FLinearColor(0.03f, 0.035f, 0.04f));
	UMaterialInterface* Copper = Stone(FromSRGB(92, 140, 116), 0.6f, 0.f, 200.f, 0.6f, 0.f);
	UInstancedStaticMeshComponent* Walls = NewISM(SHAssets::Cube(), Sandstone, true, true, Fixed);
	UInstancedStaticMeshComponent* Panes = NewISM(SHAssets::Cube(), Glass, false, false, Fixed);
	const float R = 670.f;                     // 44 ft across
	const float Side = 2.f * R * FMath::Tan(PI / 8.f);
	for (int32 K = 0; K < 8; ++K)
	{
		const float A = (K + 0.5f) * PI / 4.f;
		const FVector2D Dir(FMath::Cos(A), FMath::Sin(A));
		const FRotator Rot(0.f, FMath::RadiansToDegrees(A), 0.f);
		const FVector W(Base.X + Dir.X * R, Base.Y + Dir.Y * R, Base.Z);
		Walls->AddInstance(FTransform(Rot, W + FVector(0, 0, 450.f), FVector(1.2f, Side / 100.f, 9.f)), true);            // the lower storey
		Walls->AddInstance(FTransform(Rot, W - FVector(Dir.X, Dir.Y, 0.f) * 120.f + FVector(0, 0, 1180.f), FVector(1.2f, Side * 0.8f / 100.f, 2.6f)), true);   // the upper drum
		Panes->AddInstance(FTransform(Rot, W + FVector(Dir.X, Dir.Y, 0.f) * 2.f + FVector(0, 0, 560.f), FVector(1.2f, Side * 0.5f / 100.f, 3.2f)), true);       // tall windows
		Panes->AddInstance(FTransform(Rot, W - FVector(Dir.X, Dir.Y, 0.f) * 118.f + FVector(0, 0, 1190.f), FVector(1.2f, Side * 0.6f / 100.f, 1.2f)), true);   // the clerestory
		Walls->AddInstance(FTransform(Rot, W + FVector(Dir.X, Dir.Y, 0.f) * 40.f + FVector(0, 0, 930.f), FVector(1.6f, Side * 1.05f / 100.f, 0.6f)), true);    // the cornice
	}
	SHAssets::AddShape(this, nullptr, SHAssets::Sphere(), Copper, Base + FVector(0, 0, 1330.f), FVector(1120.f, 1120.f, 700.f));
	SHAssets::AddShape(this, nullptr, SHAssets::Cylinder(), Copper, Base + FVector(0, 0, 1720.f), FVector(160.f, 160.f, 180.f));
	SHAssets::AddShape(this, nullptr, SHAssets::Sphere(), Copper, Base + FVector(0, 0, 1830.f), FVector(150.f, 150.f, 110.f));
	UE_LOG(LogTemp, Log, TEXT("SmallHours route: Vista House at %.0f m"), Ground / 100.f);
}

void ASHRouteRoad::BuildLandmarks()
{
	for (const FSHRoutePlace& P : Places)
	{
		if (P.Kind == TEXT("landmark") && P.Name.Contains(TEXT("Vista House"))) BuildVistaHouse(P);
	}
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
