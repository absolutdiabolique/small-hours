#include "SHEngineSynth.h"

USHEngineSynth::USHEngineSynth(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	NumChannels = 1;
	bAllowSpatialization = false;
	bAutoActivate = true;
}

bool USHEngineSynth::Init(int32& SampleRate)
{
	NumChannels = 1;
	SR = float(SampleRate);
	Radio.Init(SR, 4242u);
	return true;
}

void USHEngineSynth::TriggerImpact(float Strength)
{
	ImpactStrength.store(FMath::Clamp(Strength, 0.f, 1.f));
	ImpactCounter.fetch_add(1);
}

void USHEngineSynth::TriggerKnocks(int32 Count)
{
	KnockCount.store(FMath::Clamp(Count, 1, 6));
	KnockCounter.fetch_add(1);
}

void USHEngineSynth::TriggerPhantomAlarm()
{
	PhantomAlarmCounter.fetch_add(1);
}

void USHEngineSynth::TriggerBreath(int32 Type)
{
	BreathType.store(Type);
	BreathCounter.fetch_add(1);
}

float USHEngineSynth::Noise()
{
	// xorshift32 -> [-1, 1]
	Seed ^= Seed << 13;
	Seed ^= Seed >> 17;
	Seed ^= Seed << 5;
	return float(Seed) / 2147483648.f - 1.f;
}

float USHEngineSynth::Lp(float& State, float In, float Cutoff) const
{
	const float A = 1.f - FMath::Exp(-2.f * PI * FMath::Clamp(Cutoff, 10.f, SR * 0.45f) / SR);
	State += A * (In - State);
	return State;
}

