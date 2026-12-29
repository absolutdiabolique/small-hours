// Small Hours prototype - a small builder for smooth runtime meshes (the car and its cockpit):
// rounded boxes, tori, discs and lofted profiles, gathered into one procedural mesh per material.
#pragma once

#include "CoreMinimal.h"

class UProceduralMeshComponent;
class UMaterialInterface;
class USceneComponent;
class AActor;

struct FSHMeshKit
{
	TArray<FVector> V;
	TArray<FVector> N;
	TArray<FVector2D> UV;
	TArray<int32> T;

	/** Everything added is placed in this frame first (the dial faces, the cluster). */
	FTransform Frame = FTransform::Identity;

	/** A box with rounded edges and corners: centre, half size, edge radius (clamped to the half size). */
	void RoundedBox(const FVector& Centre, const FVector& Half, float Radius, const FRotator& Rot = FRotator::ZeroRotator, int32 Seg = 3);
	/** A box from A to B (its long axis), with the given half width (Y) and half height (Z) across it. */
	void Beam(const FVector& A, const FVector& B, float HalfW, float HalfH, float Radius, const FVector& Up = FVector::UpVector, int32 Seg = 3);
	/** A ring tube around the local X axis: R to the tube's centre, r the tube radius. */
	void Torus(const FVector& Centre, const FRotator& Rot, float R, float r, int32 SegR = 40, int32 Segr = 10);
	/** A closed cylinder along the local X axis, centred, with slightly rounded rims. */
	void Cylinder(const FVector& Centre, const FRotator& Rot, float Radius, float Length, int32 Seg = 24);
	/**
	 * A closed profile (points in X,Z, in order around it) swept through Slices+1 sections. Section(T) places
	 * the profile for T in 0..1: the profile point (x, z) goes to Section(T).TransformPosition((x, 0, z)).
	 * Normals are smoothed across the whole surface; the two ends are capped flat.
	 */
	void Loft(const TArray<FVector2D>& Profile, int32 Slices, TFunctionRef<FTransform(float)> Section, bool bCaps = true);
	/** Straight extrusion of a profile across Y, from Y0 to Y1. */
	void Extrude(const TArray<FVector2D>& Profile, float Y0, float Y1);
	/** A flat slab through four corners (in order around it, roughly planar), Thickness deep, with sharp edges. */
	void Panel(const FVector& A, const FVector& B, const FVector& C, const FVector& D, float Thickness);

	bool IsEmpty() const { return T.Num() == 0; }
	/** Creates, attaches and registers the procedural mesh (no collision). */
	UProceduralMeshComponent* Make(AActor* Owner, USceneComponent* Parent, UMaterialInterface* Mat, bool bShadow = true) const;

private:
	int32 Add(const FVector& P, const FVector& Normal);
	/** Adds a triangle facing the way the vertex normals point. */
	void Tri(int32 A, int32 B, int32 C);
	void Quad(int32 A, int32 B, int32 C, int32 D) { Tri(A, B, C); Tri(A, C, D); }
};
