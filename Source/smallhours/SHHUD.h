// Small Hours prototype - screen layer. There is no driving HUD (outline 11): this only draws the
// fatigue overlays (tunnel vision, eyelids, microsleep black, crash white), the nap clock, the
// time card, menus, short prompts and an optional debug readout (F1).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SHHUD.generated.h"

class UTexture2D;
class ASHGameMode;
class ASHCarPawn;

UCLASS()
class SMALLHOURS_API ASHHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	void EnsureTextures();
	void DrawTunnel(float Amount);
	void DrawLids(float Amount);
	/** Fatigue symptoms: double vision and shadows under the tunnel, thoughts above it. */
	void DrawSymptomsBelow(ASHCarPawn* Car);
	void DrawThought(ASHCarPawn* Car);
	void DrawCentered(const FString& Text, float Y, UFont* Font, float Scale, const FLinearColor& Color);
	void DrawTimeCard(ASHGameMode* GM, float Alpha);
	void DrawMenu(ASHGameMode* GM, float Y, const FLinearColor& Color, const FLinearColor& Selected);
	void DrawIntro(ASHGameMode* GM);
	/** Story mode: the chapter's title card, the names of places along the road, the finish card. */
	void DrawStoryIntro(ASHGameMode* GM);
	void DrawPlaceCaption(ASHGameMode* GM);
	void DrawStoryEnd(ASHGameMode* GM);
	void DrawDebug(ASHGameMode* GM);

	UPROPERTY() TObjectPtr<UTexture2D> TunnelTex;
	UPROPERTY() TObjectPtr<UTexture2D> LidTex;
	UPROPERTY() TObjectPtr<UTexture2D> ShadowTex;
	float S = 1.f;   // UI scale
};
