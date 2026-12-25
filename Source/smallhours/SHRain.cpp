#include "SHRain.h"

#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/Texture2D.h"
#include "SHAssets.h"
#include "SHMeshKit.h"

namespace
{
	const FVector GlassFoot(96.f, 0.f, 88.f);
	const FVector GlassUp = FVector(-60.f, 0.f, 52.f).GetSafeNormal();    // up the slope of the glass
	const FVector GlassOut = FVector(52.f, 0.f, 60.f).GetSafeNormal();    // its outward normal
	constexpr float GlassHalfW = 73.f;
	constexpr float GlassLen = 79.4f;
	constexpr int32 TexW = 1024, TexH = 512;          // ~1.4 mm a texel: one texel to about a pixel
	constexpr int32 MaxDrops = 3500;
	constexpr int32 NumStreaks = 900;

	// Tandem wipers for a left-hand drive car: they park along the foot of the screen pointing to the
	// passenger's side and sweep up towards the driver's pillar. Pivots in glass coordinates (y, s).
	const FVector2D Pivots[2] = {FVector2D(-46.f, 3.5f), FVector2D(14.f, 3.5f)};
	const float ParkDeg[2] = {2.f, 3.f};
	const float SweepDeg[2] = {96.f, 90.f};
	constexpr float BladeIn = 7.f, BladeOut = 53.f;

	// The rain in the air: a box ahead of the car, car space (cm).
	constexpr float BoxNear = 110.f, BoxFar = 2400.f, BoxHalfW = 700.f, BoxTop = 650.f;

	float Smooth(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / (B - A), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}
}

USHRain::USHRain()
{
	PrimaryComponentTick.bCanEverTick = false;
}

FVector USHRain::GlassPoint(float Y, float S, float Out)
{
	return GlassFoot + FVector(0.f, Y, 0.f) + GlassUp * S + GlassOut * Out;
}