int32 USHEngineSynth::OnGenerateAudio(float* Out, int32 NumSamples)
{
	// Read targets once per buffer.
	const float tRpm = Rpm.load(), tThrottle = Throttle.load(), tSpeed = SpeedKmh.load(), tRumble = Rumble.load();
	const float tEngine = EngineOn.load(), tWindow = WindowOpen.load(), tHeater = HeaterOn.load();
	const float tWorld = WorldGain.load(), tMuffle = Muffle.load(), tSlow = SlowMo.load();
	const float tSqueal = Squeal.load();
	const float tRing = Ringing.load() * RingingVolume.load(), tAlarm = Alarm.load(), tCrickets = Crickets.load(), tRain = RainOnRoof.load();
	const float tWeather = WeatherRain.load(), tWet = RoadWet.load(), tWiper = WiperPos.load(), tWiperDry = WiperDry.load();
	const float tTraffic = TrafficLevel.load(), tTrafficPitch = TrafficPitch.load(), tHorn = Horn.load();
	const int32 Surf = Surface.load();
	const int32 tStation = RadioStation.load();
	const float tRadioSignal = RadioSignal.load(), tRadioVolume = RadioVolume.load();
	const float tGravel = Surf == 2 ? 1.f : 0.f;
	const float tGrass = Surf == 3 ? 1.f : 0.f;

	const int32 Impacts = ImpactCounter.load();
	if (Impacts != SeenImpacts)
	{
		SeenImpacts = Impacts;
		ImpactEnv = 1.f;
		ImpactAmp = ImpactStrength.load();
	}

	const int32 Knocks = KnockCounter.load();
	if (Knocks != SeenKnocks)
	{
		SeenKnocks = Knocks;
		KnocksLeft = KnockCount.load();
		KnockTimer = 0.f;
	}
	const int32 PhantomAlarms = PhantomAlarmCounter.load();
	if (PhantomAlarms != SeenPhantomAlarms)
	{
		SeenPhantomAlarms = PhantomAlarms;
		PhantomAlarmTimer = 2.4f;
	}
	const float tWhisper = Whisper.load();
	const float tHeart = Heartbeat.load(), tHeartRate = FMath::Clamp(HeartRate.load(), 30.f, 160.f), tHeartSkip = HeartSkip.load();
	const int32 Breaths = BreathCounter.load();
	if (Breaths != SeenBreaths)
	{
		SeenBreaths = Breaths;
		BreathKind = BreathType.load();
		BreathT = 0.f;
	}

	const float Dt = 1.f / SR;
	const float K = 1.f - FMath::Exp(-Dt / 0.05f);    // 50 ms parameter smoothing
	const float KFast = 1.f - FMath::Exp(-Dt / 0.008f); // snap-back needs to be sharp

	for (int32 I = 0; I < NumSamples; ++I)
	{
		sRpm += K * (tRpm - sRpm);
		sThrottle += K * (tThrottle - sThrottle);
		sSpeed += K * (tSpeed - sSpeed);
		sRumble += K * (tRumble - sRumble);
		sEngineOn += K * 0.2f * (tEngine - sEngineOn);
		sWindow += K * 0.1f * (tWindow - sWindow);
		sHeater += K * 0.2f * (tHeater - sHeater);
		sWorld += (tWorld > sWorld ? KFast : K) * (tWorld - sWorld);
		sMuffle += K * 0.2f * (tMuffle - sMuffle);
		sSlow += K * (tSlow - sSlow);
		sRing += K * 0.5f * (tRing - sRing);
		sAlarm += KFast * (tAlarm - sAlarm);
		sCrickets += K * 0.1f * (tCrickets - sCrickets);
		sGravel += K * (tGravel - sGravel);
		sGrass += K * (tGrass - sGrass);
		sRain += K * 0.1f * (tRain - sRain);
		sWeather += K * 0.05f * (tWeather - sWeather);
		sWet += K * 0.05f * (tWet - sWet);
		sWiperDry += K * 0.1f * (tWiperDry - sWiperDry);
		sTraffic += K * (tTraffic - sTraffic);
		sTrafficPitch += K * (tTrafficPitch - sTrafficPitch);
		sHorn += KFast * 0.3f * (tHorn - sHorn);
		sSqueal += K * (tSqueal - sSqueal);

		const float Pitch = 1.f - 0.75f * sSlow;
		const float SpeedN = FMath::Clamp(sSpeed / 150.f, 0.f, 1.5f);

		// --- engine: firing frequency of a four-cylinder, saw + sub, low-passed, with cycle jitter
		const float Fire = (sRpm / 30.f) * Pitch;
		EnginePhase += Fire * Dt;
		if (EnginePhase >= 1.f)
		{
			EnginePhase -= 1.f;
			EngineJitter = 1.f + 0.12f * Noise();
		}
		const float Saw = 2.f * EnginePhase - 1.f;
		const float Sub = FMath::Sin(PI * EnginePhase);           // half frequency
		const float Harm = FMath::Sin(4.f * PI * EnginePhase);
		float Eng = (0.5f * Saw + 0.7f * Sub + 0.25f * Harm) * EngineJitter;
		const float EngCut = (160.f + 900.f * sThrottle + sRpm * 0.12f) * Pitch;
		Eng = Lp(LpEngB, Lp(LpEngA, Eng, EngCut), EngCut * 1.5f);
		Eng *= sEngineOn * (0.20f + 0.22f * sThrottle) * (0.6f + 0.5f * sRpm / 6000.f);

		// --- road and tyres
		const float W = Noise();
		const float RoadCut = (250.f + sSpeed * 5.f) * Pitch;
		float Road = Lp(LpRoad, W, RoadCut) * 2.2f * FMath::Pow(SpeedN, 1.1f) * 0.28f;
		Road += Lp(LpRoadLow, W, 90.f) * 3.0f * SpeedN * 0.25f;
		// gravel: crunchy, high-passed bursts
		const float GravelHp = W - Lp(LpGravel, W, 1500.f);
		Road += GravelHp * (Noise() > 0.6f ? 1.f : 0.25f) * sGravel * FMath::Min(SpeedN * 2.f, 1.f) * 0.35f;
		// grass: soft low thumping
		Road += Lp(LpGrass, W, 70.f) * 6.f * sGrass * FMath::Min(SpeedN * 2.f, 1.f) * 0.35f;

		// tyre squeal on tarmac: a wavering howl around 900 Hz over a band of hiss
		float Squeak = 0.f;
		if (sSqueal > 0.001f)
		{
			SquealWobble += Dt * (3.f + 4.f * sSqueal);
			const float Hz = (780.f + 160.f * sSqueal + 40.f * FMath::Sin(2.f * PI * SquealWobble) + 25.f * W) * Pitch;
			SquealPhase += Hz * Dt;
			SquealPhase -= FMath::FloorToFloat(SquealPhase);
			const float Tone = FMath::Sin(2.f * PI * SquealPhase) + 0.35f * FMath::Sin(4.f * PI * SquealPhase);
			const float Hiss = Lp(LpSquealA, W, 2600.f) - Lp(LpSquealB, W, 900.f);
			Squeak = Lp(LpSquealC, Tone * 0.6f + Hiss * 1.2f, 3500.f) * FMath::Pow(sSqueal, 1.5f) * 0.16f;
		}
		Road += Squeak;

		// --- wind
		const float WindBand = Lp(LpWindHi, W, 2200.f * Pitch) - Lp(LpWindLo, W, 280.f * Pitch);
		const float Wind = WindBand * SpeedN * SpeedN * (0.10f + 0.85f * sWindow);

		// --- rumble strip: ribs ~35cm apart
		RumblePhase += (sSpeed / 3.6f / 0.35f) * Pitch * Dt;
		RumblePhase -= FMath::FloorToFloat(RumblePhase);
		const float Rum = Lp(LpRumble, RumblePhase < 0.5f ? 1.f : -1.f, 500.f) * sRumble * 0.45f;

		// --- heater fan
		const float Heater = Lp(LpHeater, W, 900.f) * sHeater * (1.f - sWindow * 0.5f) * 0.10f;

		// --- rain on the roof (nap ambience)
		const float Drop = Noise() > 0.995f ? Noise() : 0.f;
		float Rain = (Lp(LpRain, W, 3000.f) * 0.15f + Drop * 0.6f) * sRain * 0.4f;

		// --- weather: drops on the roof and the screen (more of them hit the glass the faster you go),
		// the odd fat drop off the trees, a wash of hiss under it all.
		if (sWeather > 0.001f)
		{
			const float DropRate = sWeather * (500.f + 6.f * sSpeed) * Dt;   // drops this sample
			if (Noise() * 0.5f + 0.5f < DropRate)
			{
				DropEnv = 1.f;
				DropAmp = 0.25f + 0.75f * FMath::Square(Noise() * 0.5f + 0.5f);
			}
			DropEnv *= 1.f - Dt / 0.0012f;
			const float Tick = W * FMath::Max(DropEnv, 0.f) * DropAmp;
			const float DropBand = Lp(LpDropA, Tick, 5200.f) - Lp(LpDropB, Tick, 1400.f);
			if (Noise() > 1.f - 2.f * sWeather * 4.f * Dt) HeavyEnv = 1.f;
			HeavyEnv *= 1.f - Dt / 0.006f;
			const float HeavyBand = Lp(LpHeavyA, W * FMath::Max(HeavyEnv, 0.f), 1500.f) - Lp(LpHeavyB, W * FMath::Max(HeavyEnv, 0.f), 250.f);
			const float Wash = Lp(LpWashA, W, 4500.f) - Lp(LpWashB, W, 500.f);
			Rain += (DropBand * 0.6f + HeavyBand * 1.6f) * sWeather + Wash * 0.10f * FMath::Pow(sWeather, 1.3f);
		}
		// --- a car the other way: its engine and tyres swell, the pitch drops as it passes; its horn
		if (sTraffic > 0.002f)
		{
			TrafficPh += 68.f * sTrafficPitch * Dt;
			TrafficPh -= FMath::FloorToFloat(TrafficPh);
			const float TrafEng = Lp(LpTrafEng, (TrafficPh * 2.f - 1.f) + 0.3f * W, 520.f * sTrafficPitch);
			const float TrafTyre = Lp(LpTrafA, W, 2400.f * sTrafficPitch) - Lp(LpTrafB, W, 380.f * sTrafficPitch);
			Rain += (TrafEng * 0.5f + TrafTyre * 1.2f) * FMath::Pow(sTraffic, 1.2f) * 0.7f;
		}
		if (sHorn > 0.002f)
		{
			HornPhA += 415.f * sTrafficPitch * Dt; HornPhA -= FMath::FloorToFloat(HornPhA);
			HornPhB += 520.f * sTrafficPitch * Dt; HornPhB -= FMath::FloorToFloat(HornPhB);
			const float HornSq = (HornPhA < 0.5f ? 1.f : -1.f) + (HornPhB < 0.5f ? 1.f : -1.f);
			Rain += Lp(LpHorn, HornSq, 1800.f) * sHorn * (0.15f + 0.6f * FMath::Min(sTraffic * 3.f, 1.f)) * 0.08f;
		}
		// --- tyres through standing water: a hiss that climbs with speed, and the spray on the arches
		if (sWet > 0.001f)
		{
			const float Spray = Lp(LpSprayA, W, 6500.f) - Lp(LpSprayB, W, 700.f);
			Rain += Spray * sWet * FMath::Pow(FMath::Min(SpeedN, 1.2f), 1.3f) * 0.45f;
		}
		// --- wipers: the motor's whine while they move, the blades' swish over wet glass (a dry
		// screen makes them judder and squeak), a soft thunk at each end of the stroke.
		{
			const float Prev = sWiper;
			sWiper += (1.f - FMath::Exp(-Dt / 0.03f)) * (tWiper - sWiper);
			const float Vel = (sWiper - Prev) / Dt;
			if ((Vel > 0.05f && WiperVel < -0.05f) || (Vel < -0.05f && WiperVel > 0.05f) || (Prev > 0.004f && sWiper <= 0.004f && WiperVel < -0.05f))
			{
				WiperThunk = 1.f;
			}
			if (FMath::Abs(Vel) > 0.05f) WiperVel = Vel;
			else if (sWiper < 0.002f) WiperVel = 0.f;
			const float Move = FMath::Clamp(FMath::Abs(Vel) / 2.f, 0.f, 1.f);
			WiperMotorPh += (95.f + 25.f * Move) * Dt;
			WiperMotorPh -= FMath::FloorToFloat(WiperMotorPh);
			const float Motor = (FMath::Sin(2.f * PI * WiperMotorPh) + 0.4f * FMath::Sin(6.f * PI * WiperMotorPh)) * Move * 0.012f;
			const float Swish = (Lp(LpSwish, W, 3200.f) - Lp(LpSwishB, W, 900.f)) * Move * (1.f - sWiperDry) * 0.10f;
			WiperSqueakPh += (1250.f + 300.f * FMath::Sin(2.f * PI * sWiper * 3.f)) * Dt;
			WiperSqueakPh -= FMath::FloorToFloat(WiperSqueakPh);
			const float Judder = FMath::Fmod(sWiper * 40.f, 1.f) < 0.5f ? 1.f : 0.35f;
			const float BladeSqueak = FMath::Sin(2.f * PI * WiperSqueakPh) * Move * sWiperDry * Judder * 0.02f;
			WiperThunk *= 1.f - Dt / 0.05f;
			const float Thunk = Lp(LpThunk, W, 260.f) * FMath::Max(WiperThunk, 0.f) * 0.9f;
			Rain += Motor + Swish + BladeSqueak + Thunk;
		}

		// --- crickets: three quick chirps, then a pause
		CricketTimer += Dt;
		float Cricket = 0.f;
		if (CricketTimer > CricketNext)
		{
			const float T = CricketTimer - CricketNext;
			if (T < 0.21f)
			{
				const float Gate = FMath::Fmod(T, 0.07f) < 0.04f ? 1.f : 0.f;
				CricketPhase += 4600.f * Dt;
				CricketPhase -= FMath::FloorToFloat(CricketPhase);
				Cricket = FMath::Sin(2.f * PI * CricketPhase) * Gate;
			}
			else
			{
				CricketTimer = 0.f;
				CricketNext = 0.5f + 0.6f * (Noise() * 0.5f + 0.5f);
			}
		}
		Cricket *= sCrickets * (0.25f + 0.75f * sWindow) * 0.05f;

		// --- impact thud
		ImpactEnv *= FMath::Exp(-Dt / 0.22f);
		const float Impact = Lp(LpImpact, W, 180.f) * 7.f * ImpactEnv * ImpactAmp;

		// --- the car radio
		sRadioSignal += K * (tRadioSignal - sRadioSignal);
		const float RadioOut = Radio.Render(tStation, sRadioSignal, sSpeed, Time) * tRadioVolume;
		if (RadioTap) RadioTap->Add(RadioOut);

		// World mix, muffled by fatigue and faded by microsleeps/naps.
		float World = Eng + Road + Wind + Rum + Heater + Cricket + Impact + Rain + RadioOut;
		const float MuffleCut = FMath::Lerp(16000.f, 700.f, FMath::Clamp(sMuffle, 0.f, 1.f)) * FMath::Lerp(1.f, 0.15f, sSlow);
		World = Lp(LpMuffleB, Lp(LpMuffleA, World, MuffleCut), MuffleCut);
		World *= sWorld;

		// --- ringing (not muffled): two high partials with slow beating
		RingPhaseA += 4100.f * Dt; RingPhaseA -= FMath::FloorToFloat(RingPhaseA);
		RingPhaseB += 4106.f * Dt; RingPhaseB -= FMath::FloorToFloat(RingPhaseB);
		RingPhaseC += 6300.f * Dt; RingPhaseC -= FMath::FloorToFloat(RingPhaseC);
		const float Ring = (0.5f * FMath::Sin(2.f * PI * RingPhaseA) + 0.4f * FMath::Sin(2.f * PI * RingPhaseB) + 0.2f * FMath::Sin(2.f * PI * RingPhaseC)) * sRing * 0.10f;

		// --- soft phone alarm: two short beeps, then a pause
		float AlarmOut = 0.f;
		if (sAlarm > 0.001f)
		{
			const float T = float(FMath::Fmod(Time, 1.2));
			const bool bOn = (T < 0.14f) || (T > 0.24f && T < 0.38f);
			AlarmPhase += (T < 0.2f ? 880.f : 1320.f) * Dt;
			AlarmPhase -= FMath::FloorToFloat(AlarmPhase);
			AlarmOut = FMath::Sin(2.f * PI * AlarmPhase) * (bOn ? 1.f : 0.f) * sAlarm * 0.12f;
		}

		// --- perception slips: knocks on the roof, a whisper, the alarm you think you heard.
		// Knocks and the whisper aren't muffled with the world: they seem close, inside the car.
		if (KnocksLeft > 0)
		{
			KnockTimer -= Dt;
			if (KnockTimer <= 0.f)
			{
				KnockEnv = 1.f;
				KnockClick = 1.f;
				KnocksLeft--;
				KnockTimer = 0.55f + 0.12f * Noise();
			}
		}
		float Knock = 0.f;
		if (KnockEnv > 0.0005f)
		{
			KnockEnv *= FMath::Exp(-Dt / 0.07f);
			KnockClick *= FMath::Exp(-Dt / 0.006f);
			KnockPhaseA += 165.f * Dt; KnockPhaseA -= FMath::FloorToFloat(KnockPhaseA);
			KnockPhaseB += 420.f * Dt; KnockPhaseB -= FMath::FloorToFloat(KnockPhaseB);
			Knock = (FMath::Sin(2.f * PI * KnockPhaseA) + 0.4f * FMath::Sin(2.f * PI * KnockPhaseB)) * KnockEnv * 0.32f
				+ Lp(LpKnock, Noise(), 1800.f) * KnockClick * 0.9f;
		}

		sWhisper += (tWhisper > sWhisper ? K * 0.1f : KFast) * (tWhisper - sWhisper);   // creeps in, stops dead
		float WhisperOut = 0.f;
		if (sWhisper > 0.001f)
		{
			SylTimer += Dt;
			const bool bInSyl = SylTimer < SylLen;
			if (SylTimer > SylLen + SylGap)
			{
				// Next syllable: a vowel-ish pair of formants, or a hiss; a pause between phrases.
				static const float Formants[5][2] = {{700.f, 1150.f}, {400.f, 2100.f}, {520.f, 900.f}, {320.f, 2500.f}, {600.f, 1700.f}};
				const int32 Pick = FMath::Clamp(int32((Noise() * 0.5f + 0.5f) * 5.f), 0, 4);
				SylF1 = Formants[Pick][0]; SylF2 = Formants[Pick][1];
				bSylFricative = Noise() > 0.55f;
				SylTimer = 0.f;
				SylLen = 0.11f + 0.14f * (Noise() * 0.5f + 0.5f);
				if (--SylLeft <= 0)
				{
					SylLeft = 3 + int32((Noise() * 0.5f + 0.5f) * 5.f);
					SylGap = 0.7f + 0.6f * (Noise() * 0.5f + 0.5f);
				}
				else
				{
					SylGap = 0.04f + 0.12f * (Noise() * 0.5f + 0.5f);
				}
			}
			float Env = 0.f;
			if (bInSyl)
			{
				const float S = FMath::Sin(PI * SylTimer / SylLen);
				Env = S * S;
			}
			const float N = Noise();
			// Two resonant state-variable band-passes on the breath noise.
			auto Svf = [this](float& Low, float& Band, float In, float Fc)
			{
				const float F = 2.f * FMath::Sin(PI * FMath::Min(Fc, SR * 0.2f) / SR);
				Low += F * Band;
				const float High = In - Low - 0.18f * Band;
				Band += F * High;
				return Band;
			};
			const float Voice = Svf(SvfLow1, SvfBand1, N, SylF1) * 0.6f + Svf(SvfLow2, SvfBand2, N, SylF2) * 0.45f;
			const float Hiss = N - Lp(LpHiss, N, 3800.f);
			WhisperOut = (bSylFricative ? Hiss * 0.5f : Voice * 0.12f) * Env * sWhisper * 0.35f;
		}

		float PhantomAlarm = 0.f;
		if (PhantomAlarmTimer > 0.f)
		{
			PhantomAlarmTimer -= Dt;
			const float T = float(FMath::Fmod(Time, 1.2));
			const bool bOn = (T < 0.14f) || (T > 0.24f && T < 0.38f);
			AlarmPhase += (T < 0.2f ? 880.f : 1320.f) * Dt;
			AlarmPhase -= FMath::FloorToFloat(AlarmPhase);
			PhantomAlarm = FMath::Sin(2.f * PI * AlarmPhase) * (bOn ? 1.f : 0.f) * 0.035f * FMath::Min(1.f, PhantomAlarmTimer);
		}

		// The heartbeat, felt as much as heard: two low thumps that drop in pitch, then a rest.
		sHeart += K * 0.2f * (tHeart - sHeart);
		float Heart = 0.f;
		HeartClock += Dt;
		if (HeartClock >= HeartPeriod)
		{
			HeartClock = 0.f;
			HeartPeriod = 60.f / tHeartRate * (1.f + 0.03f * Noise());
			DubDelay = FMath::Clamp(0.32f * HeartPeriod, 0.17f, 0.32f);
			if (bSkipNext)
			{
				bSkipNext = false;   // the missed beat: silence, then a hard one
				BeatAmp = 1.5f;
			}
			else
			{
				LubT = 0.f;
				DubT = -DubDelay;
				bSkipNext = (Noise() * 0.5f + 0.5f) < tHeartSkip;
				if (!bSkipNext) BeatAmp = FMath::Max(1.f, BeatAmp * 0.8f);
			}
		}
		if (sHeart > 0.0005f)
		{
			LubT += Dt;
			DubT += Dt;
			if (LubT < 0.3f)
			{
				LubPhase += (48.f + 34.f * FMath::Exp(-LubT / 0.03f)) * Dt;
				LubPhase -= FMath::FloorToFloat(LubPhase);
				const float E = FMath::Exp(-LubT / 0.065f) * FMath::Min(1.f, LubT / 0.004f);
				Heart += (FMath::Sin(2.f * PI * LubPhase) + 0.35f * FMath::Sin(4.f * PI * LubPhase)) * E * BeatAmp;
			}
			if (DubT >= 0.f && DubT < 0.25f)
			{
				DubPhase += (58.f + 30.f * FMath::Exp(-DubT / 0.025f)) * Dt;
				DubPhase -= FMath::FloorToFloat(DubPhase);
				const float E = FMath::Exp(-DubT / 0.05f) * FMath::Min(1.f, DubT / 0.004f);
				Heart += (FMath::Sin(2.f * PI * DubPhase) + 0.35f * FMath::Sin(4.f * PI * DubPhase)) * E * 0.62f * BeatAmp;
			}
			Heart = Lp(LpHeart, Heart, 260.f) * sHeart * 0.4f;
		}

		// The driver's own breath: a yawn (in, a voiced "aah", out) or a gasp. Heard from inside the
		// head, so it sits just under the engine rather than far behind it.
		float BreathOut = 0.f;
		if (BreathKind >= 0)
		{
			BreathT += Dt;
			const float N = Noise();
			auto Svf = [this](float& Low, float& Band, float In, float Fc, float Damp)
			{
				const float F = 2.f * FMath::Sin(PI * FMath::Min(Fc, SR * 0.2f) / SR);
				Low += F * Band;
				const float High = In - Low - Damp * Band;
				Band += F * High;
				return Band;
			};
			if (BreathKind == 0)
			{
				const float T = BreathT;
				if (T < 1.5f)            // the long breath in
				{
					const float E = FMath::Sin(PI * 0.5f * T / 1.5f);
					BreathOut = Svf(BrLow1, BrBand1, N, 500.f + 600.f * T / 1.5f, 0.5f) * E * 0.3f;
				}
				else if (T < 2.7f)       // "aah", the jaw wide
				{
					const float U = (T - 1.5f) / 1.2f;
					BreathPhase += (135.f - 25.f * U) * Dt;
					BreathPhase -= FMath::FloorToFloat(BreathPhase);
					const float Glottal = 2.f * BreathPhase - 1.f + 0.4f * N;
					const float E = FMath::Sin(PI * U);
					BreathOut = (Svf(BrLow1, BrBand1, Glottal, 750.f, 0.25f) * 0.6f + Svf(BrLow2, BrBand2, Glottal, 1150.f, 0.25f) * 0.4f) * E * 0.19f;
				}
				else if (T < 3.6f)       // and out
				{
					const float U = (T - 2.7f) / 0.9f;
					BreathOut = Svf(BrLow1, BrBand1, N, 650.f - 250.f * U, 0.6f) * (1.f - U) * 0.2f;
				}
				else
				{
					BreathKind = -1;
				}
			}
			else
			{
				const float T = BreathT;
				if (T < 0.45f)
				{
					const float E = FMath::Min(1.f, T / 0.02f) * FMath::Exp(-T / 0.2f);
					BreathOut = Svf(BrLow1, BrBand1, N, 1500.f + 1100.f * T / 0.45f, 0.45f) * E * 0.42f;
				}
				else
				{
					BreathKind = -1;
				}
			}
		}

		const float Mix = World + Ring + AlarmOut + Knock + WhisperOut + PhantomAlarm + Heart + BreathOut;
		Out[I] = FMath::Clamp(FMath::Tanh(Mix * 1.3f) * 0.8f, -1.f, 1.f);
		Time += Dt;
	}
	return NumSamples;
}
