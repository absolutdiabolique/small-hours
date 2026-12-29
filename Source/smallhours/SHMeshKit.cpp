// Small Hours prototype - smooth runtime meshes for the car.
#include "SHMeshKit.h"
#include "ProceduralMeshComponent.h"
#include "GameFramework/Actor.h"

int32 FSHMeshKit::Add(const FVector& P, const FVector& Normal)
{
	V.Add(Frame.TransformPosition(P));
	N.Add(Frame.TransformVectorNoScale(Normal).GetSafeNormal());
	UV.Add(FVector2D((P.X + P.Y) / 20.f, P.Z / 20.f));
	return V.Num() - 1;
}

void FSHMeshKit::Tri(int32 A, int32 B, int32 C)
{
	const FVector G = FVector::CrossProduct(V[B] - V[A], V[C] - V[A]);
	if (G.SizeSquared() < 1e-8f) return;   // degenerate (the poles of a rounded box)
	// Front faces wind so that this cross product points away from the normal.
	if (FVector::DotProduct(G, N[A] + N[B] + N[C]) < 0.f) { T.Add(A); T.Add(B); T.Add(C); }
	else { T.Add(A); T.Add(C); T.Add(B); }
}

void FSHMeshKit::RoundedBox(const FVector& Centre, const FVector& Half, float Radius, const FRotator& Rot, int32 Seg)
{
	const float R = FMath::Clamp(Radius, 0.01f, Half.GetMin() * 0.999f);
	const FVector In = Half - FVector(R);
	const FQuat Q = Rot.Quaternion();
	const int32 S = FMath::Max(1, Seg);

	// A sphere split into eight corner patches; each patch is pushed out to its corner of the inner box.
	// The seams between patches are doubled, so the quads across them are the box's flat faces.
	struct FRing { float Theta; float SZ; };
	struct FCol { float Phi; float SX, SY; };
	TArray<FRing> Rings;
	TArray<FCol> Cols;
	for (int32 K = 0; K <= S; ++K) Rings.Add({HALF_PI * K / S, 1.f});
	for (int32 K = 0; K <= S; ++K) Rings.Add({HALF_PI + HALF_PI * K / S, -1.f});
	const float SignX[4] = {1.f, -1.f, -1.f, 1.f}, SignY[4] = {1.f, 1.f, -1.f, -1.f};
	for (int32 Qd = 0; Qd < 4; ++Qd)
		for (int32 K = 0; K <= S; ++K) Cols.Add({HALF_PI * Qd + HALF_PI * K / S, SignX[Qd], SignY[Qd]});

	const int32 Base = V.Num();
	for (const FRing& Rg : Rings)
	{
		for (const FCol& Cl : Cols)
		{
			const FVector Nrm(FMath::Sin(Rg.Theta) * FMath::Cos(Cl.Phi), FMath::Sin(Rg.Theta) * FMath::Sin(Cl.Phi), FMath::Cos(Rg.Theta));
			const FVector P = FVector(Cl.SX * In.X, Cl.SY * In.Y, Rg.SZ * In.Z) + Nrm * R;
			Add(Centre + Q.RotateVector(P), Q.RotateVector(Nrm));
		}
	}
	const int32 NC = Cols.Num();
	for (int32 I = 0; I + 1 < Rings.Num(); ++I)
	{
		for (int32 J = 0; J < NC; ++J)
		{
			const int32 J1 = (J + 1) % NC;
			Quad(Base + I * NC + J, Base + I * NC + J1, Base + (I + 1) * NC + J1, Base + (I + 1) * NC + J);
		}
	}
	// Top and bottom faces between the four corner patches.
	for (float SZ : {1.f, -1.f})
	{
		int32 C[4];
		for (int32 Qd = 0; Qd < 4; ++Qd)
		{
			const FVector P(SignX[Qd] * In.X, SignY[Qd] * In.Y, SZ * Half.Z);
			C[Qd] = Add(Centre + Q.RotateVector(P), Q.RotateVector(FVector(0, 0, SZ)));
		}
		Quad(C[0], C[1], C[2], C[3]);
	}
}

void FSHMeshKit::Beam(const FVector& A, const FVector& B, float HalfW, float HalfH, float Radius, const FVector& Up, int32 Seg)
{
	const FVector D = B - A;
	const FRotator Rot = FRotationMatrix::MakeFromXZ(D, Up).Rotator();
	RoundedBox((A + B) * 0.5f, FVector(D.Size() * 0.5f, HalfW, HalfH), Radius, Rot, Seg);
}

