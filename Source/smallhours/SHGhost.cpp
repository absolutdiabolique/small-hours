#include "SHGhost.h"

#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SHAssets.h"

namespace
{
	constexpr uint32 GhostMagic = 0x31474853;   // "SHG1"
	constexpr float SampleStep = 0.1f;
	const FLinearColor LampRed(12.f, 0.25f, 0.08f);

	FString GhostPath()
	{
		return FPaths::ProjectSavedDir() / TEXT("SmallHours") / TEXT("BestRun.bin");
	}

	float Smooth(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / (B - A), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}
}

ASHGhost::ASHGhost()
{
	PrimaryActorTick.bCanEverTick = false;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;

	// A faint red wash on the road behind it, and its headlights on the road ahead: you see a car
	// coming round the bends before you see the car.
	Glow = CreateDefaultSubobject<UPointLightComponent>(TEXT("Glow"));
	Glow->SetupAttachment(Root);
	Glow->SetRelativeLocation(FVector(-270.f, 0.f, 60.f));
	Glow->SetIntensityUnits(ELightUnits::Candelas);
	Glow->SetIntensity(6.f);
	Glow->SetLightColor(FLinearColor(1.f, 0.05f, 0.02f));
	Glow->SetAttenuationRadius(900.f);
	Glow->SetCastShadows(false);

	Beam = CreateDefaultSubobject<USpotLightComponent>(TEXT("Beam"));
	Beam->SetupAttachment(Root);
	Beam->SetRelativeLocation(FVector(228.f, 0.f, 68.f));
	Beam->SetRelativeRotation(FRotator(-3.f, 0.f, 0.f));
	Beam->SetIntensityUnits(ELightUnits::Candelas);
	Beam->SetIntensity(9000.f);
	Beam->SetLightColor(FLinearColor(1.f, 0.93f, 0.8f));
	Beam->SetInnerConeAngle(12.f);
	Beam->SetOuterConeAngle(32.f);
	Beam->SetAttenuationRadius(9000.f);
	Beam->SetCastShadows(false);
}

void ASHGhost::BeginPlay()
{
	Super::BeginPlay();
	LampMID = SHAssets::Lamp(this, LampRed);
	for (float Y : {-58.f, 58.f})
	{
		UStaticMeshComponent* Lamp = SHAssets::AddShape(this, Root, SHAssets::Cube(), LampMID, FVector(-232.f, Y, 74.f), FVector(4.f, 26.f, 11.f));
		Lamp->SetCastShadow(false);
		(Y < 0.f ? LampL : LampR) = Lamp;
	}
	Load();
	SetActorHiddenInGame(true);
}

void ASHGhost::ResetRecording()
{
	Current.Reset();
}

void ASHGhost::Record(float RunTime, const FVector& Location, float Yaw)
{
	if (Current.Num() > 0 && RunTime < Current.Last().Time + SampleStep) return;
	FSHGhostSample S;
	S.Time = RunTime;
	S.Location = FVector3f(Location);
	S.Yaw = Yaw;
	Current.Add(S);
}

void ASHGhost::TruncateRecording(float CheckpointRunTime)
{
	while (Current.Num() > 0 && Current.Last().Time > CheckpointRunTime) Current.Pop(EAllowShrinking::No);
}

bool ASHGhost::FinishRun(float RunTime)
{
	if (Current.Num() < 20 || (BestTime > 0.f && RunTime >= BestTime)) return false;
	Best = Current;
	BestTime = RunTime;
	Save();
	return true;
}

void ASHGhost::UseRecordingAsBest(float Lead)
{
	Best.Reset();
	for (const FSHGhostSample& S : Current)
	{
		if (S.Time - Lead < 0.f) continue;
		FSHGhostSample T = S;
		T.Time -= Lead;
		Best.Add(T);
	}
	BestTime = Best.Num() ? Best.Last().Time : 0.f;
}

