#include "SHRadio.h"

namespace
{
	// A chord: the bass note and a four-note voicing (MIDI).
	struct FChord { int32 Bass; int32 V[4]; };

	// 94.2: two slow progressions around A minor / C major, transposed per track.
	const FChord AmbientProg[2][4] = {
		{{45, {55, 59, 60, 64}}, {41, {57, 60, 64, 67}}, {48, {55, 59, 62, 64}}, {43, {59, 62, 64, 69}}},   // Am9 Fmaj9 Cmaj9 G6/9
		{{38, {53, 57, 60, 64}}, {43, {53, 59, 64, 69}}, {48, {52, 55, 59, 62}}, {45, {55, 60, 62, 64}}},   // Dm9 G13 Cmaj9 Am11
	};
	const int32 Penta[5] = {57, 60, 62, 64, 67};   // A minor pentatonic

	// 97.6: Gm7 C7 Fmaj7 D7b9, one bar each. Walking tones (bass), a rootless piano voicing, and the
	// scale for the solo line (pitch classes).
	struct FJazzChord { int32 Root; int32 Tones[4]; int32 Voicing[4]; int32 Scale[7]; };
	const FJazzChord JazzProg[4] = {
		{43, {43, 46, 50, 53}, {58, 62, 65, 69}, {0, 2, 4, 5, 7, 9, 10}},
		{36, {36, 40, 43, 46}, {58, 62, 64, 69}, {0, 2, 4, 5, 7, 9, 10}},
		{41, {41, 45, 48, 52}, {57, 60, 64, 67}, {0, 2, 4, 5, 7, 9, 10}},
		{38, {38, 42, 45, 48}, {54, 57, 60, 63}, {0, 2, 3, 6, 7, 9, 10}},
	};
	int32 IntoRange(int32 Midi, int32 Lo, int32 Hi)
	{
		while (Midi < Lo) Midi += 12;
		while (Midi > Hi) Midi -= 12;
		return Midi;
	}

	// Vowel formants (Hz): a, e, i, o, u, schwa.
	const float Vowels[6][3] = {{730.f, 1090.f, 2440.f}, {530.f, 1840.f, 2480.f}, {300.f, 2200.f, 2950.f},
	                            {570.f, 840.f, 2410.f}, {320.f, 870.f, 2240.f}, {500.f, 1500.f, 2500.f}};
}

const TCHAR* FSHRadio::Frequency(int32 Station)
{
	static const TCHAR* F[NumStations] = {TEXT("94.2"), TEXT("97.6"), TEXT("103.1")};
	return (Station >= 0 && Station < NumStations) ? F[Station] : TEXT("");
}

float FSHRadio::Stimulation(int32 Station)
{
	static const float S[NumStations] = {0.1f, 0.3f, 0.55f};
	return (Station >= 0 && Station < NumStations) ? S[Station] : 0.f;
}

void FSHRadio::Init(float InSampleRate, uint32 InSeed)
{
	SR = InSampleRate;
	Dt = 1.f / SR;
	Seed = InSeed | 1u;
}

float FSHRadio::Rand()
{
	Seed ^= Seed << 13;
	Seed ^= Seed >> 17;
	Seed ^= Seed << 5;
	return float(Seed & 0xffffff) / float(0x7fffff) - 1.f;
}

float FSHRadio::Hash(int32 A, int32 B, int32 C)
{
	uint32 H = uint32(A) * 73856093u ^ uint32(B) * 19349663u ^ uint32(C) * 83492791u;
	H ^= H >> 13; H *= 0x5bd1e995u; H ^= H >> 15;
	return float(H & 0xffffffu) / float(0xffffff);
}

float FSHRadio::Lp1(float& State, float In, float Cutoff) const
{
	const float K = 1.f - FMath::Exp(-2.f * PI * FMath::Min(Cutoff, SR * 0.45f) / SR);
	State += K * (In - State);
	return State;
}

// ---------------------------------------------------------------------------------------------
// Keys: a two-operator FM voice. Ratio 1 with a decaying index is a soft electric piano (with a
// brief high "tine"); brighter and shorter, it passes for a piano through a car radio.

