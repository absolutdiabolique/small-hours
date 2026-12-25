// Small Hours prototype - input. Keys and gamepad are polled directly so the prototype needs no
// input assets; the controller keeps ticking while paused so the menus work.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "SHPlayerController.generated.h"

UCLASS()
class SMALLHOURS_API ASHPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	ASHPlayerController();
	virtual void BeginPlay() override;
	virtual void PlayerTick(float DeltaTime) override;
	void RunDriftTest(class ASHCarPawn* Car, class ASHGameMode* GM, float RealDt);

private:
	bool Pressed(const FKey& Key) const { return WasInputKeyJustPressed(Key); }
	bool Down(const FKey& Key) const { return IsInputKeyDown(Key); }
	float Axis(const FKey& Key) const { return GetInputAnalogKeyState(Key); }

	float StickRepeat = 0.f;
};