void USHRain::Build(USceneComponent* Chassis, UMaterialInterface* WiperMaterial, const FVector& EyeLocal)
{
	AActor* Owner = GetOwner();
	if (!Owner || !Chassis || DropMesh) return;
	Eye = EyeLocal;
	Rng.Initialize(9091);

	// --- wipers: a pivot on the scuttle, an arm and a blade lying on the glass
	const FRotator GlassFrame = FRotationMatrix::MakeFromXY(FVector(0.f, 1.f, 0.f), GlassUp).Rotator();
	for (int32 K = 0; K < 2; ++K)
	{
		USceneComponent* Pivot = NewObject<USceneComponent>(Owner);
		Pivot->SetupAttachment(Chassis);
		Pivot->SetRelativeLocationAndRotation(GlassPoint(Pivots[K].X, Pivots[K].Y, 0.f), GlassFrame);
		Pivot->RegisterComponent();
		Owner->AddInstanceComponent(Pivot);

		USceneComponent* Arm = NewObject<USceneComponent>(Owner);
		Arm->SetupAttachment(Pivot);
		Arm->SetRelativeRotation(FRotator(0.f, ParkDeg[K], 0.f));
		Arm->RegisterComponent();
		Owner->AddInstanceComponent(Arm);
		PrevAngle[K] = ParkDeg[K];

		FSHMeshKit Kit;
		Kit.Cylinder(FVector(0.f, 0.f, 1.f), FRotator(90.f, 0.f, 0.f), 1.5f, 2.f, 16);
		Kit.Beam(FVector(0.5f, 0.f, 1.8f), FVector(BladeOut - 5.f, 0.f, 1.1f), 0.65f, 0.3f, 0.25f, FVector(0, 0, 1));
		Kit.Beam(FVector(BladeOut - 6.f, 0.f, 1.1f), FVector(BladeOut - 4.f, 0.f, 0.7f), 0.5f, 0.3f, 0.2f, FVector(0, 0, 1));
		Kit.Beam(FVector(BladeIn, 0.f, 0.6f), FVector(BladeOut, 0.f, 0.6f), 0.4f, 0.3f, 0.2f, FVector(0, 0, 1));
		Kit.Beam(FVector(BladeIn, 0.f, 0.15f), FVector(BladeOut, 0.f, 0.15f), 0.14f, 0.15f, 0.1f, FVector(0, 0, 1));
		Kit.Make(Owner, Arm, WiperMaterial, true);
		WiperArms.Add(Arm);
	}

	// --- the drops: a texture drawn on the CPU over a quad lying on the glass. Additive: the drops
	// catch light, they never darken the view.
	{
		TArray<uint8> Zero;
		Zero.SetNumZeroed(TexW * TexH * 4);
		DropTex = SHAssets::MakeTexture(TexW, TexH, Zero, false, TEXT("SHWindscreenDrops"));
		DropMID = SHAssets::Emissive(Owner, FLinearColor::Black, DropTex);
		DropMesh = NewObject<UProceduralMeshComponent>(Owner);
		DropMesh->SetupAttachment(Chassis);
		const float Lift = 0.12f;
		const TArray<FVector> V = {GlassPoint(-GlassHalfW, 0.f, Lift), GlassPoint(GlassHalfW, 0.f, Lift), GlassPoint(GlassHalfW, GlassLen, Lift), GlassPoint(-GlassHalfW, GlassLen, Lift)};
		const TArray<FVector2D> UV = {FVector2D(0.f, 0.f), FVector2D(1.f, 0.f), FVector2D(1.f, 1.f), FVector2D(0.f, 1.f)};
		const TArray<int32> T = {0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2};
		DropMesh->CreateMeshSection_LinearColor(0, V, T, TArray<FVector>(), UV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
		DropMesh->SetMaterial(0, DropMID);
		DropMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		DropMesh->SetCastShadow(false);
		DropMesh->RegisterComponent();
		Owner->AddInstanceComponent(DropMesh);
		DropMesh->SetVisibility(false);
	}

	// --- the rain in the air: thin quads streaked along their motion, brightness through the U of a
	// grey ramp (so one additive material can light each streak differently).
	{
		TArray<uint8> Ramp;
		Ramp.SetNumUninitialized(64 * 2 * 4);
		for (int32 Y = 0; Y < 2; ++Y)
		{
			for (int32 X = 0; X < 64; ++X)
			{
				uint8* P = Ramp.GetData() + (Y * 64 + X) * 4;
				P[0] = P[1] = P[2] = uint8(X * 255 / 63);
				P[3] = 255;
			}
		}
		UTexture2D* RampTex = SHAssets::MakeTexture(64, 2, Ramp, false, TEXT("SHRainRamp"));
		StreakMID = SHAssets::Emissive(Owner, FLinearColor(0.7f, 0.72f, 0.78f), RampTex);

		StreakPos.SetNum(NumStreaks);
		StreakFall.SetNum(NumStreaks);
		for (int32 I = 0; I < NumStreaks; ++I)
		{
			StreakPos[I] = FVector(Rng.FRandRange(BoxNear, BoxFar), Rng.FRandRange(-BoxHalfW, BoxHalfW), Rng.FRandRange(0.f, BoxTop));
			StreakFall[I] = Rng.FRandRange(700.f, 1000.f);
		}
		StreakVerts.SetNumZeroed(NumStreaks * 4);
		StreakUV.SetNumZeroed(NumStreaks * 4);
		TArray<int32> T;
		T.Reserve(NumStreaks * 12);
		for (int32 I = 0; I < NumStreaks; ++I)
		{
			const int32 B = I * 4;
			T.Append({B, B + 1, B + 2, B, B + 2, B + 3, B, B + 2, B + 1, B, B + 3, B + 2});
		}
		StreakMesh = NewObject<UProceduralMeshComponent>(Owner);
		StreakMesh->SetupAttachment(Chassis);
		StreakMesh->CreateMeshSection_LinearColor(0, StreakVerts, T, TArray<FVector>(), StreakUV, TArray<FLinearColor>(), TArray<FProcMeshTangent>(), false);
		StreakMesh->SetMaterial(0, StreakMID);
		StreakMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		StreakMesh->SetCastShadow(false);
		StreakMesh->RegisterComponent();
		Owner->AddInstanceComponent(StreakMesh);
		StreakMesh->SetVisibility(false);
	}
}

void USHRain::CycleWiperMode()
{
	Mode = ESHWiperMode((uint8(Mode) + 1) % 5);
}

const TCHAR* USHRain::GetWiperModeName() const
{
	switch (Mode)
	{
	case ESHWiperMode::Auto: return TEXT("auto");
	case ESHWiperMode::Off: return TEXT("off");
	case ESHWiperMode::Intermittent: return TEXT("intermittent");
	case ESHWiperMode::Normal: return TEXT("normal");
	default: return TEXT("fast");
	}
}

void USHRain::ClearGlass()
{
	Drops.Reset();
}

void USHRain::Prefill(float Rain)
{
	Drops.Reset();
	if (Rain < 0.02f) return;
	FFrame F;
	F.Rain = Rain;
	F.Dt = 1.6f * FMath::Clamp(Rain * 2.f, 0.3f, 1.f);
	UpdateDrops(F);
}

void USHRain::Update(const FFrame& F)
{
	if (!DropMesh) return;
	UpdateWipers(F);
	UpdateDrops(F);
	UpdateStreaks(F);
	UploadDrops();
	DropMesh->SetVisibility(Drops.Num() > 0);
	if (DropMID)
	{
		DropMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.f, 0.93f, 0.82f) * 0.2f * F.GlassLight);
	}
}

