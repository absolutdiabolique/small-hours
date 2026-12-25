// Small Hours prototype - fatigue symptoms. See SHSymptoms.h.

#include "SHSymptoms.h"
#include "SHCarPawn.h"
#include "SHFatigueComponent.h"
#include "SHEngineSynth.h"

namespace
{
	float Ramp(float T, float A, float B)
	{
		const float X = FMath::Clamp((T - A) / FMath::Max(B - A, 1e-3f), 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
	/** Smooth in over In seconds, out over the last Out seconds of Dur. */
	float Bell(float T, float Dur, float In, float Out)
	{
		return Ramp(T, 0.f, In) * (1.f - Ramp(T, Dur - Out, Dur));
	}

	// Things a very tired mind says. The first group from Exhausted on, the rest only at Critical.
	const TCHAR* Thoughts[] = {
		TEXT("just for a second"),
		TEXT("it's so warm in here"),
		TEXT("you're nearly there"),
		TEXT("rest your eyes, you'll still hear the road"),
		TEXT("you know this road"),
		TEXT("nobody would know"),
		TEXT("how long have you been driving?"),
		TEXT("the next bend is the same as the last one"),
		// Critical
		TEXT("you already closed them"),
		TEXT("the road goes on without you"),
		TEXT("it would be so easy"),
		TEXT("you're not really driving"),
		TEXT("sleep"),
		TEXT("you've been here before"),
		TEXT("what's the last thing you remember?"),
	};
	constexpr int32 NumExhaustedThoughts = 8;
}

USHSymptoms::USHSymptoms()
{
	PrimaryComponentTick.bCanEverTick = false;
}

ASHCarPawn* USHSymptoms::Car() const
{
	return Cast<ASHCarPawn>(GetOwner());
}

void USHSymptoms::Startle(float Amount)
{
	StartleLevel = FMath::Clamp(FMath::Max(StartleLevel, Amount), 0.f, 1.f);
}

void USHSymptoms::Clear()
{
	if (Active != ESHSymptom::None) End(TEXT("cleared"));
	ForceNext = ESHSymptom::None;
}

ESHSymptom USHSymptoms::Choose(float F) const
{
	const bool bTired = F < 45.f, bDrowsy = F >= 45.f && F < 65.f, bExhausted = F >= 65.f && F < 85.f, bCritical = F >= 85.f;
	auto By = [&](float T, float D, float E, float C) { return bTired ? T : bDrowsy ? D : bExhausted ? E : bCritical ? C : 0.f; };
	struct FW { ESHSymptom Type; float W; };
	const FW All[] = {
		{ESHSymptom::Yawn, By(3.f, 1.5f, 0.8f, 0.4f)},
		{ESHSymptom::Tinnitus, F >= 35.f ? 1.f : 0.f},
		{ESHSymptom::FocusNear, F >= 42.f ? By(0, 1.4f, 1.3f, 1.f) : 0.f},
		{ESHSymptom::FocusFar, F >= 52.f ? By(0, 1.f, 1.4f, 1.5f) : 0.f},
		{ESHSymptom::Jerk, By(0, 0.8f, 1.f, 1.1f)},
		{ESHSymptom::Shadow, F >= 55.f ? By(0, 1.f, 1.4f, 1.8f) : 0.f},
		{ESHSymptom::Nod, By(0, 0, 2.4f, 3.f)},
		{ESHSymptom::DoubleVision, F >= 62.f ? By(0, 1.f, 2.f, 2.4f) : 0.f},
		{ESHSymptom::Deafness, F >= 66.f ? By(0, 0, 1.f, 1.4f) : 0.f},
		{ESHSymptom::Thought, F >= 68.f ? By(0, 0, 1.2f, 2.f) : 0.f},
		{ESHSymptom::Vertigo, F >= 80.f ? By(0, 0, 0.6f, 2.f) : 0.f},
	};
	float Total = 0.f;
	for (const FW& X : All) if (X.Type != Last) Total += X.W;
	if (Total <= 0.f) return ESHSymptom::None;
	float Pick = FMath::FRand() * Total;
	for (const FW& X : All)
	{
		if (X.Type == Last || X.W <= 0.f) continue;
		Pick -= X.W;
		if (Pick <= 0.f) return X.Type;
	}
	return ESHSymptom::None;
}

bool USHSymptoms::Trigger(ESHSymptom Type)
{
	ASHCarPawn* C = Car();
	if (!C || Active != ESHSymptom::None || Type == ESHSymptom::None) return false;
	Begin(Type, C->GetFatigue()->GetEffective());
	return true;
}

void USHSymptoms::Begin(ESHSymptom Type, float F)
{
	ASHCarPawn* C = Car();
	Active = Type;
	Last = Type;
	Timer = 0.f;
	bSnapped = false;
	bCued = false;
	Depth = FMath::FRandRange(0.8f, 1.f) * FMath::Lerp(0.85f, 1.15f, FMath::Clamp((F - 45.f) / 55.f, 0.f, 1.f));
	Side = FMath::FRand() < 0.5f ? -1.f : 1.f;
	Phase = FMath::FRandRange(0.f, 2.f * PI);
	switch (Type)
	{
	case ESHSymptom::Yawn: Duration = 6.5f; break;
	case ESHSymptom::Tinnitus: Duration = FMath::FRandRange(6.f, 12.f); break;
	case ESHSymptom::FocusNear:
	case ESHSymptom::FocusFar: Duration = FMath::FRandRange(5.f, 9.f); break;
	case ESHSymptom::Jerk: Duration = 1.4f; break;
	case ESHSymptom::Shadow: Duration = FMath::FRandRange(0.9f, 1.4f); break;
	case ESHSymptom::Nod: SinkTime = FMath::FRandRange(3.2f, 5.f); Duration = SinkTime + 1.2f; break;
	case ESHSymptom::DoubleVision: Duration = FMath::FRandRange(5.f, 10.f); break;
	case ESHSymptom::Deafness: HoldEnd = FMath::FRandRange(2.2f, 4.f); Duration = HoldEnd + 1.2f; break;
	case ESHSymptom::Thought:
	{
		Duration = 5.5f;
		const int32 Pool = F >= 85.f ? UE_ARRAY_COUNT(Thoughts) : NumExhaustedThoughts;
		int32 Pick = ThoughtIndex;
		for (int32 Try = 0; Try < 8 && Pick == ThoughtIndex; ++Try)
		{
			// At Critical, lean towards the darker lines.
			Pick = (F >= 85.f && FMath::FRand() < 0.6f) ? FMath::RandRange(NumExhaustedThoughts, Pool - 1) : FMath::RandRange(0, Pool - 1);
		}
		ThoughtIndex = Pick;
		ThoughtText = Thoughts[Pick];
		ThoughtPos = FVector2D(0.5f + FMath::FRandRange(-0.06f, 0.06f), FMath::FRandRange(0.28f, 0.36f));
		break;
	}
	case ESHSymptom::Vertigo: Duration = FMath::FRandRange(7.f, 11.f); break;
	default: Duration = 1.f; break;
	}
	if (TestDuration > 0.f && Type != ESHSymptom::Jerk && Type != ESHSymptom::Shadow)
	{
		// Tests: stretch the episode so the screenshot lands in the middle of it.
		const float Scale = TestDuration / Duration;
		Duration = TestDuration;
		SinkTime = Type == ESHSymptom::Nod ? Duration - 1.2f : SinkTime * Scale;
		HoldEnd *= Scale;
	}
	Shown++;
	UE_LOG(LogTemp, Log, TEXT("SmallHours symptom: %s for %.1f s, fatigue %.0f, %.0f km/h%s"), *UEnum::GetValueAsString(Type), Duration, F,
		C ? C->GetSpeedKmh() : 0.f, Type == ESHSymptom::Thought ? *FString::Printf(TEXT(" \"%s\""), *ThoughtText) : TEXT(""));
}

void USHSymptoms::End(const TCHAR* Why)
{
	UE_LOG(LogTemp, Log, TEXT("SmallHours symptom: %s over after %.1f s (%s)"), *UEnum::GetValueAsString(Active), Timer, Why);
	const ESHSymptom Was = Active;
	Active = ESHSymptom::None;
	// Sometimes the shadow flickers once more, on the other side.
	if (Was == ESHSymptom::Shadow && ForceNext == ESHSymptom::None && FMath::FRand() < 0.35f && FCString::Strcmp(Why, TEXT("done")) == 0)
	{
		ForceNext = ESHSymptom::Shadow;
		NextIn = FMath::FRandRange(0.3f, 1.f);
	}
}

void USHSymptoms::Update(float RealDt, bool bAllowed, bool bMotion)
{
	ASHCarPawn* C = Car();
	if (!C) return;
	Clock += RealDt;
	const float F = C->GetFatigue()->GetEffective();

	// Episodes write their part on top of a neutral frame.
	LidAmount = 0.f;
	HeadPitch = HeadRoll = HeadDrop = 0.f;
	FovOffset = 0.f;
	NearBlur = FarBlur = SoftBlur = 0.f;
	Ghost = 0.f;
	HearingGain = 1.f;
	MuffleAdd = 0.f;
	Ring = 0.f;
	ShadowAlpha = 0.f;
	ThoughtAlpha = 0.f;

	if (!bAllowed)
	{
		if (Active != ESHSymptom::None) End(TEXT("not driving"));
		ForceNext = ESHSymptom::None;
		Glow = 0.f;
		StartleLevel = 0.f;
		HeartVolume = FMath::FInterpTo(HeartVolume, 0.f, RealDt, 3.f);
		return;
	}

	// A microsleep takes over the eyes and ears.
	if (C->IsMicrosleeping() && Active != ESHSymptom::None && Active != ESHSymptom::Tinnitus) End(TEXT("microsleep"));

	// Lights grow halos as fatigue rises.
	Glow = FMath::SmoothStep(40.f, 100.f, F) * 0.35f;

	if (Active != ESHSymptom::None) UpdateActive(RealDt, F, bMotion);

	// Schedule the next one: the gaps shorten as fatigue rises (and a long wait drawn while still
	// fresh is cut short once the driver is worse).
	if (Active == ESHSymptom::None && (bAuto || ForceNext != ESHSymptom::None))
	{
		float Lo = 55.f, Hi = 100.f;
		if (F >= 85.f) { Lo = 12.f; Hi = 26.f; }
		else if (F >= 65.f) { Lo = 20.f; Hi = 40.f; }
		else if (F >= 45.f) { Lo = 35.f; Hi = 65.f; }
		NextIn = FMath::Min(NextIn, Hi) - RealDt;
		const bool bCanStart = !C->IsMicrosleeping() && C->GetSpeedKmh() >= 15.f;
		if (NextIn <= 0.f && bCanStart)
		{
			ESHSymptom Type = ForceNext != ESHSymptom::None ? ForceNext : (F >= 25.f ? Choose(F) : ESHSymptom::None);
			ForceNext = ESHSymptom::None;
			if (Type != ESHSymptom::None) Begin(Type, F);
			NextIn = FMath::FRandRange(Lo, Hi);
		}
	}

	UpdateHeart(RealDt, F);

	// Motion-sensitive players (camera jolts off) get a much gentler version of the head movements.
	if (!bMotion)
	{
		HeadPitch *= 0.35f;
		HeadRoll *= 0.35f;
		HeadDrop *= 0.35f;
		FovOffset *= 0.35f;
	}
}

void USHSymptoms::UpdateActive(float Dt, float F, bool bMotion)
{
	ASHCarPawn* C = Car();
	USHEngineSynth* A = C->GetAudio();
	Timer += Dt;
	const float T = Timer;

	switch (Active)
	{
	case ESHSymptom::Yawn:
	{
		if (!bCued && T > 0.3f) { bCued = true; if (A) A->TriggerBreath(0); }
		// The eyes squeeze, the head tips back, then the eyes water.
		const float Squeeze = Ramp(T, 0.4f, 1.6f) * (1.f - Ramp(T, 3.f, 3.6f));
		LidAmount = 0.62f * Squeeze;
		HeadPitch = 5.f * Ramp(T, 0.5f, 1.8f) * (1.f - Ramp(T, 2.8f, 3.6f));
		const float Tears = Ramp(T, 2.6f, 3.4f) * (1.f - Ramp(T, 4.5f, 6.5f));
		SoftBlur = 0.55f * Tears;
		Glow = FMath::Max(Glow, 0.6f * Tears);
		MuffleAdd = 0.35f * Squeeze;            // a yawn tenses the muscles in the ear: the outside goes dull
		HearingGain = 1.f - 0.3f * Squeeze;
		break;
	}
	case ESHSymptom::Tinnitus:
		Ring = 0.35f * Depth * Bell(T, Duration, 2.f, 3.f);
		break;
	case ESHSymptom::FocusNear:
	case ESHSymptom::FocusFar:
	{
		// The focus hunts a little while it's gone.
		const float B = Depth * Bell(T, Duration, 1.2f, 1.5f) * (0.85f + 0.15f * FMath::Sin(T * 2.1f + Phase));
		(Active == ESHSymptom::FocusNear ? NearBlur : FarBlur) = B;
		break;
	}
	case ESHSymptom::Jerk:
	{
		// The falling feeling, then the whole body jumps.
		if (T < 0.18f)
		{
			const float Fall = Ramp(T, 0.f, 0.18f);
			HeadPitch = -4.f * Fall;
			HeadDrop = -2.5f * Fall;
			LidAmount = 0.5f;
		}
		else
		{
			if (!bSnapped)
			{
				bSnapped = true;
				C->Jolt(0.9f);
				if (A) A->TriggerBreath(1);
				Startle(0.8f);
			}
			HeadPitch = -4.f * (1.f - Ramp(T, 0.18f, 0.32f));
		}
		break;
	}
	case ESHSymptom::Shadow:
	{
		// A tall dark shape leans in from the edge of vision and is gone.
		const float U = FMath::Clamp(T / Duration, 0.f, 1.f);
		const float In = FMath::Sin(PI * U);
		ShadowLean = In;
		ShadowSide = Side;
		ShadowY = 0.5f + 0.04f * FMath::Sin(Phase) - 0.03f * U;
		ShadowScale = FMath::Lerp(0.9f, 1.2f, Depth - 0.7f);
		ShadowAlpha = 0.92f * FMath::Sqrt(In) * FMath::Min(Depth, 1.f);
		break;
	}
	case ESHSymptom::Nod:
	{
		if (!bSnapped && (T >= SinkTime || C->GetDriverInput().Brake > 0.6f && T > 0.8f))
		{
			bSnapped = true;
			SnapT = T;
			C->Jolt(1.f);
			if (A) A->TriggerBreath(1);
			Startle(1.f);
			UE_LOG(LogTemp, Log, TEXT("SmallHours symptom: the head snaps back up after %.1f s"), T);
		}
		const float Deep = 13.f * Depth;
		if (!bSnapped)
		{
			// Slow at first, then the head falls.
			const float S = FMath::Pow(FMath::Clamp(T / SinkTime, 0.f, 1.f), 2.2f);
			HeadPitch = -Deep * S;
			HeadRoll = Side * 3.f * S;
			HeadDrop = -3.f * S;
			LidAmount = 0.72f * FMath::Pow(S, 0.8f);
			MuffleAdd = 0.4f * S;
			HearingGain = 1.f - 0.45f * S;
		}
		else
		{
			const float Back = 1.f - Ramp(T, SnapT, SnapT + 0.15f);
			HeadPitch = -Deep * Back;
			HeadRoll = Side * 3.f * Back;
			HeadDrop = -3.f * Back;
			if (T > SnapT + 1.2f) Timer = Duration;   // done
		}
		break;
	}
	case ESHSymptom::DoubleVision:
	{
		// The eyes drift apart and pull back together.
		Ghost = Depth * Bell(T, Duration, 1.5f, 1.5f) * (0.65f + 0.35f * FMath::Sin(T * 1.3f + Phase));
		GhostOffset = FVector2D(Side * (0.010f + 0.014f * Ghost) + 0.003f * FMath::Sin(T * 0.7f), 0.004f * FMath::Sin(T * 0.9f + Phase));
		break;
	}
	case ESHSymptom::Deafness:
	{
		const float Out = Ramp(T, 0.f, 0.25f) * (T < HoldEnd ? 1.f : 0.f);
		HearingGain = 1.f - 0.92f * Out;
		MuffleAdd = 0.5f * Out;
		Ring = 0.55f * Ramp(T, 0.f, 0.6f) * (1.f - Ramp(T, HoldEnd, HoldEnd + 1.2f));
		break;
	}
	case ESHSymptom::Thought:
		ThoughtAlpha = 0.34f * Ramp(T, 0.f, 1.4f) * (1.f - Ramp(T, Duration - 1.7f, Duration));
		break;
	case ESHSymptom::Vertigo:
	{
		// The road breathes in and out, and the horizon leans.
		const float E = Depth * Bell(T, Duration, 1.5f, 2.f);
		FovOffset = 4.5f * E * FMath::Sin(2.f * PI * 0.32f * T);
		HeadRoll = Side * 2.5f * E * FMath::Sin(2.f * PI * 0.11f * T + Phase);
		break;
	}
	default:
		break;
	}

	if (Timer >= Duration) End(TEXT("done"));
}

void USHSymptoms::UpdateHeart(float Dt, float F)
{
	// Audible from Exhausted on, slower as the body winds down; a fright makes it pound.
	StartleLevel = FMath::Max(0.f, StartleLevel - Dt / 9.f);
	const float Adrenaline = FMath::Min(Car()->GetFatigue()->GetAdrenaline(), 12.f);
	const float Base = FMath::SmoothStep(62.f, 95.f, F) * 0.55f;
	const float Fright = FMath::Max(StartleLevel * 0.9f, Adrenaline / 12.f * 0.7f * (0.4f + 0.6f * FMath::SmoothStep(25.f, 70.f, F)));
	const float Target = FMath::Max(Base, Fright);
	HeartVolume = FMath::FInterpTo(HeartVolume, Target, Dt, Target > HeartVolume ? 8.f : 1.5f);
	HeartRate = FMath::Lerp(62.f, 52.f, FMath::SmoothStep(60.f, 100.f, F)) + 55.f * StartleLevel + Adrenaline * 3.5f;
	HeartSkip = F >= 85.f ? 0.08f + 0.12f * FMath::SmoothStep(85.f, 100.f, F) : 0.f;
}
