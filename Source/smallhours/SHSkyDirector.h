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

	/**
	 * Story mode: broad daylight with the sun where it really is. Azimuth clockwise from north, elevation
	 * above the horizon (degrees); GroundZ is the height of the land around the road (cm), so the haze
	 * and the cloud layer sit at the right altitude; Haze 0 clear .. 1 thick (sea haze on the coast).
	 */
	void SetDaylight(float AzimuthDeg, float ElevationDeg, float GroundZ, float Haze, bool bClouds);
	/**
	 * Story mode weather by day, after SetDaylight (each 0..1): cloud cover that greys the sky and takes away the
	 * sun's shadows; fog on the road; fog lying in the valleys, its top at ValleyTopZ (cm). Updates the exposure.
	 */
	void SetDayWeather(float Overcast, float Fog, float ValleyFog, float ValleyTopZ);
	bool IsDaylight() const { return bDayMode; }
	/** Day mode: the camera exposure (EV bias) that suits this sun: a high summer sun lights the ground about
	 *  twice as brightly as a late-afternoon one. */
	float GetDayExposure() const { return DayExposureEV; }

	/** Where the sun is (degrees) for a place, a day of the year and a time (hours, UTC): NOAA's approximation. */
	static void SolarPosition(double LatDeg, double LonDeg, int32 DayOfYear, double HoursUtc, float& OutAzimuth, float& OutElevation);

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
	bool bDayMode = false;
	float DayExposureEV = 2.3f;
	// Twilight: the sky's brightness (the atmosphere's own is far too dim for the eye's adaptation to reach),
	// the sky light, the haze's colour, and the exposure. Tuned by screenshots at Trollstigen.
	float TwilightSkyBoost = 1.f, TwilightSkyLight = 1.f, TwilightFog = 0.05f, TwilightEV = 4.6f;
	int32 DayCaptures = 0;
	float DayGroundZ = 0.f, DaySunI = 5.f, DaySunSin = 0.5f;
	void UpdateDay(float DeltaSeconds);
};
