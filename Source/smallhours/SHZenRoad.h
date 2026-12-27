// Small Hours prototype - Zen mode: an endless, procedurally generated mountain road.
//
// The road is generated bend by bend a few kilometres ahead of the car and forgotten far behind it.
// It uses the stage's vocabulary: winding forest bends, the ledges' ravine-and-spur hairpin sequences,
// easy sweepers on the wooded mountainside. Overall it heads east along a slowly wandering band with
// the mountain always on the left (north) and the valley on the right, and it never comes back on
// itself (every new bend is checked against the road already laid).
//
// The world around it streams in as the car moves:
//  - terrain tiles in a quadtree, 4 m cells near the car down to 64 m cells kilometres away, shaped
//    by the same road cross-sections as the stage (rock cuts, drops, ditches) blended into big
//    landforms: the mountain massif on the left, the valley floor and a far range on the right;
//  - per 256 m of road: the road surface, trees along it, undergrowth, boulders, posts and
//    reflectors, chevron boards and guardrails;
//  - forest cells covering the slopes away from the road.
#pragma once

#include "CoreMinimal.h"
#include "SHRoad.h"
#include "SHRoadMath.h"
#include "SHZenRoad.generated.h"

class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UPrimitiveComponent;

UCLASS()
class SMALLHOURS_API ASHZenRoad : public ASHRoad
{
	GENERATED_BODY()

public:
	ASHZenRoad();

	virtual void Build() override;
	virtual void Tick(float DeltaSeconds) override;

	virtual FSHRoadQuery Query(const FVector& WorldLocation, int32 Hint = -1) const override;
	virtual FVector LocationAt(float Distance, float Lateral) const override;
	virtual float YawAt(float Distance) const override;
	virtual float CurvatureAt(float Distance) const override;
	virtual float GetRoadLength() const override { return float(Base + Samples.Num() - 1) * ZenStep; }
	virtual float GetStartDistance() const override { return 0.f; }
	virtual float GetFinishDistance() const override { return 1e15f; }
	virtual float GetRestStopCenter() const override { return -1e15f; }
	virtual bool IsEndless() const override { return true; }
	virtual float TerrainHeight(float X, float Y) const override;

	/** Streaming statistics for the self-test log. */
	FString GetStats() const;

	static constexpr float ZenStep = 400.f;   // cm between road samples

	struct FSample
	{
		FVector P = FVector::ZeroVector;   // cm; Z is the road surface
		FVector2D T = FVector2D(1, 0);     // unit tangent
		float K = 0.f;                     // curvature, 1/m, + = bending right
		float Cliff = 0.f, Shelf = 0.f;    // cross-section weights (the rest is forest)
		float WallH = 16.f, DropH = 40.f;  // ledge rock cut and drop (m)
		float ExtL = 15000.f, ExtR = 15000.f;   // how far the road shapes the ground on each side (cm)
		float ZRaw = 0.f;
		FVector2D R() const { return FVector2D(-T.Y, T.X); }
	};

	/** Road samples near a rectangle, bucketed for fast nearest-sample lookups. */
	struct FNearGrid
	{
		FVector2D Origin = FVector2D::ZeroVector;
		float Cell = 3200.f;
		int32 NX = 0, NY = 0;
		TArray<TArray<int32>> Cells;   // global sample indices
	};

	struct FChunk
	{
		TArray<TObjectPtr<UPrimitiveComponent>> Parts;
	};

protected:
	// --- hooks for roads that are not generated (ASHRouteRoad): the defaults are the Zen road's
	/** Lay more road ahead of the car, finalize it and forget it far behind. */
	virtual void GrowRoad();
	/** Ground height (cm). */
	virtual float GroundZ(const FNearGrid& G, double X, double Y) const;
	/** Could the road pass within reach of this rectangle (so tiles there must wait for it)? */
	virtual bool TileNeedsRoad(const FBox2D& Rect) const;
	/** How far the road has been generated along X (cm): tiles and forest beyond it wait. */
	virtual double FrontX() const;
	/** Trees, undergrowth and rocks along samples G0..G1. */
	virtual void DressChunk(int32 G0, int32 G1, FChunk& Out, FRandomStream& R, const FNearGrid& NG);
	/** Trees in a forest cell away from the road. */
	virtual void BuildForest(const FIntPoint& Cell);
	/** Guardrail on this side (+1 right, -1 left) at sample G? */
	virtual bool RailAt(int32 G, int32 Side) const;
	/** A bridge deck at sample G (no verges, posts or ground-shaped shoulders). */
	virtual bool IsBridge(int32 G) const { return false; }
	/** Sample G is inside a tunnel (no posts, chevrons or guardrails). */
	virtual bool IsTunnel(int32 G) const { return false; }
	/** Does any terrain tile need holes (tunnel mouths)? */
	virtual bool HasTerrainHoles() const { return false; }
	/** Leave out the terrain cell centred on X, Y (a tunnel mouth: its portal stands there instead). */
	virtual bool TerrainHole(const FNearGrid& G, double X, double Y, double Cell) const { return false; }
	/** Height of the verge strips beside the road relative to the centreline (cm). */
	virtual float VergeZ(int32 G, float Lat) const;
	/** Vertex colours of a terrain tile (the Zen ground material ignores them). */
	virtual void ColorTile(const FIntVector& Key, SHRoadMath::FMeshBuffers& B) {}
	/** Anything else a terrain tile carries (water). Z is the (N+2)^2 height grid with a ring outside. */
	virtual void TileExtras(const FIntVector& Key, const FBox2D& Rect, double Cell, int32 N, const TArray<float>& Z, UProceduralMeshComponent* Mesh) {}

