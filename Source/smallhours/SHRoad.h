// Small Hours prototype - the night road.
// One stage of the Long Night Trial: about 5 miles (8.2 km between the time controls) of two-lane mountain
// road, laid out from a list of bends. The mountain is always on the left and the valley drops away on the
// right. The stage runs through dense forest, along two cliffside ledges cut into rock (guardrail, sheer drop,
// ravines and spurs), and over a forested shelf with the lay-by rest stop. It also builds the terrain shape
// (the NightRoad Landscape is generated from it), the distant mountains, forest, reflector posts, the two time
// controls and the closed-road barriers at either end.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHTypes.h"
#include "SHRoad.generated.h"

class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UPointLightComponent;
class USpotLightComponent;
class UMaterialInterface;

UCLASS()
class SMALLHOURS_API ASHRoad : public AActor
{
	GENERATED_BODY()

public:
	ASHRoad();

	/** Generates everything. Called by the game mode right after spawning. */
	virtual void Build();

	/** Lays out the centreline and terrain lookups only, which is all TerrainHeight needs. Used by the editor map builder. */
	void BuildLayout();
	FVector2D GetTerrainMin() const { return TerrainMin; }
	FVector2D GetTerrainMax() const { return TerrainMax; }

	/** True when the level supplies a Landscape (the NightRoad map) instead of the runtime terrain mesh. */
	bool HasLandscape() const { return bHasLandscape; }

	/** Where is this world position relative to the road? Hint = last known sample index (or -1). */
	virtual FSHRoadQuery Query(const FVector& WorldLocation, int32 Hint = -1) const;

	/** World position/yaw of a point on the road at a given distance and lateral offset (cm). */
	virtual FVector LocationAt(float Distance, float Lateral) const;
	virtual float YawAt(float Distance) const;
	/** Signed curvature (1/m, + = bending right) at a road distance. */
	virtual float CurvatureAt(float Distance) const;
	/** A comfortable speed (km/h) for the bends over the next Lookahead cm. Used by the self-test autopilot. */
	float AdvisorySpeedKmh(float Distance, float Lookahead = 15000.f) const;

	virtual float GetRoadLength() const { return RoadLength; }
	virtual float GetStartDistance() const { return StartTC; }      // start time control line (cm)
	virtual float GetFinishDistance() const { return FinishTC; }    // finish time control line (cm)
	virtual float GetRestStopCenter() const { return RestCenter; }

	/** True for the endless Zen road: no time controls, lay-by or finish. */
	virtual bool IsEndless() const { return false; }

	/** Terrain height (cm) at a world position: the Landscape is generated from this. */
	virtual float TerrainHeight(float X, float Y) const;

	virtual void Tick(float DeltaSeconds) override;

	// Lane geometry (cm)
	/** Which side traffic keeps to: +1 = right (left-hand-drive car), -1 = left (right-hand drive: South Africa,
	 *  Australia). The lay-by, red reflectors and roadside furniture are on this side. The game mode sets it for
	 *  each world before the road and the car are made. */
	static float DriveSide;
	static constexpr float LaneWidth = 340.f;     // centre line to edge line
	static constexpr float AsphaltHalf = 360.f;
	static constexpr float RumbleOuter = 395.f;
	static constexpr float ShoulderOuter = 500.f;
	static constexpr float VergeOuter = 1400.f;
	static constexpr float GuardrailLat = 590.f;  // valley-side guardrail on the ledges
	static constexpr float SampleStep = 400.f;

	// The NightRoad Landscape (Scripts/sh_build_world.py reads these through USHWorldTools).
	static constexpr int32 LandscapeComponentsX = 17;
	static constexpr int32 LandscapeComponentsY = 6;
	static constexpr int32 LandscapeQuadsPerComponent = 255;
	static constexpr float LandscapeQuadSize = 200.f;     // cm
	static constexpr float LandscapeScaleZ = 350.f;       // heights ZOrigin +- 896 m
	static constexpr float LandscapeZOrigin = 40000.f;    // cm

private:
	// --- generation steps
	void BuildCenterline();
	void BuildTerrainLookups();
	void BuildBlendField();
	void BuildRoadMesh();
	void BuildTerrainMeshes();
	void BuildTrees();
	void BuildRocks();
	void BuildRoadFurniture();
	void BuildRestStop();
	void BuildTimeControl(float Distance, const TCHAR* BoardText);
	void BuildRoadClosed(float Distance, float Facing);