void FSHRadio::PlayKey(float Midi, float Vel, float Decay, float Bright, float Ratio, float Delay)
{
	if (Delay > 0.f)
	{
		for (FPending& P : Pending)
		{
			if (!P.bLive) { P.Midi = Midi; P.Vel = Vel; P.Decay = Decay; P.Bright = Bright; P.Ratio = Ratio; P.Wait = Delay; P.bLive = true; return; }
		}
		return;
	}
	// Steal the voice that has rung longest.
	int32 Best = 0;
	float BestT = -1.f;
	for (int32 I = 0; I < int32(UE_ARRAY_COUNT(Keys)); ++I)
	{
		const float Age = Keys[I].T / FMath::Max(Keys[I].Decay, 0.05f);
		if (Age > BestT) { BestT = Age; Best = I; }
	}
	FKeyVoice& V = Keys[Best];
	V.Hz = NoteHz(Midi);
	V.T = 0.f;
	V.Vel = Vel;
	V.Decay = Decay * FMath::Pow(220.f / V.Hz, 0.35f);   // low notes ring longer
	V.Bright = Bright;
	V.Ratio = Ratio;
	V.PhC = V.PhM = V.PhT = 0.f;
}

float FSHRadio::KeysOut(float Wow)
{
	for (FPending& P : Pending)
	{
		if (!P.bLive) continue;
		P.Wait -= Dt;
		if (P.Wait <= 0.f)
		{
			P.bLive = false;
			PlayKey(P.Midi, P.Vel, P.Decay, P.Bright, P.Ratio, 0.f);
		}
	}
	float Sum = 0.f;
	for (FKeyVoice& V : Keys)
	{
		if (V.T > V.Decay * 6.f) continue;
		V.T += Dt;
		const float Hz = V.Hz * Wow;
		V.PhC += Hz * Dt; V.PhC -= FMath::FloorToFloat(V.PhC);
		V.PhM += Hz * V.Ratio * Dt; V.PhM -= FMath::FloorToFloat(V.PhM);
		const float Index = V.Bright * (0.3f + 0.6f * V.Vel) * (0.25f + 1.7f * FMath::Exp(-V.T / 0.22f));
		const float Env = V.Vel * FMath::Min(1.f, V.T / 0.003f) * FMath::Exp(-V.T / V.Decay);
		float Tine = 0.f;
		if (Hz * 14.f < SR * 0.45f)
		{
			V.PhT += Hz * 14.f * Dt; V.PhT -= FMath::FloorToFloat(V.PhT);
			Tine = 0.1f * V.Bright * FMath::Exp(-V.T / 0.035f) * FMath::Sin(2.f * PI * V.PhT);
		}
		Sum += Env * (FMath::Sin(2.f * PI * V.PhC + Index * FMath::Sin(2.f * PI * V.PhM)) + Tine);
	}
	return Sum;
}

// ---------------------------------------------------------------------------------------------
// 94.2 Overnight: slow chords rolled on the electric piano, a pad, a soft bass and a sparse
// pentatonic melody. Every 3.5 minutes a new track in another key and tempo, with a breath between.