	/** Materials and meshes shared by every streamed piece. */
	void LoadAssets();
	/** How far the road shapes the ground on either side of sample G (never past the halfway line to another leg). */
	void ComputeExtents(int32 G);

	bool bWhiteReflectors = false;    // US roads: white delineators on both sides
	bool bStoneWalls = false;         // masonry guard walls instead of steel guardrail (Going-to-the-Sun, Trollstigen)
	float ChevronCurvature = 1.f / 190.f;   // chevron boards on bends tighter than this (1/m)
	int32 NumTileLevels = 5;          // 256 m tiles (4 m cells) ... 4096 m (64 m cells)
	double TileRangeCm = 1200000.0;   // terrain out to 12 km

	// --- centreline
	struct FSeg { float Len; float K0; float K1; };
	struct FGen { double X = 0.0, Y = 0.0, Psi = 0.0; int32 Sub = 0; float LastSign = 1.f; };
	void GenerateElement();
	bool Simulate(const FGen& In, const TArray<FSeg>& Segs, FGen& Out, TArray<FSample>& OutSamples, bool bCheck) const;
	void AddSample(const FSample& S);
	void FinalizeSamples();
	void TrimBehind();

	const FSample& At(int32 G) const { return Samples[FMath::Clamp(G - Base, 0, Samples.Num() - 1)]; }
	bool Has(int32 G) const { return G >= Base && G < Base + Samples.Num(); }
	FIntPoint HashCell(double X, double Y) const { return FIntPoint(FMath::FloorToInt(X / HashSize), FMath::FloorToInt(Y / HashSize)); }

	// --- terrain
	void MakeNearGrid(const FBox2D& Rect, float Margin, FNearGrid& Out) const;
	/** Nearest finalized road point: global sample, signed lateral (cm), perpendicular distance, road Z. */
	bool Nearest(const FNearGrid& G, double X, double Y, int32& OutIdx, float& OutLat, float& OutDist, float& OutRoadZ) const;
	/** The road's average offset from the middle of the band around this X (m): the mountainside is laid
	 *  out relative to where the road actually runs, so the road keeps to a contour. */
	float LatOffsetAt(double Xm) const;
	/** The big landforms (cm) at a world position. */
	float FarAt(double Xc, double Yc) const;

	// --- streaming
	struct FTile
	{
		TObjectPtr<UProceduralMeshComponent> Mesh;
		bool bRoadComplete = true;
	};
	void UpdateStreaming(double BudgetSeconds, bool bUnlimited);
	void BuildChunk(int32 C);
	void BuildTile(const FIntVector& Key, FTile& Tile);
	FBox2D TileRect(const FIntVector& Key) const;
	void DestroyParts(TArray<TObjectPtr<UPrimitiveComponent>>& Parts);
	UInstancedStaticMeshComponent* NewISM(UStaticMesh* Mesh, UMaterialInterface* Mat, bool bCollide, bool bShadow, TArray<TObjectPtr<UPrimitiveComponent>>& Parts);
	/** Trees: wind off beyond 40 m, rigid shadow caching, and gone beyond TreeCullCm (0 keeps them all). */
	void SetupTreeISM(UInstancedStaticMeshComponent* C) const;
	/** How far trees are drawn (cm; 0: as far as the forest goes). -shtreecull=<metres> overrides it. */
	float TreeCullCm = 0.f;
public:
	/** Graphics settings: share of the trees planted, and how far away they still draw (0: all the way). */
	static float GTreeDensity;
	static float GTreeCullCm;
protected:
	/** The share of roadside tree spots (first 40 m) that get a tree. -shneartrees=<0..1> overrides it.
	 *  Close-up foliage is the GPU's biggest cost (Nanite draws every layer of leaf cards), so the roadside is
	 *  kept about as open as a real forest edge. */
	float NearTreeKeep = 0.45f;
	bool bNearTreeOverride = false;

	TArray<FSample> Samples;
	int32 Base = 0;            // global index of Samples[0]
	int32 Finalized = 0;       // global index: samples below this have their final height and ground extents
	FGen Gen;
	FRandomStream Rng;
	int32 Elements = 0;
	TMap<FIntPoint, TArray<int32>> Hash;
	TMap<int32, FVector2D> LatBins;   // per 100 m of X: sum of band lateral of road samples, count
	static constexpr float HashSize = 6400.f;

	FVector Focus = FVector::ZeroVector;
	int32 FocusIndex = 0;
	double NextStreamCheck = 0.0;

	TMap<int32, FChunk> Chunks;
	TMap<FIntPoint, FChunk> Forest;
	TMap<FIntVector, FTile> Tiles;
	TSet<FIntVector> WantTiles;

	// Assets, loaded once.
	UPROPERTY() TObjectPtr<UMaterialInterface> GroundMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> AsphaltMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> MarksMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> CentreMat;   // centre line (null: as the edge lines)
	UPROPERTY() TObjectPtr<UMaterialInterface> VergeMat;    // verge strips (null: the ground material)
	UPROPERTY() TObjectPtr<UMaterialInterface> ShoulderMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> PostMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> RedMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> WhiteMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> ChevronMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> RailMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> RailPostMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> WallMat;     // stone guard walls
	UPROPERTY() TObjectPtr<UMaterialInterface> HiddenMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> TrunkMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> CrownMat;
	UPROPERTY() TObjectPtr<UStaticMesh> ConiferMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> BroadleafMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> ShrubMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> PlantMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> BoulderMesh;

	// Stats
	int32 TilesBuilt = 0, ChunksBuilt = 0;
	double TileMs = 0.0, ChunkMs = 0.0, MaxFrameMs = 0.0;
};
