// Small Hours prototype - procedural in-car audio.
// The prototype has no audio assets, so everything you hear is synthesised here: engine drone,
// tyre and road noise per surface, wind (much louder with the window down), rumble strip buzz,
// heater fan, crickets, the phone alarm after a nap, impact thuds and the post-crash ringing.
// A master low-pass muffles the world as fatigue rises (outline 6.7 "audio dulling").
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "SHRadio.h"
#include <atomic>
#include "SHEngineSynth.generated.h"

UCLASS(ClassGroup = (SmallHours), meta = (BlueprintSpawnableComponent))
class SMALLHOURS_API USHEngineSynth : public USynthComponent
{
	GENERATED_BODY()

public:
	USHEngineSynth(const FObjectInitializer& ObjectInitializer);

	// Game-thread setters (read on the audio thread).
	std::atomic<float> Rpm{800.f};
	std::atomic<float> Throttle{0.f};
	std::atomic<float> SpeedKmh{0.f};
	std::atomic<int32> Surface{0};        // ESHSurface
	std::atomic<float> Rumble{0.f};       // 0..1 on the rumble strip
	std::atomic<float> Squeal{0.f};       // 0..1 tyres sliding on tarmac
	std::atomic<float> EngineOn{1.f};
	std::atomic<float> WindowOpen{0.f};
	std::atomic<float> HeaterOn{1.f};
	std::atomic<float> WorldGain{1.f};    // fades for microsleep / nap
	std::atomic<float> Muffle{0.f};       // 0..1 fatigue low-pass
	std::atomic<float> SlowMo{0.f};       // 0..1 crash slow-down (pitch drop)
	std::atomic<float> Ringing{0.f};      // 0..1 tinnitus
	std::atomic<float> RingingVolume{1.f};// accessibility slider
	std::atomic<float> Alarm{0.f};        // 0/1 phone alarm
	std::atomic<float> Crickets{0.f};     // 0..1
	std::atomic<float> RainOnRoof{0.f};   // 0..1 (nap ambience)
	std::atomic<float> WeatherRain{0.f};  // 0..1 rain falling on the car
	std::atomic<float> RoadWet{0.f};      // 0..1 standing water on the road (tyre hiss)
	std::atomic<float> WiperPos{0.f};     // 0 parked .. 1 top of the sweep
	std::atomic<float> WiperDry{0.f};     // 0..1 the blades drag on a dry screen
	std::atomic<float> TrafficLevel{0.f}; // 0..1 a car going the other way, by how close it is
	std::atomic<float> TrafficPitch{1.f}; // its Doppler shift
	std::atomic<float> Horn{0.f};         // 0/1 its horn

	std::atomic<float> Whisper{0.f};      // 0..1 an indistinct whisper (perception slip)
	std::atomic<float> Heartbeat{0.f};    // 0..1 the driver's own heartbeat (fatigue symptom)
	std::atomic<float> HeartRate{60.f};   // bpm
	std::atomic<float> HeartSkip{0.f};    // chance of a skipped beat
	std::atomic<int32> RadioStation{-1};  // -1 off
	std::atomic<float> RadioSignal{0.f};  // 0..1 reception
	std::atomic<float> RadioVolume{0.8f};