float FSHRadio::RenderAmbient(double Time)
{
	static const int32 TrackKeys[8] = {0, 5, -3, 2, -5, 3, -2, 4};
	static const float Tempos[6] = {66.f, 60.f, 70.f, 63.f, 58.f, 68.f};
	const double TrackLen = 210.0;
	const int32 Track = int32(Time / TrackLen);
	const double TrackTime = Time - Track * TrackLen;
	const float Bpm = Tempos[Track % 6];
	const int32 Key = TrackKeys[Track % 8];
	const int32 Tick = int32(TrackTime * Bpm / 60.0 * 2.0);    // eighth notes
	const float Fade = FMath::Clamp(float(TrackTime) / 1.5f, 0.f, 1.f) * FMath::Clamp(float(TrackLen - 1.2 - TrackTime) / 2.5f, 0.f, 1.f);

	if (Tick != AmbTick)
	{
		AmbTick = Tick;
		const int32 Bar = Tick / 8, Slot = Tick % 8;
		const FChord& C = AmbientProg[Track % 2][(Bar / 2) % 4];
		const bool bChordStart = Bar % 2 == 0 && Slot == 0;
		if (TrackTime < TrackLen - 6.0)
		{
			if (Slot == 0)
			{
				const float Vel = bChordStart ? 0.42f : 0.26f;
				for (int32 N = 0; N < 4; ++N)
				{
					PlayKey(float(C.V[N] + Key), Vel * (0.85f + 0.15f * Hash(Track, Tick, N)), 2.2f, 0.7f, 1.f, 0.01f + N * (0.03f + 0.02f * Hash(Track, Bar, 3)));
				}
				if (bChordStart)
				{
					BassHz = NoteHz(float(C.Bass + Key));
					BassT = 0.f;
					BassVel = 0.5f;
					PadSet ^= 1;
					PadHz[PadSet][0] = NoteHz(float(C.Bass + Key + 12));
					PadHz[PadSet][1] = NoteHz(float(C.V[1] + Key));
					PadHz[PadSet][2] = NoteHz(float(C.V[3] + Key));
				}
			}
			if (Slot == 4 && Hash(Track, Bar, 99) < 0.5f)
			{
				PlayKey(float(C.V[2] + Key), 0.17f, 1.8f, 0.6f, 1.f, 0.f);
				PlayKey(float(C.V[3] + Key), 0.15f, 1.8f, 0.6f, 1.f, 0.05f);
			}
			// The melody: a slow random walk on the pentatonic scale, thinning out every fourth phrase.
			const float P = (Slot % 2 == 0 ? 0.22f : 0.07f) * (((Bar / 4) % 4 == 3) ? 0.3f : 1.f);
			if (Hash(Track, Tick, 7) < P)
			{
				const float Step = Hash(Track, Tick, 11);
				AmbMelody = FMath::Clamp(AmbMelody + (Step < 0.35f ? -1.f : Step < 0.7f ? 1.f : Step < 0.85f ? -2.f : 2.f), 0.f, 7.f);
				const int32 D = int32(AmbMelody);
				PlayKey(float(Penta[D % 5] + 12 * (D / 5) + 12 + Key), 0.3f + 0.18f * Hash(Track, Tick, 13), 2.6f, 0.9f, 1.f, 0.02f * Hash(Track, Tick, 17));
			}
		}
	}

	const float T = float(Time);
	const float Wow = 1.f + 0.0015f * FMath::Sin(2.f * PI * 0.37f * T);
	TremPh += 4.2f * Dt; TremPh -= FMath::FloorToFloat(TremPh);
	const float KeysSig = KeysOut(Wow) * (1.f + 0.12f * FMath::Sin(2.f * PI * TremPh));

	// Pad: two sets of three detuned saw pairs, crossfading on each chord change.
	float Pad = 0.f;
	for (int32 S = 0; S < 2; ++S)
	{
		const float Target = (S == PadSet && TrackTime < TrackLen - 6.0) ? 1.f : 0.f;
		PadAmp[S] += (Target - PadAmp[S]) * Dt / 1.6f;
		if (PadAmp[S] < 0.001f) continue;
		for (int32 N = 0; N < 3; ++N)
		{
			for (int32 D = 0; D < 2; ++D)
			{
				float& Ph = PadPh[S][N][D];
				Ph += PadHz[S][N] * Wow * (D == 0 ? 0.996f : 1.004f) * Dt;
				Ph -= FMath::FloorToFloat(Ph);
				Pad += (2.f * Ph - 1.f) * PadAmp[S];
			}
		}
	}
	Pad = Lp1(LpPadB, Lp1(LpPadA, Pad, 850.f), 850.f) * 0.05f;

	BassT += Dt;
	BassPh += BassHz * Wow * Dt; BassPh -= FMath::FloorToFloat(BassPh);
	const float Bass = (FMath::Sin(2.f * PI * BassPh) + 0.3f * FMath::Sin(4.f * PI * BassPh)) * BassVel * FMath::Min(1.f, BassT / 0.02f) * FMath::Exp(-BassT / 2.5f);

	return (KeysSig * 0.32f + Pad + Bass * 0.3f) * Fade;
}

// ---------------------------------------------------------------------------------------------
// 97.6 Late jazz: a swung trio over Gm7 C7 Fmaj7 D7b9. Walking bass in quarters, the ride's
// "ding, ding-a-ding", brushes on two and four, piano comping, and solo lines in some choruses.