	// --- terrain
	/** Height (cm) of the ground beside sample I at a signed lateral offset (cm, + = right/valley), relative to the road. */
	float CrossProfile(int32 I, float Lateral, float X, float Y, bool bNoise) const;
	/** Roughness (cm) added to the ground away from the road: rolling forest floor, broken rock near the ledges. */
	float Roughness(float X, float Y, float Lateral, float Cliff) const;
	/** The road-shaped ground near the road: the nearest leg's cross-section and the lay-by apron. OutDist is the
	 *  distance to the nearest road (1e9 if none); OutReach is how far out the road shapes the ground there
	 *  (less than half the gap to any other leg, so the nearest leg is never ambiguous). */
	float NearHeight(float X, float Y, bool bNoise, float& OutDist, float& OutLateral, float& OutCliff, float& OutReach) const;
	/** Big landforms (cm): the mountain massif on the left, the basin floor and the far range on the right. */
	float FarHeight(float X, float Y) const;
	/** Nearest sample and signed lateral offset (cm) on the road leg around Index (search +-Radius samples). */
	void Refine(float X, float Y, int32 Index, int32 Radius, int32& OutIndex, float& OutLateral, float& OutAlong, float& OutDist) const;

	float RestStopWidthAt(float Distance) const;      // lay-by pad width (cm) at a road distance, 0 outside
	float ClampDistance(float D) const { return FMath::Clamp(D, 0.f, RoadLength); }
	float CliffAt(int32 I) const { return SampleCliff.IsValidIndex(I) ? SampleCliff[I] : 0.f; }
	bool NeedsGuardrail(int32 I) const;

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> RoadMesh;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> TerrainMesh;

	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> TrunksNear;   // with collision (hidden when real trees are used)
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> TreesConifer; // Procedural Vegetation Editor meshes
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> TreesBroadleaf;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Shrubs;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Plants;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> TrunksFar;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Crowns;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Boulders;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> BouldersSolid;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Posts;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> ReflectorsRed;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> ReflectorsWhite;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Chevrons;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> RailBeams;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> RailPosts;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Barriers;     // hidden collision: guardrails, rock walls, road-closed boards
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> ValleyLights;

	UPROPERTY() TArray<TObjectPtr<UPointLightComponent>> LanternLights;

	// Samples of the road centreline every Step cm, from the start barrier to the end barrier.
	TArray<FVector> SamplePos;
	TArray<FVector> SampleRight;
	TArray<FVector> SampleTangent;
	TArray<float> SampleCurvature;   // 1/m, signed
	TArray<float> SampleCliff;       // 0..1 weight of the cliffside ledge cross-section
	TArray<float> SampleShelf;       // 0..1 weight of the forested mountainside cross-section (rest is valley forest)
	TArray<float> SampleWallH;       // rock cut height on the left (m)
	TArray<float> SampleDropH;       // drop on the right (m)
	float RoadLength = 0.f;
	float Step = SampleStep;         // actual spacing (road length / segments)
	float StartTC = 0.f;
	float FinishTC = 0.f;
	FVector2D TerrainMin = FVector2D::ZeroVector;   // the Landscape rectangle
	FVector2D TerrainMax = FVector2D::ZeroVector;

	// Terrain lookups: for each 20 m cell over the Landscape, the nearest road sample and the nearest on
	// another leg (bends that fold back), so TerrainHeight only refines locally.
	static constexpr float CellSize = 2000.f;
	FVector2D CellOrigin = FVector2D::ZeroVector;
	int32 CellsX = 0, CellsY = 0;
	TArray<int32> CellNearest;
	TArray<int32> CellSecond;
	// Far field: signed distance (cm, + = basin side) and height of a smoothed centreline on a 100 m grid.
	static constexpr float FarCell = 10000.f;
	FVector2D FarOrigin = FVector2D::ZeroVector;
	int32 FarX = 0, FarY = 0;
	TArray<float> FarLat;
	TArray<float> FarZ;
	// Between the road-shaped ground and the far field: a smooth (harmonic) correction to the far field on an
	// 8 m grid, relaxed from the road-side heights out to zero 450 m away.
	static constexpr float BlendCell = 800.f;
	FVector2D BlendOrigin = FVector2D::ZeroVector;
	int32 BlendX = 0, BlendY = 0;
	TArray<float> BlendDelta;

	float RestCenter = 0.f;          // road distance of the lay-by centre
	static constexpr float RestHalfLength = 9000.f;
	static constexpr float RestMaxWidth = 1600.f;

	float LanternTime = 0.f;
	bool bHasLandscape = false;
};