void USHRain::UpdateWipers(const FFrame& F)
{
	int32 Speed = 0;     // 0 parked, 1 intermittent, 2 normal, 3 fast
	float Pause = 0.f;
	switch (Mode)
	{
	case ESHWiperMode::Auto:
		if (F.Rain >= 0.7f) Speed = 3;
		else if (F.Rain >= 0.3f) Speed = 2;
		else if (F.Rain >= 0.03f) { Speed = 1; Pause = FMath::Lerp(7.f, 1.5f, F.Rain / 0.3f); }
		break;
	case ESHWiperMode::Intermittent: Speed = 1; Pause = 4.f; break;
	case ESHWiperMode::Normal: Speed = 2; break;
	case ESHWiperMode::Fast: Speed = 3; break;
	default: break;
	}
	if (!F.bPowered) Speed = 0;
	const float Period = Speed >= 3 ? 0.95f : 1.4f;
	if (bWiping)
	{
		WipePhase += F.Dt / Period;
		if (WipePhase >= 1.f)
		{
			WipePhase = 0.f;
			bWiping = false;
			PauseTimer = Speed == 1 ? Pause : 0.f;
		}
	}
	if (!bWiping)
	{
		if (Speed > 0)
		{
			PauseTimer -= F.Dt;
			if (PauseTimer <= 0.f) bWiping = true;
		}
		else
		{
			PauseTimer = 0.f;
		}
	}
	WiperPos = 0.5f * (1.f - FMath::Cos(2.f * PI * WipePhase));
	bWipingDry = bWiping && F.Rain < 0.04f;

	const float RhythmTarget = (Speed >= 2 && F.Rain > 0.1f) ? 1.f : (Speed == 1 ? 0.4f : 0.f);
	WiperRhythm += (RhythmTarget - WiperRhythm) * FMath::Min(1.f, F.Dt / 15.f);

	for (int32 K = 0; K < 2; ++K)
	{
		const float Angle = ParkDeg[K] + SweepDeg[K] * WiperPos;
		if (WiperArms.IsValidIndex(K) && WiperArms[K]) WiperArms[K]->SetRelativeRotation(FRotator(0.f, Angle, 0.f));
		const float Lo = FMath::Min(Angle, PrevAngle[K]) - 1.2f, Hi = FMath::Max(Angle, PrevAngle[K]) + 1.2f;
		if (Hi - Lo > 2.45f)
		{
			// The blade takes every drop it passes over.
			for (int32 I = Drops.Num() - 1; I >= 0; --I)
			{
				const float DY = Drops[I].Y - Pivots[K].X, DS = Drops[I].S - Pivots[K].Y;
				const float R2 = DY * DY + DS * DS;
				if (R2 < BladeIn * BladeIn || R2 > BladeOut * BladeOut) continue;
				const float Phi = FMath::RadiansToDegrees(FMath::Atan2(DS, DY));
				if (Phi >= Lo && Phi <= Hi) Drops.RemoveAtSwap(I, EAllowShrinking::No);
			}
		}
		PrevAngle[K] = Angle;
	}
}