float FSHRadio::RenderJazz(double Time)
{
	const float Bpm = 92.f;
	const double Beats = Time * Bpm / 60.0;
	const int32 Beat = int32(Beats);
	const float InBeat = float(Beats - double(Beat));
	const int32 Tick = Beat * 2 + (InBeat >= 0.6667f ? 1 : 0);   // swung eighths

	if (Tick != JazzTick)
	{
		JazzTick = Tick;
		const int32 Bar = Beat / 4, B = Beat % 4, Off = Tick % 2;
		const FJazzChord& C = JazzProg[Bar % 4];
		const FJazzChord& Next = JazzProg[(Bar + 1) % 4];
		const int32 Chorus = Bar / 4;
		if (Off == 0)
		{
			// Walking bass.
			int32 Note;
			const float H = Hash(Bar, B, 1);
			if (B == 0) Note = C.Root;
			else if (B == 1) Note = C.Tones[H < 0.5f ? 1 : 2];
			else if (B == 2) Note = C.Tones[H < 0.4f ? 2 : (H < 0.8f ? 3 : 0)] + (H >= 0.8f ? 12 : 0);
			else Note = Next.Root + (H < 0.5f ? 1 : -1);   // a chromatic step into the next chord
			WalkHz = NoteHz(float(IntoRange(Note, 33, 52)));
			WalkT = 0.f;
			// Brushes on two and four.
			if (B == 1 || B == 3) BrushT = 0.f;
		}
		// Ride: on every beat, and the skip note after two and four.
		if (Off == 0 || B == 1 || B == 3)
		{
			RideT = 0.f;
			RideVel = Off == 1 ? 0.35f : (B == 1 || B == 3 ? 0.6f : 0.45f);
		}
		// Piano comping: one or two stabs a bar, on the Charleston beats or an anticipation.
		const float CH = Hash(Bar, Tick, 3);
		const bool bComp = (B == 0 && Off == 0 && CH < 0.45f) || (B == 1 && Off == 1 && CH < 0.6f) || (B == 3 && Off == 0 && CH < 0.3f) || (B == 2 && Off == 1 && CH < 0.25f);
		if (bComp)
		{
			for (int32 N = 0; N < 4; ++N) PlayKey(float(C.Voicing[N]), 0.2f + 0.08f * Hash(Bar, Tick, N), 1.1f, 1.35f, 1.f, N * 0.008f);
		}
		// Solo lines in some choruses: swung eighths walking the chord's scale.
		if (Hash(Chorus, 5, 5) < 0.6f && !(B == 3 && Bar % 2 == 1) && Hash(Bar, Tick, 21) < 0.78f)
		{
			int32 Notes[16];
			int32 Count = 0;
			for (int32 M = 62; M <= 79 && Count < 16; ++M)
			{
				for (int32 Pc : C.Scale) if ((M % 12) == Pc) { Notes[Count++] = M; break; }
			}
			const float Step = Hash(Bar, Tick, 23);
			SoloDeg = FMath::Clamp(SoloDeg + (Step < 0.42f ? -1.f : Step < 0.84f ? 1.f : Step < 0.92f ? -2.f : 2.f), 0.f, float(Count - 1));
			PlayKey(float(Notes[int32(SoloDeg)]), (Off == 1 ? 0.26f : 0.36f) + 0.06f * Hash(Bar, Tick, 25), 0.6f, 1.25f, 1.f, Off == 1 ? 0.012f : 0.f);
		}
	}

	// Bass: a plucked upright.
	WalkT += Dt;
	WalkPh += WalkHz * Dt; WalkPh -= FMath::FloorToFloat(WalkPh);
	const float Pluck = FMath::Min(1.f, WalkT / 0.004f) * FMath::Exp(-WalkT / 0.45f);
	const float Bass = (FMath::Sin(2.f * PI * WalkPh) + 0.45f * FMath::Sin(4.f * PI * WalkPh) + 0.15f * FMath::Sin(6.f * PI * WalkPh)) * Pluck;

	// Ride cymbal: inharmonic partials and a stick tick.
	static const float RideHz[6] = {3150.f, 4250.f, 5380.f, 6720.f, 7900.f, 9300.f};
	static const float RideAmp[6] = {1.f, 0.8f, 0.7f, 0.5f, 0.4f, 0.3f};
	RideT += Dt;
	float Ride = 0.f;
	if (RideT < 2.5f)
	{
		for (int32 I = 0; I < 6; ++I)
		{
			RidePh[I] += RideHz[I] * Dt; RidePh[I] -= FMath::FloorToFloat(RidePh[I]);
			Ride += FMath::Sin(2.f * PI * RidePh[I]) * RideAmp[I];
		}
		const float N = Rand();
		const float Tick2 = N - Lp1(LpRideN, N, 6000.f);
		Ride = (Ride * 0.25f * FMath::Exp(-RideT / 0.8f) + Tick2 * FMath::Exp(-RideT / 0.012f)) * RideVel;
	}

	// Brushes: a slap on two and four, and the circular sweep underneath.
	BrushT += Dt;
	const float BN = Rand();
	const float Band = Lp1(LpBrush, BN, 5000.f) - Lp1(HpBrush, BN, 1200.f);
	const float Slap = Band * FMath::Min(1.f, BrushT / 0.006f) * FMath::Exp(-BrushT / 0.11f);
	const float Sweep = Lp1(LpSweep, BN, 2500.f) * (0.25f + 0.75f * FMath::Square(FMath::Sin(PI * InBeat)));

	const float KeysSig = KeysOut(1.f);
	return KeysSig * 0.3f + Bass * 0.3f + Ride * 0.03f + Slap * 0.1f + Sweep * 0.03f;
}