void FSHMeshKit::Torus(const FVector& Centre, const FRotator& Rot, float R, float r, int32 SegR, int32 Segr)
{
	const FQuat Q = Rot.Quaternion();
	const int32 Base = V.Num();
	for (int32 I = 0; I < SegR; ++I)
	{
		const float U = 2.f * PI * I / SegR;
		const FVector Radial(0.f, FMath::Cos(U), FMath::Sin(U));
		for (int32 J = 0; J < Segr; ++J)
		{
			const float W = 2.f * PI * J / Segr;
			const FVector Nrm = Radial * FMath::Cos(W) + FVector(1, 0, 0) * FMath::Sin(W);
			Add(Centre + Q.RotateVector(Radial * R + Nrm * r), Q.RotateVector(Nrm));
		}
	}
	for (int32 I = 0; I < SegR; ++I)
	{
		for (int32 J = 0; J < Segr; ++J)
		{
			const int32 I1 = (I + 1) % SegR, J1 = (J + 1) % Segr;
			Quad(Base + I * Segr + J, Base + I1 * Segr + J, Base + I1 * Segr + J1, Base + I * Segr + J1);
		}
	}
}

void FSHMeshKit::Cylinder(const FVector& Centre, const FRotator& Rot, float Radius, float Length, int32 Seg)
{
	const FQuat Q = Rot.Quaternion();
	const float HL = Length * 0.5f;
	const int32 Side = V.Num();
	for (int32 I = 0; I < Seg; ++I)
	{
		const float A = 2.f * PI * I / Seg;
		const FVector Radial(0.f, FMath::Cos(A), FMath::Sin(A));
		Add(Centre + Q.RotateVector(Radial * Radius + FVector(-HL, 0, 0)), Q.RotateVector(Radial));
		Add(Centre + Q.RotateVector(Radial * Radius + FVector(HL, 0, 0)), Q.RotateVector(Radial));
	}
	for (int32 I = 0; I < Seg; ++I)
	{
		const int32 I1 = (I + 1) % Seg;
		Quad(Side + I * 2, Side + I1 * 2, Side + I1 * 2 + 1, Side + I * 2 + 1);
	}
	for (float SX : {-1.f, 1.f})
	{
		const int32 Mid = Add(Centre + Q.RotateVector(FVector(SX * HL, 0, 0)), Q.RotateVector(FVector(SX, 0, 0)));
		const int32 Ring = V.Num();
		for (int32 I = 0; I < Seg; ++I)
		{
			const float A = 2.f * PI * I / Seg;
			Add(Centre + Q.RotateVector(FVector(SX * HL, Radius * FMath::Cos(A), Radius * FMath::Sin(A))), Q.RotateVector(FVector(SX, 0, 0)));
		}
		for (int32 I = 0; I < Seg; ++I) Tri(Mid, Ring + I, Ring + (I + 1) % Seg);
	}
}

