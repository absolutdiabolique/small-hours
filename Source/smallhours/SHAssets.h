// Small Hours prototype - access to the few engine assets the prototype builds everything from.
// The prototype ships no content of its own: every mesh is an engine basic shape and every
// material is a dynamic instance of an engine material.
#pragma once

#include "CoreMinimal.h"

class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UStaticMeshComponent;
class USceneComponent;
class AActor;

namespace SHAssets
{
	UStaticMesh* Cube();      // 100cm cube, centred
	UStaticMesh* Cylinder();  // 100cm diameter, 100cm tall, centred
	UStaticMesh* Cone();      // 100cm base diameter, 100cm tall, centred
	UStaticMesh* Sphere();    // 100cm diameter, centred
	UStaticMesh* SkySphere(); // engine sky dome mesh

	/** Lit, opaque material with a flat colour. */
	UMaterialInstanceDynamic* Lit(UObject* Outer, const FLinearColor& Color);
	/**
	 * The car's material (Scripts/sh_build_car_materials.py makes it): colour, roughness, metallic, specular
	 * and a fine grain, so vinyl, cloth, leather, chrome, paint and glass can differ. Lit if it is missing.
	 */
	UMaterialInstanceDynamic* Interior(UObject* Outer, const FLinearColor& Color, float Roughness, float Metallic = 0.f, float Specular = 0.5f, float Grain = 0.12f);
	/**
	 * Keep every texture a material uses at full resolution. Runtime procedural meshes give the texture streamer
	 * no size or UV data, so textures seen only on them otherwise stay at their blurry lowest mips.
	 */
	void KeepTexturesResident(UMaterialInterface* Material);
	/** Road surface material (Scripts/sh_build_world.py makes it: noisy asphalt), or Lit if it is missing. */
	UMaterialInstanceDynamic* Surface(UObject* Outer, const FLinearColor& Color);
	/** Rain: every road surface made by Surface() darkens and turns glossy (0 dry .. 1 soaked). */
	void SetRoadWetness(float Wetness);
	/** Opaque unlit emissive (M_SH_Lamp, 'Color'): small bright lamps that move without smearing. Falls back to Emissive. */
	UMaterialInstanceDynamic* Lamp(UObject* Outer, const FLinearColor& Color);
	/** Unlit emissive material (glows regardless of lighting). Texture (optional) multiplies the colour. */
	UMaterialInstanceDynamic* Emissive(UObject* Outer, const FLinearColor& Color, class UTexture* Texture = nullptr);
	/** The engine starry sky dome material. */
	UMaterialInstanceDynamic* SkyDome(UObject* Outer);
	/** A transient BGRA8 texture (linear, bilinear, no mips) from raw pixel data. */
	class UTexture2D* MakeTexture(int32 W, int32 H, const TArray<uint8>& BGRA, bool bWrap, const TCHAR* Name);
	/** Unlit material for text render components. */
	UMaterialInterface* UnlitText();

	/**
	 * Create, attach and register a static mesh component on an actor at runtime.
	 * Size is the final size in cm (the basic shapes are 100cm, so Size/100 is the scale).
	 */
	UStaticMeshComponent* AddShape(AActor* Owner, USceneComponent* Parent, UStaticMesh* Mesh, UMaterialInterface* Material,
		const FVector& Location, const FVector& SizeCm, const FRotator& Rotation = FRotator::ZeroRotator, bool bCollision = false);
}