// ---------------------------------------------------------------------------------------------
// 103.1 Night talk: a host and callers. A buzzing glottal source through three moving formants,
// syllable by syllable, with the pitch falling through each phrase (rising for a caller's
// question), fricatives, pauses and turns. Callers come down a telephone line.

void FSHRadio::NextSyllable()
{
	SylT = 0.f;
	auto R01 = [this]() { return Rand() * 0.5f + 0.5f; };
	if (++SylInPhrase >= PhraseLen)
	{
		SylInPhrase = 0;
		++PhraseIndex;
		if (--PhrasesLeft <= 0)
		{
			if (R01() < 0.7f) Speaker = 1 - Speaker;
			PhrasesLeft = Speaker == 0 ? 2 + int32(R01() * 4.f) : 1 + int32(R01() * 3.f);
			PauseLeft = 0.6f + 0.5f * R01();
		}
		else
		{
			PauseLeft = 0.22f + 0.45f * R01();
		}
		PhraseLen = 5 + int32(R01() * 10.f);
		bQuestion = Speaker == 1 && R01() < 0.35f;
	}
	const float Base = Speaker == 0 ? 112.f : 205.f;
	const float Pos = float(SylInPhrase) / float(FMath::Max(1, PhraseLen - 1));
	bStressed = R01() < 0.3f;
	float F = Base * (1.08f - 0.2f * Pos) * (bStressed ? 1.12f : 1.f);
	const bool bLast = SylInPhrase == PhraseLen - 1;
	if (bLast) F *= bQuestion ? 1.25f : 0.86f;
	F0Target = F * (1.f + 0.03f * Rand());
	SylLen = 0.11f + 0.13f * R01() + (bLast ? 0.1f : 0.f);
	const float Cons = R01();
	if (Cons < 0.35f) { Onset = 0.25f + 0.15f * R01(); bFricative = true; }
	else if (Cons < 0.6f) { Onset = 0.12f; bFricative = false; }   // a stop: a moment of silence
	else { Onset = 0.f; bFricative = false; }
	const int32 Vi = FMath::Clamp(int32(R01() * 6.f), 0, 5);
	const float Scale = Speaker == 0 ? 1.f : 1.16f;
	for (int32 I = 0; I < 3; ++I) FcTarget[I] = Vowels[Vi][I] * Scale * (0.95f + 0.1f * R01());
}

float FSHRadio::RenderTalk()
{
	float Env = 0.f, Fric = 0.f;
	if (PauseLeft > 0.f)
	{
		PauseLeft -= Dt;
		if (PauseLeft <= 0.f) NextSyllable();
	}
	else
	{
		SylT += Dt;
		if (SylT >= SylLen) NextSyllable();
		if (PauseLeft <= 0.f)
		{
			const float U = SylT / SylLen;
			if (U < Onset)
			{
				if (bFricative) Fric = FMath::Sin(PI * U / Onset);
			}
			else
			{
				const float V = (U - Onset) / FMath::Max(1.f - Onset, 0.01f);
				Env = FMath::Pow(FMath::Sin(PI * FMath::Clamp(V, 0.f, 1.f)), 0.6f) * (bStressed ? 1.f : 0.75f);
			}
		}
	}
	F0 += (F0Target - F0) * FMath::Min(1.f, Dt / 0.04f);
	for (int32 I = 0; I < 3; ++I) Fc[I] += (FcTarget[I] - Fc[I]) * FMath::Min(1.f, Dt / 0.03f);

	VoicePh += F0 * (1.f + 0.004f * Rand()) * Dt;
	VoicePh -= FMath::FloorToFloat(VoicePh);
	const float Glot = Lp1(LpGlot, 1.f - 2.f * VoicePh, 2200.f) + 0.05f * Rand();
	const float Src = Glot * Env;
	auto Svf = [this](FFormant& Fm, float In, float Hz, float Damp)
	{
		const float F = 2.f * FMath::Sin(PI * FMath::Min(Hz, SR * 0.2f) / SR);
		Fm.Low += F * Fm.Band;
		const float High = In - Fm.Low - Damp * Fm.Band;
		Fm.Band += F * High;
		return Fm.Band * Damp;
	};
	float V = Svf(Form[0], Src, Fc[0], 0.14f) + 0.6f * Svf(Form[1], Src, Fc[1], 0.11f) + 0.3f * Svf(Form[2], Src, Fc[2], 0.09f);
	const float N = Rand();
	V += (N - Lp1(LpFric, N, 3800.f)) * Fric * 0.12f;
	if (Speaker == 1)
	{
		// Down the phone line.
		V = Lp1(LpPhone, V - Lp1(HpPhoneLo, V, 380.f), 3000.f);
		V = FMath::Tanh(V * 3.f) * 0.45f;
	}
	return V * 2.2f;
}

