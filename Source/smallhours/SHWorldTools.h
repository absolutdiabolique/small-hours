// Small Hours prototype - helpers the editor build script (Scripts/sh_build_world.py) calls to make the
// NightRoad map: the Landscape heightmap comes from the same road layout the game builds at runtime.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "SHWorldTools.generated.h"

/** Where and how big to create the NightRoad Landscape (see ASHRoad's Landscape constants). */
USTRUCT(BlueprintType)
struct FSHLandscapeLayout
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") FVector Location = FVector::ZeroVector;   // centre, at the height origin
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") int32 ComponentsX = 0;
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") int32 ComponentsY = 0;
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") int32 QuadsPerComponent = 0;
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") float QuadSize = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") float ScaleZ = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "SmallHours") bool bOk = false;
};

UCLASS()
class SMALLHOURS_API USHWorldTools : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Writes the 16-bit .r16 heightmap of the terrain around the road, as a Landscape stores it
	 * (32768 + (height - origin) * 128 / ScaleZ), and returns where and how big to create the Landscape.
	 */
	UFUNCTION(BlueprintCallable, Category = "SmallHours", meta = (WorldContext = "WorldContext"))
	static FSHLandscapeLayout WriteTerrainHeightmap(UObject* WorldContext, const FString& FilePath);

	/**
	 * Reads or writes a property by a dotted path of C++ property names (e.g. "HormoneBasedSettings.DistributionSettings.InstanceSpacing"),
	 * as text. Reaches properties scripts cannot see, such as the Procedural Vegetation nodes' settings structs.
	 */
	UFUNCTION(BlueprintCallable, Category = "SmallHours")
	static FString GetPropertyByPath(UObject* Object, const FString& Path);
	UFUNCTION(BlueprintCallable, Category = "SmallHours")
	static bool SetPropertyByPath(UObject* Object, const FString& Path, const FString& Value);
};