void USHRain::UpdateDrops(const FFrame& F)
{
	const float Fwd = FMath::Max(F.LocalVelocity.X, 0.f) / 100.f;   // m/s
	const float Rate = F.Rain * (320.f + 12.f * Fwd);                // drops reaching the glass per second
	SpawnCarry += Rate * F.Dt;
	int32 Spawn = FMath::Min(int32(SpawnCarry), 2000);
	SpawnCarry -= float(int32(SpawnCarry));
	while (Spawn-- > 0)
	{
		FDrop D;
		D.Y = Rng.FRandRange(-GlassHalfW, GlassHalfW);
		D.S = Rng.FRandRange(3.f, GlassLen);
		const float U = Rng.FRand();
		D.R = Rng.FRand() < 0.02f ? Rng.FRandRange(0.2f, 0.3f) : 0.06f + 0.16f * U * U * U;
		D.B = Rng.FRandRange(0.45f, 1.f);
		D.Vs = 0.f;
		if (Drops.Num() < MaxDrops)
		{
			Drops.Add(D);
		}
		else
		{
			// A beaded screen: new water runs into the drops already there.
			FDrop& O = Drops[Rng.RandRange(0, Drops.Num() - 1)];
			O.R = FMath::Min(0.36f, FMath::Sqrt(O.R * O.R + D.R * D.R));
		}
	}

	// At speed the airflow drives the bigger drops up the glass; standing still, fat ones run down.
	const float Air = FMath::Max(0.f, Fwd - 13.f);
	int32 InView = 0;
	for (int32 I = Drops.Num() - 1; I >= 0; --I)
	{
		FDrop& D = Drops[I];
		float Vs = 0.f;
		if (D.R > 0.13f) Vs += Air * (D.R - 0.1f) * 9.f;
		if (D.R > 0.3f && Fwd < 8.f) Vs -= (D.R - 0.28f) * 25.f;
		D.Vs = Vs;
		D.S += Vs * F.Dt;
		const bool bEvaporated = F.Rain < 0.02f && Rng.FRand() < F.Dt / 90.f;
		if (D.S > GlassLen + 0.5f || D.S < 0.f || bEvaporated)
		{
			Drops.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		if (D.Y < 0.f && D.S > 15.f && D.S < 70.f) ++InView;
	}
	GlassCover = FMath::Clamp(InView / 900.f, 0.f, 1.f);
}

void USHRain::UpdateStreaks(const FFrame& F)
{
	const int32 Active = F.bStreaks ? FMath::RoundToInt(NumStreaks * FMath::Pow(FMath::Clamp(F.Rain, 0.f, 1.f), 0.8f)) : 0;
	StreakMesh->SetVisibility(Active > 0);
	if (Active == 0) return;

	const FVector CarVel(F.LocalVelocity.X, F.LocalVelocity.Y, 0.f);
	const FVector Lamp(222.f, 0.f, 68.f);
	const float Range = F.bHighBeam ? 1500.f : 950.f;
	for (int32 I = 0; I < NumStreaks; ++I)
	{
		FVector& P = StreakPos[I];
		const FVector Rel = FVector(0.f, 60.f, -StreakFall[I]) - CarVel;
		P += Rel * F.Dt;
		if (P.Z < 0.f)
		{
			P = FVector(Rng.FRandRange(BoxNear, BoxFar), Rng.FRandRange(-BoxHalfW, BoxHalfW), P.Z + BoxTop);
		}
		if (P.X < BoxNear) P = FVector(P.X + (BoxFar - BoxNear), Rng.FRandRange(-BoxHalfW, BoxHalfW), Rng.FRandRange(0.f, BoxTop));
		else if (P.X > BoxFar) P = FVector(P.X - (BoxFar - BoxNear), Rng.FRandRange(-BoxHalfW, BoxHalfW), Rng.FRandRange(0.f, BoxTop));
		if (P.Y < -BoxHalfW) P.Y += 2.f * BoxHalfW;
		else if (P.Y > BoxHalfW) P.Y -= 2.f * BoxHalfW;

		const int32 B = I * 4;
		if (I >= Active)
		{
			StreakVerts[B] = StreakVerts[B + 1] = StreakVerts[B + 2] = StreakVerts[B + 3] = FVector::ZeroVector;
			continue;
		}
		// A drop smeared along its path over the eye's "shutter".
		FVector Tail = Rel * 0.016f;
		const float Len = Tail.Size();
		if (Len > 80.f) Tail *= 80.f / Len;
		const FVector A = P, C = P - Tail, Mid = (A + C) * 0.5f;
		const FVector ToEye = Eye - Mid;
		const float Dist = ToEye.Size();
		const FVector Side = FVector::CrossProduct(Tail, ToEye).GetSafeNormal() * FMath::Max(0.2f, Dist * 0.0005f);
		StreakVerts[B] = A - Side;
		StreakVerts[B + 1] = A + Side;
		StreakVerts[B + 2] = C + Side;
		StreakVerts[B + 3] = C - Side;

		// Lit where it falls through the beams; dipped beams are cut off above the horizontal.
		const FVector D = Mid - Lamp;
		const float DL = FMath::Max(D.Size(), 1.f);
		float L = 0.f;
		if (D.X > 10.f)
		{
			float Cone = Smooth(0.85f, 0.975f, D.X / DL);
			if (!F.bHighBeam) Cone *= 1.f - 0.85f * Smooth(0.05f, 0.3f, D.Z / DL);
			L = F.BeamLight * Cone * FMath::Min(1.f, FMath::Square(Range / DL));
		}
		const float U = 0.01f + 0.98f * FMath::Clamp(L + 0.012f, 0.f, 1.f);
		StreakUV[B] = StreakUV[B + 1] = StreakUV[B + 2] = StreakUV[B + 3] = FVector2D(U, 0.5f);
	}
	StreakMesh->UpdateMeshSection_LinearColor(0, StreakVerts, TArray<FVector>(), StreakUV, TArray<FLinearColor>(), TArray<FProcMeshTangent>());
}

void USHRain::UploadDrops()
{
	if (!DropTex || !DropTex->GetResource()) return;
	if (Drops.Num() == 0)
	{
		if (bUploadedEmpty) return;
		bUploadedEmpty = true;
	}
	else
	{
		bUploadedEmpty = false;
	}

	const int32 Bytes = TexW * TexH * 4;
	uint8* Data = static_cast<uint8*>(FMemory::MallocZeroed(Bytes));
	const float TY = TexW / (2.f * GlassHalfW), TS = TexH / GlassLen;   // texels per cm
	for (const FDrop& D : Drops)
	{
		const float Cx = (D.Y + GlassHalfW) * TY, Cy = D.S * TS;
		const float Rt = FMath::Max(D.R * TY, 0.7f);
		const float Ry = Rt * (1.f + FMath::Min(FMath::Abs(D.Vs) * 0.08f, 1.5f));   // a sliding drop draws out along its track
		const int32 X0 = FMath::Max(0, FMath::FloorToInt(Cx - Rt - 1.f)), X1 = FMath::Min(TexW - 1, FMath::CeilToInt(Cx + Rt + 1.f));
		const int32 Y0 = FMath::Max(0, FMath::FloorToInt(Cy - Ry - 1.f)), Y1 = FMath::Min(TexH - 1, FMath::CeilToInt(Cy + Ry + 1.f));
		for (int32 Y = Y0; Y <= Y1; ++Y)
		{
			const float Dy = (Y + 0.5f - Cy) / Ry;
			for (int32 X = X0; X <= X1; ++X)
			{
				const float Dx = (X + 0.5f - Cx) / Rt;
				const float D2 = Dx * Dx + Dy * Dy;
				if (D2 >= 1.6f) continue;
				float V;
				if (Rt < 1.3f)
				{
					V = D.B * 0.5f * FMath::Exp(-D2 * 1.5f);   // too small to show any shape
				}
				else
				{
					// The lit road ahead shows upside down in each drop, a bright upper rim; a pin of
					// highlight from the lights behind.
					const float Dn = FMath::Sqrt(D2);
					const float Edge = FMath::Clamp((1.f - Dn) * Rt + 0.5f, 0.f, 1.f);
					const float Rim = Smooth(0.25f, 0.95f, Dn) * FMath::Clamp(0.5f + 0.9f * Dy, 0.f, 1.f);
					const float Spec = FMath::Exp(-(FMath::Square(Dx + 0.3f) + FMath::Square(Dy - 0.35f)) * 14.f);
					V = D.B * Edge * (0.12f + 0.55f * Rim + 1.1f * Spec);
				}
				const uint8 B8 = uint8(FMath::Min(V, 1.f) * 255.f);
				uint8* Px = Data + (Y * TexW + X) * 4;
				if (B8 > Px[0])
				{
					Px[0] = Px[1] = Px[2] = B8;
					Px[3] = 255;
				}
			}
		}
	}
	FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, TexW, TexH);
	DropTex->UpdateTextureRegions(0, 1, Region, TexW * 4, 4, Data, [](uint8* SrcData, const FUpdateTextureRegion2D* Regions)
	{
		FMemory::Free(SrcData);
		delete Regions;
	});
}