// ---------------------------------------------------------------------------------------------
// The station through the air and the car's speakers.

float FSHRadio::Render(int32 Station, float Signal, float SpeedKmh, double Time)
{
	if (Station != LastStation)
	{
		if (Station >= 0) TuneT = 0.f;
		LastStation = Station;
		AmbTick = JazzTick = -1;
		for (FKeyVoice& K : Keys) K.T = 100.f;
		for (FPending& P : Pending) P.bLive = false;
		WalkT = RideT = BrushT = BassT = 10.f;
	}
	if (Station < 0) return 0.f;

	// Each station keeps its own broadcast clock.
	float Prog = 0.f;
	switch (Station)
	{
	case 0: Prog = RenderAmbient(Time + 1371.0); break;
	case 1: Prog = RenderJazz(Time + 845.0); break;
	default: Prog = RenderTalk(); break;
	}
	Prog = FMath::Tanh(Prog * 1.6f) * 0.7f;    // the station's own limiter

	// Weak FM: multipath flutter as the car moves through the standing waves, a duller sound,
	// rising hiss, and below a threshold the station drops out under the static.
	const float S = FMath::Clamp(Signal, 0.f, 1.f);
	const float Mps = SpeedKmh / 3.6f;
	FlutterJit += (Rand() * 0.5f - FlutterJit) * FMath::Min(1.f, Dt * 3.f);
	FlutterPh += (Mps / 3.f) * (1.f + 0.5f * FlutterJit) * Dt;
	FlutterPh -= FMath::FloorToFloat(FlutterPh);
	const float Depth = FMath::Clamp((0.8f - S) * 1.3f, 0.f, 0.95f) * FMath::Clamp(Mps / 8.f, 0.f, 1.f);
	const float Flutter = 1.f - Depth * FMath::Square(0.5f + 0.5f * FMath::Sin(2.f * PI * FlutterPh));
	const float Q = FMath::Clamp(S * Flutter, 0.f, 1.f);
	const float Audible = FMath::SmoothStep(0.06f, 0.4f, Q);
	const float Cut = FMath::Lerp(1800.f, 9000.f, FMath::Clamp(Q * 1.3f, 0.f, 1.f));
	float Out = Lp1(LpRxB, Lp1(LpRxA, Prog, Cut), Cut) * Audible;

	// FM static: broadband hiss, strongest in the presence band; out of range it is as loud as the
	// programme was.
	const float HissBand = Lp1(LpHiss, Rand(), 6500.f);
	const float Hiss = HissBand - Lp1(LpHissLo, HissBand, 700.f);
	Out += Hiss * 0.3f * FMath::Pow(1.f - Q, 1.6f);
	if (Q < 0.12f && Rand() > 0.9994f) PopEnv = 1.f;
	PopEnv *= 1.f - Dt / 0.01f;
	Out += Rand() * FMath::Max(PopEnv, 0.f) * 0.2f;

	// Turning the dial.
	if (TuneT < 0.45f)
	{
		TuneT += Dt;
		const float U = TuneT / 0.45f;
		WhistlePh += FMath::Lerp(2600.f, 300.f, U) * Dt;
		WhistlePh -= FMath::FloorToFloat(WhistlePh);
		Out = Out * U * U + (1.f - U) * (Rand() * 0.22f + 0.04f * FMath::Sin(2.f * PI * WhistlePh));
	}

	// Door speakers: no deep bass, a soft top.
	Out -= Lp1(LpSpkLo, Out, 120.f);
	return Lp1(LpSpkHi, Out, 7500.f);
}
