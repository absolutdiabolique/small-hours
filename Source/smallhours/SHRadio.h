// Small Hours prototype - the car radio (outline 11: "late-night stations that fade in and out with
// distance, and die completely in the mountains").
// The prototype has no audio assets, so the three stations are synthesised here, one sample at a
// time on the audio thread, and so is what weak FM reception does to them: hiss, a duller sound,
// the flutter of multipath as the car moves, and dropping out to static.
//   94.2  Overnight      slow ambient electric piano, a new track (key, tempo) every few minutes
//   97.6  Late jazz      a trio: walking bass, brushes and ride, piano comping and solo lines
//   103.1 Night talk     a phone-in: a host and callers, murmured, never quite clear enough to follow
// Each station runs on its own broadcast clock, so tuning away and back finds it further on.
#pragma once

#include "CoreMinimal.h"

class FSHRadio
{
public:
	static constexpr int32 NumStations = 3;
	static const TCHAR* Frequency(int32 Station);
	/** How much a station keeps a driver's mind busy (talk more than music), for the fatigue model. */
	static float Stimulation(int32 Station);

	void Init(float InSampleRate, uint32 InSeed);
	/** Station -1 is off. Signal 0..1 (reception), speed in km/h (multipath flutter), Time in seconds. */
	float Render(int32 Station, float Signal, float SpeedKmh, double Time);
	/** Turning the dial: a moment of static and heterodyne whistle. */
	void Tune() { TuneT = 0.f; }

private:
	float SR = 48000.f;
	float Dt = 1.f / 48000.f;
	uint32 Seed = 1;
	int32 LastStation = -2;
	float TuneT = 10.f;

	float Rand();          // -1..1
	static float Hash(int32 A, int32 B, int32 C);   // 0..1, deterministic: the stations are "composed"
	static float NoteHz(float Midi) { return 440.f * FMath::Pow(2.f, (Midi - 69.f) / 12.f); }

	// --- voices shared by the music stations
	struct FKeyVoice   // two-operator FM electric piano / piano
	{
		float Hz = 0.f, T = 10.f, Vel = 0.f, Decay = 1.f, Bright = 1.f, Ratio = 1.f;
		float PhC = 0.f, PhM = 0.f, PhT = 0.f;
	};
	FKeyVoice Keys[12];
	int32 NextKey = 0;
	void PlayKey(float Midi, float Vel, float Decay, float Bright, float Ratio, float Delay);
	float KeysOut(float Wow);
	struct FPending { float Midi, Vel, Decay, Bright, Ratio, Wait; bool bLive = false; };
	FPending Pending[16];

	// --- 94.2 Overnight
	int32 AmbTick = -1;
	float AmbMelody = 0.f;          // last melody degree
	float PadHz[2][3] = {}, PadPh[2][3][2] = {}, PadAmp[2] = {0.f, 0.f};
	int32 PadSet = 0;
	float BassHz = 55.f, BassT = 10.f, BassPh = 0.f, BassVel = 0.f;
	float LpPadA = 0.f, LpPadB = 0.f, TremPh = 0.f;
	float RenderAmbient(double Time);

	// --- 97.6 Late jazz
	int32 JazzTick = -1;
	float WalkHz = 55.f, WalkT = 10.f, WalkPh = 0.f;
	float RideT = 10.f, RideVel = 0.f, RidePh[6] = {};
	float BrushT = 10.f, LpBrush = 0.f, HpBrush = 0.f, LpSweep = 0.f, LpRideN = 0.f;
	float SoloDeg = 0.f;
	float RenderJazz(double Time);

	// --- 103.1 Night talk
	struct FFormant { float Low = 0.f, Band = 0.f; };
	FFormant Form[3];
	float VoicePh = 0.f, LpGlot = 0.f, LpFric = 0.f, HpPhoneLo = 0.f, LpPhone = 0.f;
	float F0 = 110.f, F0Target = 110.f;
	float Fc[3] = {500.f, 1500.f, 2500.f}, FcTarget[3] = {500.f, 1500.f, 2500.f};
	float SylT = 0.f, SylLen = 0.2f, Onset = 0.f, PauseLeft = 0.5f;
	int32 SylInPhrase = 0, PhraseLen = 8, PhrasesLeft = 3, Speaker = 0, PhraseIndex = 0;
	bool bQuestion = false, bStressed = false, bFricative = false;
	float RenderTalk();
	void NextSyllable();

	// --- reception and the car's speaker
	float LpRxA = 0.f, LpRxB = 0.f, HpRx = 0.f, LpHiss = 0.f, LpHissLo = 0.f, FlutterPh = 0.f, FlutterJit = 0.f;
	float LpSpkLo = 0.f, LpSpkHi = 0.f, WhistlePh = 0.f, PopEnv = 0.f;
	float Lp1(float& State, float In, float Cutoff) const;
};
