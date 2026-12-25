#include "SHFatigueComponent.h"

namespace
{
	float Ema(float Current, float Target, float Dt, float TimeConstant)
	{
		return FMath::Lerp(Current, Target, 1.f - FMath::Exp(-Dt / FMath::Max(TimeConstant, 0.001f)));
	}

	constexpr double CoffeeDelay = 15.0 * 60.0;   // kicks in ~15 minutes after drinking
	constexpr double CoffeeRamp = 5.0 * 60.0;
	constexpr double CoffeeHold = 50.0 * 60.0;    // 45-60 minutes, then a slump
	constexpr float CoffeeMaxRelief = 18.f;
	constexpr float CoffeeSlump = 7.f;
}

USHFatigueComponent::USHFatigueComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

float USHFatigueComponent::StageThreshold(ESHFatigueStage Stage)
{
	switch (Stage)
	{
	case ESHFatigueStage::Tired: return 25.f;
	case ESHFatigueStage::Drowsy: return 45.f;
	case ESHFatigueStage::Exhausted: return 65.f;
	case ESHFatigueStage::Critical: return 85.f;
	default: return 0.f;
	}
}

float USHFatigueComponent::GetCoffeeRelief(double Clock) const
{
	if (State.CoffeeDrinkClock < 0.f) return 0.f;
	const double T = Clock - State.CoffeeDrinkClock - CoffeeDelay;
	if (T <= 0.0) return 0.f;
	if (T < CoffeeRamp) return CoffeeMaxRelief * float(T / CoffeeRamp);
	if (T < CoffeeRamp + CoffeeHold) return CoffeeMaxRelief;
	if (T < CoffeeRamp * 2 + CoffeeHold) return CoffeeMaxRelief * float(1.0 - (T - CoffeeRamp - CoffeeHold) / CoffeeRamp);
	return 0.f;
}

bool USHFatigueComponent::IsCoffeeActive(double Clock) const
{
	return GetCoffeeRelief(Clock) > 0.f;
}

bool USHFatigueComponent::HasPendingCoffee(double Clock) const
{
	return State.CoffeeDrinkClock >= 0.f && Clock - State.CoffeeDrinkClock < CoffeeDelay;
}

float USHFatigueComponent::GetEffective() const
{
	return FMath::Clamp(State.Fatigue - State.Adrenaline - State.WindowRelief - GetCoffeeRelief(LastClock), 0.f, 100.f);
}

ESHFatigueStage USHFatigueComponent::GetStage() const
{
	const float F = GetEffective();
	if (F >= 85.f) return ESHFatigueStage::Critical;
	if (F >= 65.f) return ESHFatigueStage::Exhausted;
	if (F >= 45.f) return ESHFatigueStage::Drowsy;
	if (F >= 25.f) return ESHFatigueStage::Tired;
	return ESHFatigueStage::Alert;
}

float USHFatigueComponent::GetGrogginess() const
{
	if (State.GroggySeconds <= 0.f) return 0.f;
	return State.GroggyIntensity * FMath::Clamp(State.GroggySeconds / 20.f, 0.f, 1.f);
}

void USHFatigueComponent::AddAdrenaline(float Amount)
{
	State.Adrenaline = FMath::Min(State.Adrenaline + Amount, 28.f);
}

void USHFatigueComponent::DrinkCoffee(double Clock)
{
	State.CoffeeDrinkClock = float(Clock);
	State.bCoffeeSlumpApplied = false;
}

float USHFatigueComponent::ApplyNap(int32 Minutes)
{
	// Outline 7.2: diminishing returns and sleep inertia for long naps.
	static const float Recovery[] = {10.f, 20.f, 32.f, 42.f, 48.f, 53.f};
	static const float GroggySecs[] = {0.f, 0.f, 0.f, 20.f, 60.f, 150.f};
	static const float GroggyAmt[] = {0.f, 0.f, 0.f, 0.3f, 0.6f, 0.9f};
	const int32 Idx = FMath::Clamp(Minutes / 5 - 1, 0, 5);
	const float Repeat = FMath::Pow(0.88f, float(State.NapCount));
	const float Rec = Recovery[Idx] * Repeat;

	State.Fatigue = FMath::Clamp(State.Fatigue - Rec, 0.f, 100.f);
	State.Adrenaline = 0.f;
	State.Monotony = 0.f;
	State.GroggySeconds = GroggySecs[Idx];
	State.GroggyIntensity = GroggyAmt[Idx];
	State.NapCount++;
	return Rec;
}

