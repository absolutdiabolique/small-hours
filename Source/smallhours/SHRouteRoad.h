// Small Hours prototype - story mode roads: real places, driven by day.
//
// A route is a real road built from public geographic data by Tools/routes/build_routes.py into
// Content/Routes/<id>.shroute: the OpenStreetMap centreline with its bridges, USGS terrain heights
// (5 m near the road, 60 m out to the horizon), ESA WorldCover land cover, the water's surface and the
// named places beside the road. It streams like the Zen road (terrain tiles, road chunks, forest cells),
// with the ground taken from the elevation data and cut and filled where the road runs:
//  - terrain tiles coloured by land cover, slope and height (grass, scrub, forest floor, rock, sand),
//    with the sea or lake drawn over everything below the water's surface;
//  - trees, shrubs and boulders where the land cover says they grow;
//  - guardrails where the ground drops away, and the bridges (Bixby Creek's open-spandrel arch).
#pragma once

#include "CoreMinimal.h"
#include "SHZenRoad.h"
#include "SHRouteRoad.generated.h"

class UMaterialInterface;
class UInstancedStaticMeshComponent;

struct FSHRoutePlace
{
	FString Name;
	FString Kind;          // stream, viewpoint, cape, peak, bay, beach, park ...
	float Distance = 0.f;  // along the road (cm)
	FVector2D Pos = FVector2D::ZeroVector;   // world (cm)
	float Offset = 0.f;    // from the road (cm)
};

struct FSHRouteBridge
{
	FString Name;
	float D0 = 0.f, D1 = 0.f;   // along the road (cm)
	float Height = 0.f;         // deck above the lowest ground under it (cm)
};

UCLASS()
class SMALLHOURS_API ASHRouteRoad : public ASHZenRoad
{
	GENERATED_BODY()

public:
	ASHRouteRoad();

	/** Content/Routes/<RouteId>.shroute. Set before Build. */
	FString RouteId = TEXT("bigsur");

	virtual void Build() override;
	virtual float GetStartDistance() const override { return StartD; }
	virtual float GetFinishDistance() const override { return FinishD; }
	virtual bool IsEndless() const override { return false; }

	bool IsLoaded() const { return bLoaded; }
	const FString& GetTitle() const { return Title; }
	const FString& GetPlace() const { return Place; }
	const FString& GetAttribution() const { return Attribution; }
	const TArray<FSHRoutePlace>& GetPlaces() const { return Places; }
	const TArray<FSHRouteBridge>& GetBridges() const { return Bridges; }
	double GetOriginLat() const { return OriginLat; }
	double GetOriginLon() const { return OriginLon; }
	/** The water's surface (cm), or a very low number if the route has none. */
	float GetWaterLevel() const { return WaterLevel; }
	bool IsCoast() const { return bCoast; }

	/** Height (cm) of the elevation data alone (no road cut), anywhere on the map. */
	float DataHeight(double X, double Y) const;

protected:
	virtual void GrowRoad() override {}
	virtual float GroundZ(const FNearGrid& G, double X, double Y) const override;
	virtual bool TileNeedsRoad(const FBox2D& Rect) const override { return false; }
	virtual double FrontX() const override { return 1e18; }
	virtual void DressChunk(int32 G0, int32 G1, FChunk& Out, FRandomStream& R, const FNearGrid& NG) override;
	virtual void BuildForest(const FIntPoint& Cell) override;
	virtual bool RailAt(int32 G, int32 Side) const override;
	virtual bool IsBridge(int32 G) const override { return Bridge.IsValidIndex(G - Base) && Bridge[G - Base] != 0; }
	virtual float VergeZ(int32 G, float Lat) const override;
	virtual void ColorTile(const FIntVector& Key, SHRoadMath::FMeshBuffers& B) override;
	virtual void TileExtras(const FIntVector& Key, const FBox2D& Rect, double Cell, int32 N, const TArray<float>& Z, UProceduralMeshComponent* Mesh) override;

private:
	bool LoadRoute();
	void PrepareSamples();
	void BuildBridges();
	void BuildEnds();
	void BuildLandmarks();
	/** A material from M_SH_Stone (colour times a lichen-spotted stone pattern), or a flat one if it is missing. */
	UMaterialInterface* Stone(const FLinearColor& Color, float Detail, float Layers, float Scale, float Roughness, float Metallic);

	/** Land cover class (ESA WorldCover: 10 tree, 20 shrub, 30 grass, 40 crop, 50 built, 60 bare, 80 water...). */
	uint8 CoverAt(double X, double Y) const;
	/** The ground colour (linear) for a land cover class, slope (normal Z) and height, at a world position. */
	FLinearColor GroundColor(double X, double Y, float Z, float NormalZ, int32 Level) const;
	/** Place one tree/shrub/rock by the land cover at X, Y. Returns false if nothing grows there. */
	struct FDress;
	void PlantAt(FDress& D, double X, double Y, float RoadDist, float GroundZ, float Slope, uint8 Cover, FRandomStream& R, bool bNearRoad);

	// Grids (heights quantized to uint16: Z = ZMin + q * ZScale metres)
	struct FGrid
	{
		double X0 = 0.0, Y0 = 0.0, Cell = 1.0;   // metres
		int32 NX = 0, NY = 0;
		double ZMin = 0.0, ZScale = 1.0;
		TArray<uint16> Z;
		TArray<uint8> Cover;
		float H(int32 IX, int32 IY) const { return float(ZMin + ZScale * Z[FMath::Clamp(IY, 0, NY - 1) * NX + FMath::Clamp(IX, 0, NX - 1)]); }
	};
	FGrid Fine, Far;

	TArray<uint8> Bridge;    // per sample: on a bridge deck
	TArray<uint8> Rails;     // per sample: bit 0 left guardrail, bit 1 right
	TArray<FVector2f> Downhill;   // per sample: how surely the ground falls away on the left (X) and right (Y), 0..1
	TArray<FSHRoutePlace> Places;
	TArray<FSHRouteBridge> Bridges;
	FString Title, Place, Attribution, Biome;
	double OriginLat = 0.0, OriginLon = 0.0;
	float StartD = 0.f, FinishD = 0.f;
	float WaterLevel = -1e9f;
	bool bLake = false;
	bool bCoast = true;
	bool bLoaded = false;

	UPROPERTY() TObjectPtr<UMaterialInterface> WaterMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> ConcreteMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> RockMat;
	UPROPERTY() TArray<TObjectPtr<UPrimitiveComponent>> Fixed;   // bridges, barriers, landmarks
};
