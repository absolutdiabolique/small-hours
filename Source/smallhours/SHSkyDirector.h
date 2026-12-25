// Small Hours prototype - night sky, moonlight, fog and dawn, all driven by the master clock.
// Fatigue darkens moonlight, sky light and stars (outline 6.6).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHSkyDirector.generated.h"

class UDirectionalLightComponent;
class USkyLightComponent;
class UExponentialHeightFogComponent;
class UStaticMeshComponent;
class UProceduralMeshComponent;
class UMaterialInstanceDynamic;
class UInstancedStaticMeshComponent;
class USkyAtmosphereComponent;
class UVolumetricCloudComponent;

UCLASS()
class SMALLHOURS_API ASHSkyDirector : public AActor
{
	GENERATED_BODY()

public:
	ASHSkyDirector();
	virtual void BeginPlay() override;

	/** Clock = master clock seconds since midnight; Darkness = fatigue darkness 0..1. */
	void UpdateSky(double Clock, float Darkness, float DeltaSeconds);
	/** 0..1 rain cloud: hides the stars and the moon, thickens the air. */
	void SetRain(float InRain) { Overcast = InRain; }
	/** 0..1 a fog bank: the air thickens to a wall your own lights shine back from. */
	void SetFog(float InFog) { Mist = InFog; }

private:
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UDirectionalLightComponent> Moon;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UDirectionalLightComponent> Sun;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USkyLightComponent> SkyLight;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UExponentialHeightFogComponent> Fog;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USkyAtmosphereComponent> Atmosphere;   // physically based sky, lit by sun and moon
	UPROPERTY(VisibleAnywhere) TObjectPtr<UVolumetricCloudComponent> Clouds;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> Dome;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> DomeMID;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> MoonDisc;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> MoonMID;
	UPROPERTY() TObjectPtr<class UTexture2D> StarTex;   // night sky: dark blue with stars, on the dome

	float LastCaptureDawn = -1.f;
	float LastAerialDawn = -1.f;
	float Overcast = 0.f;
	float LastFogOvercast = -1.f;
	float Mist = 0.f;
	float LastMist = -1.f;
	float LastSunStep = -1000.f;
	float CaptureDelay = 0.3f;
};