void USHFatigueComponent::Step(float Dt, const FSHFatigueInputs& In)
{
	if (Dt <= 0.f) return;
	LastClock = In.ClockSeconds;
	const float Hours = float(FMath::Fmod(In.ClockSeconds / 3600.0, 24.0));

	// --- monotony: long straights at a steady speed with little steering
	const float SteerRate = FMath::Abs(In.SteerInput - LastSteer) / Dt;
	const float SpeedChange = FMath::Abs(In.SpeedKmh - LastSpeed) / Dt;
	LastSteer = In.SteerInput;
	LastSpeed = In.SpeedKmh;
	SteerEMA = Ema(SteerEMA, SteerRate, Dt, 4.f);
	YawEMA = Ema(YawEMA, FMath::Abs(In.YawRateDeg), Dt, 6.f);
	SpeedChangeEMA = Ema(SpeedChangeEMA, SpeedChange, Dt, 6.f);
	const float Activity = YawEMA / 4.f + SteerEMA / 0.5f + SpeedChangeEMA / 4.f;
	const float MonoTarget = In.SpeedKmh > 30.f ? FMath::Clamp(FMath::Clamp(1.f - Activity, 0.f, 1.f) * (1.f - 0.4f * FMath::Clamp(In.RadioStimulation, 0.f, 1.f)) + 0.12f * FMath::Clamp(In.Rhythm, 0.f, 1.f), 0.f, 1.f) : 0.f;
	State.Monotony = Ema(State.Monotony, MonoTarget, Dt, MonoTarget > State.Monotony ? 90.f : 8.f);

	// --- gain
	const float BodyClock = 1.f + 0.9f * FMath::Max(0.f, 1.f - FMath::Abs(Hours - 3.5f) / 1.5f);
	float Mult = BodyClock;
	Mult *= 1.f + 0.9f * State.Monotony;
	if (In.bHeaterOn && !In.bWindowOpen) Mult *= 1.25f;
	if (In.bWindowOpen) Mult *= 0.75f;
	Mult *= 1.f + 0.6f * FMath::Clamp((In.SpeedKmh - 90.f) / 60.f, 0.f, 1.5f);
	if (In.SpeedKmh < 5.f) Mult *= 0.35f;
	if (IsCoffeeActive(In.ClockSeconds)) Mult *= 0.55f;
	const bool bDawn = Hours >= 4.f && Hours < 12.f;
	if (bDawn)
	{
		Mult *= 0.85f;
		if (!State.bDawnBonusApplied)
		{
			State.bDawnBonusApplied = true;
			State.Fatigue -= 5.f;   // second wind at first light
		}
	}
	State.Fatigue += BaseGainPerMinute * TestScale * Mult * Dt / 60.f;

	// --- temporary relief
	const float WindowTarget = In.bWindowOpen ? 7.f : 0.f;
	State.WindowRelief = FMath::FInterpConstantTo(State.WindowRelief, WindowTarget, Dt, In.bWindowOpen ? 1.5f : 0.6f);

	// Adrenaline decays over ~1-2 minutes and rebounds 30% higher.
	if (State.Adrenaline > 0.f)
	{
		const float Decay = FMath::Min(State.Adrenaline, (State.Adrenaline / 40.f + 0.05f) * Dt);
		State.Adrenaline -= Decay;
		State.Fatigue += Decay * 1.3f;
	}

	// Coffee slump once it wears off.
	if (State.CoffeeDrinkClock >= 0.f && !State.bCoffeeSlumpApplied
		&& In.ClockSeconds - State.CoffeeDrinkClock > CoffeeDelay + CoffeeRamp * 2 + CoffeeHold)
	{
		State.bCoffeeSlumpApplied = true;
		State.CoffeeDrinkClock = -1.f;
		State.Fatigue += CoffeeSlump;
	}

	State.GroggySeconds = FMath::Max(0.f, State.GroggySeconds - Dt);
	State.Fatigue = FMath::Clamp(State.Fatigue, 0.f, 100.f);
}