bool ASHGhost::Sample(float T, FVector& OutLoc, float& OutYaw) const
{
	if (Best.Num() < 2 || T < Best[0].Time || T > Best.Last().Time) return false;
	int32 Lo = 0, Hi = Best.Num() - 1;
	while (Hi - Lo > 1)
	{
		const int32 Mid = (Lo + Hi) / 2;
		if (Best[Mid].Time <= T) Lo = Mid; else Hi = Mid;
	}
	const FSHGhostSample& A = Best[Lo];
	const FSHGhostSample& B = Best[Hi];
	const float U = B.Time > A.Time ? FMath::Clamp((T - A.Time) / (B.Time - A.Time), 0.f, 1.f) : 0.f;
	OutLoc = FVector(FMath::Lerp(A.Location, B.Location, U));
	OutYaw = A.Yaw + FMath::FindDeltaAngleDegrees(A.Yaw, B.Yaw) * U;
	return true;
}

void ASHGhost::UpdateGhost(float RunTime, const FVector& PlayerLocation, const FVector& PlayerForward, bool bEnabled)
{
	ShownDistance = -1.f;
	FVector Loc;
	float Yaw;
	if (!bEnabled || !Sample(RunTime, Loc, Yaw))
	{
		SetActorHiddenInGame(true);
		return;
	}
	SetActorLocationAndRotation(Loc, FRotator(0.f, Yaw, 0.f));

	// Only ever a car ahead: it fades as you close on it and is gone once you draw level.
	const FVector To = Loc - PlayerLocation;
	const float Dist = To.Size();
	const float Ahead = FVector::DotProduct(To, PlayerForward);
	const float Fade = Smooth(700.f, 1800.f, Dist) * Smooth(200.f, 600.f, Ahead);
	if (Fade < 0.01f)
	{
		SetActorHiddenInGame(true);
		return;
	}
	SetActorHiddenInGame(false);
	ShownDistance = Dist;

	// Brake lights when the best run slowed for a bend.
	FVector LocA, LocB;
	float YawA, YawB;
	float Decel = 0.f;
	if (Sample(RunTime - 0.6f, LocA, YawA) && Sample(RunTime - 0.3f, LocB, YawB))
	{
		const float V1 = FVector::Dist(LocA, LocB) / 0.3f, V2 = FVector::Dist(LocB, Loc) / 0.3f;   // cm/s
		Decel = (V1 - V2) / 0.3f / 100.f;                                                           // m/s^2
	}
	Brake = FMath::FInterpTo(Brake, Decel > 2.f ? 1.f : 0.f, FApp::GetDeltaTime(), 8.f);
	if (LampMID) LampMID->SetVectorParameterValue(TEXT("Color"), LampRed * (1.f + 2.f * Brake) * Fade);
	Glow->SetIntensity(6.f * (1.f + 2.f * Brake) * Fade);
	Beam->SetIntensity(9000.f * Fade);
}

bool ASHGhost::Load()
{
	TArray<uint8> Bytes;
	if (!FPaths::FileExists(GhostPath()) || !FFileHelper::LoadFileToArray(Bytes, *GhostPath()) || Bytes.Num() < 12) return false;   // no best run yet
	uint32 Magic = 0;
	int32 Count = 0;
	float Time = 0.f;
	FMemory::Memcpy(&Magic, Bytes.GetData(), 4);
	FMemory::Memcpy(&Time, Bytes.GetData() + 4, 4);
	FMemory::Memcpy(&Count, Bytes.GetData() + 8, 4);
	if (Magic != GhostMagic || Count < 2 || Bytes.Num() != 12 + Count * int32(sizeof(FSHGhostSample))) return false;
	Best.SetNumUninitialized(Count);
	FMemory::Memcpy(Best.GetData(), Bytes.GetData() + 12, Count * sizeof(FSHGhostSample));
	BestTime = Time;
	UE_LOG(LogTemp, Log, TEXT("SmallHours ghost: best run %.1f s, %d samples"), BestTime, Count);
	return true;
}

void ASHGhost::Save() const
{
	TArray<uint8> Bytes;
	const int32 Count = Best.Num();
	Bytes.SetNumUninitialized(12 + Count * sizeof(FSHGhostSample));
	FMemory::Memcpy(Bytes.GetData(), &GhostMagic, 4);
	FMemory::Memcpy(Bytes.GetData() + 4, &BestTime, 4);
	FMemory::Memcpy(Bytes.GetData() + 8, &Count, 4);
	FMemory::Memcpy(Bytes.GetData() + 12, Best.GetData(), Count * sizeof(FSHGhostSample));
	FFileHelper::SaveArrayToFile(Bytes, *GhostPath());
	UE_LOG(LogTemp, Log, TEXT("SmallHours ghost: saved best run %.1f s"), BestTime);
}