void FSHMeshKit::Loft(const TArray<FVector2D>& Profile, int32 Slices, TFunctionRef<FTransform(float)> Section, bool bCaps)
{
	const int32 M = Profile.Num();
	const int32 S = FMath::Max(1, Slices);
	if (M < 3) return;
	// Which way is out: the profile's winding in X,Z.
	float Area = 0.f;
	for (int32 I = 0; I < M; ++I)
	{
		const FVector2D& A = Profile[I];
		const FVector2D& B = Profile[(I + 1) % M];
		Area += A.X * B.Y - B.X * A.Y;
	}
	const float Wind = Area >= 0.f ? 1.f : -1.f;

	TArray<FTransform> Xf;
	TArray<FVector> Pos;
	for (int32 Sl = 0; Sl <= S; ++Sl)
	{
		Xf.Add(Section(float(Sl) / S));
		for (const FVector2D& P : Profile) Pos.Add(Xf.Last().TransformPosition(FVector(P.X, 0.f, P.Y)));
	}
	TArray<FVector> Nrm;
	Nrm.Init(FVector::ZeroVector, Pos.Num());
	for (int32 Sl = 0; Sl < S; ++Sl)
	{
		for (int32 I = 0; I < M; ++I)
		{
			const int32 I1 = (I + 1) % M;
			const int32 A = Sl * M + I, B = Sl * M + I1, C = (Sl + 1) * M + I1, D = (Sl + 1) * M + I;
			FVector Face = FVector::CrossProduct(Pos[B] - Pos[A], Pos[D] - Pos[A]);
			const FVector2D E = Profile[I1] - Profile[I];
			const FVector Ref = Xf[Sl].TransformVectorNoScale(FVector(E.Y, 0.f, -E.X) * Wind);
			if (FVector::DotProduct(Face, Ref) < 0.f) Face = -Face;
			for (int32 K : {A, B, C, D}) Nrm[K] += Face;
		}
	}
	const int32 Base = V.Num();
	for (int32 K = 0; K < Pos.Num(); ++K)
	{
		// Frame is applied in Add, so hand it positions as they are.
		V.Add(Frame.TransformPosition(Pos[K]));
		N.Add(Frame.TransformVectorNoScale(Nrm[K].GetSafeNormal()).GetSafeNormal());
		UV.Add(FVector2D(float(K % M) / M, float(K / M) / S));
	}
	for (int32 Sl = 0; Sl < S; ++Sl)
		for (int32 I = 0; I < M; ++I)
		{
			const int32 I1 = (I + 1) % M;
			Quad(Base + Sl * M + I, Base + Sl * M + I1, Base + (Sl + 1) * M + I1, Base + (Sl + 1) * M + I);
		}
	if (!bCaps) return;
	for (int32 End = 0; End < 2; ++End)
	{
		const int32 Sl = End == 0 ? 0 : S;
		FVector C = FVector::ZeroVector, Other = FVector::ZeroVector;
		for (int32 I = 0; I < M; ++I) { C += Pos[Sl * M + I]; Other += Pos[(End == 0 ? 1 : S - 1) * M + I]; }
		C /= M; Other /= M;
		const FVector Out = (C - Other).GetSafeNormal();
		const int32 Mid = Add(C, Out);
		const int32 Ring = V.Num();
		for (int32 I = 0; I < M; ++I) Add(Pos[Sl * M + I], Out);
		for (int32 I = 0; I < M; ++I) Tri(Mid, Ring + I, Ring + (I + 1) % M);
	}
}

void FSHMeshKit::Extrude(const TArray<FVector2D>& Profile, float Y0, float Y1)
{
	Loft(Profile, 1, [Y0, Y1](float T) { return FTransform(FVector(0.f, FMath::Lerp(Y0, Y1, T), 0.f)); });
}

void FSHMeshKit::Panel(const FVector& A, const FVector& B, const FVector& C, const FVector& D, float Thickness)
{
	const FVector Off = -FVector::CrossProduct(B - A, D - A).GetSafeNormal() * Thickness;
	const FVector P[8] = {A, B, C, D, A + Off, B + Off, C + Off, D + Off};
	FVector Mid = FVector::ZeroVector;
	for (const FVector& Q : P) Mid += Q / 8.f;
	auto Face = [this, &P, &Mid](int32 I0, int32 I1, int32 I2, int32 I3)
	{
		FVector Nf = FVector::CrossProduct(P[I1] - P[I0], P[I3] - P[I0]).GetSafeNormal();
		if (FVector::DotProduct(Nf, (P[I0] + P[I1] + P[I2] + P[I3]) * 0.25f - Mid) < 0.f) Nf = -Nf;
		Quad(Add(P[I0], Nf), Add(P[I1], Nf), Add(P[I2], Nf), Add(P[I3], Nf));
	};
	Face(0, 1, 2, 3); Face(4, 5, 6, 7); Face(0, 1, 5, 4); Face(1, 2, 6, 5); Face(2, 3, 7, 6); Face(3, 0, 4, 7);
}

UProceduralMeshComponent* FSHMeshKit::Make(AActor* Owner, USceneComponent* Parent, UMaterialInterface* Mat, bool bShadow) const
{
	if (IsEmpty()) return nullptr;
	UProceduralMeshComponent* C = NewObject<UProceduralMeshComponent>(Owner);
	C->SetupAttachment(Parent);
	C->CreateMeshSection_LinearColor(0, V, T, N, UV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
	if (Mat) C->SetMaterial(0, Mat);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCastShadow(bShadow);
	C->RegisterComponent();
	Owner->AddInstanceComponent(C);
	return C;
}