	/** One-shot low thud (impacts, snapping awake). */
	void TriggerImpact(float Strength);
	/** Slow knocks on the roof (perception slip). */
	void TriggerKnocks(int32 Count);
	/** The phone alarm, faint, as if remembered (perception slip). */
	void TriggerPhantomAlarm();
	/** The driver's breath: 0 = a yawn, 1 = a sharp gasp (snapping awake). */
	void TriggerBreath(int32 Type);
	/** Recording: render the next samples here instead of to the audio device (stop the component first). */
	int32 RenderOffline(float* Out, int32 NumSamples) { return OnGenerateAudio(Out, NumSamples); }
	float GetSampleRate() const { return SR; }
	/** Recording: also collect the radio on its own here (offline rendering only). */
	TArray<float>* RadioTap = nullptr;

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	std::atomic<int32> KnockCounter{0};
	std::atomic<int32> KnockCount{3};
	std::atomic<int32> PhantomAlarmCounter{0};
	int32 SeenKnocks = 0, SeenPhantomAlarms = 0;
	int32 KnocksLeft = 0;
	float KnockTimer = 0.f, KnockEnv = 0.f, KnockClick = 0.f, KnockPhaseA = 0.f, KnockPhaseB = 0.f, LpKnock = 0.f;
	float PhantomAlarmTimer = 0.f;
	// Heartbeat: a low "lub-dub", two pitched thumps.
	std::atomic<int32> BreathCounter{0};
	std::atomic<int32> BreathType{0};
	int32 SeenBreaths = 0;
	float sHeart = 0.f, HeartClock = 10.f, HeartPeriod = 1.f, LubT = 10.f, DubT = 10.f, DubDelay = 0.3f, BeatAmp = 1.f;
	float LubPhase = 0.f, DubPhase = 0.f, LpHeart = 0.f;
	bool bSkipNext = false;
	// Breath: noise through moving formants, with a voiced middle for a yawn.
	int32 BreathKind = -1;
	float BreathT = 0.f, BreathPhase = 0.f;
	float BrLow1 = 0.f, BrBand1 = 0.f, BrLow2 = 0.f, BrBand2 = 0.f;
	// Whisper: noise through two formant filters, in syllables and phrases.
	float sWhisper = 0.f;
	float SylTimer = 0.f, SylLen = 0.2f, SylGap = 0.1f, SylF1 = 700.f, SylF2 = 1200.f;
	int32 SylLeft = 4;
	bool bSylFricative = false;
	float SvfLow1 = 0.f, SvfBand1 = 0.f, SvfLow2 = 0.f, SvfBand2 = 0.f, LpHiss = 0.f;
	std::atomic<int32> ImpactCounter{0};
	std::atomic<float> ImpactStrength{0.f};

	// Audio-thread state
	FSHRadio Radio;
	float sRadioSignal = 0.f;
	float SR = 48000.f;
	uint32 Seed = 22222;
	int32 SeenImpacts = 0;
	float ImpactEnv = 0.f;
	float ImpactAmp = 0.f;
	double Time = 0.0;

	float EnginePhase = 0.f, EngineJitter = 1.f;
	float RumblePhase = 0.f;
	float RingPhaseA = 0.f, RingPhaseB = 0.f, RingPhaseC = 0.f;
	float AlarmPhase = 0.f;
	float CricketPhase = 0.f;
	float CricketTimer = 0.f, CricketNext = 0.8f;

	// Smoothed parameters
	float sRpm = 800.f, sThrottle = 0.f, sSpeed = 0.f, sRumble = 0.f, sEngineOn = 1.f, sWindow = 0.f, sHeater = 1.f;
	float sSqueal = 0.f, SquealPhase = 0.f, SquealWobble = 0.f, LpSquealA = 0.f, LpSquealB = 0.f, LpSquealC = 0.f;
	float sWorld = 1.f, sMuffle = 0.f, sSlow = 0.f, sRing = 0.f, sAlarm = 0.f, sCrickets = 0.f, sGravel = 0.f, sGrass = 0.f, sRain = 0.f;

	// Filter states
	float LpEngA = 0.f, LpEngB = 0.f, LpRoad = 0.f, LpRoadLow = 0.f, LpWindHi = 0.f, LpWindLo = 0.f, LpRumble = 0.f;
	float LpHeater = 0.f, LpImpact = 0.f, LpMuffleA = 0.f, LpMuffleB = 0.f, LpGravel = 0.f, LpGrass = 0.f, LpRain = 0.f;
	// Weather: rain on the roof and glass, tyres in standing water, the wipers.
	float sWeather = 0.f, sWet = 0.f, sWiper = 0.f, sWiperDry = 0.f, WiperVel = 0.f, WiperThunk = 0.f, WiperMotorPh = 0.f, WiperSqueakPh = 0.f;
	float LpDropA = 0.f, LpDropB = 0.f, LpHeavyA = 0.f, LpHeavyB = 0.f, LpWashA = 0.f, LpWashB = 0.f, LpSprayA = 0.f, LpSprayB = 0.f, LpSwish = 0.f, LpSwishB = 0.f, LpThunk = 0.f;
	float DropEnv = 0.f, DropAmp = 0.f, HeavyEnv = 0.f;
	float sTraffic = 0.f, sTrafficPitch = 1.f, sHorn = 0.f, TrafficPh = 0.f, HornPhA = 0.f, HornPhB = 0.f, LpTrafEng = 0.f, LpTrafA = 0.f, LpTrafB = 0.f, LpHorn = 0.f;

	float Noise();
	float Lp(float& State, float In, float Cutoff) const;
};
