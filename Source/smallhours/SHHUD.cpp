#include "SHHUD.h"
#include "SHGameMode.h"
#include "SHCarPawn.h"
#include "SHRoad.h"
#include "SHFatigueComponent.h"
#include "SHTypes.h"
#include "SHAssets.h"
#include "SHSymptoms.h"
#include "SHStory.h"
#include "SHRouteRoad.h"
#include "CanvasItem.h"

#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"

namespace
{
	const FLinearColor Warm(1.f, 0.78f, 0.52f, 1.f);
	const FLinearColor WarmDim(0.75f, 0.58f, 0.40f, 1.f);
	const TCHAR* StageNames[] = {TEXT("Alert"), TEXT("Tired"), TEXT("Drowsy"), TEXT("Exhausted"), TEXT("Critical")};
	const TCHAR* SurfaceNames[] = {TEXT("asphalt"), TEXT("rumble"), TEXT("gravel"), TEXT("grass")};
}

void ASHHUD::EnsureTextures()
{
	if (!TunnelTex)
	{
		const int32 N = 256;
		TArray<uint8> Data;
		Data.SetNumZeroed(N * N * 4);
		for (int32 Y = 0; Y < N; ++Y)
		{
			for (int32 X = 0; X < N; ++X)
			{
				const float DX = (X + 0.5f) / N * 2.f - 1.f;
				const float DY = (Y + 0.5f) / N * 2.f - 1.f;
				const float R = FMath::Sqrt(DX * DX + DY * DY);
				float T = FMath::Clamp((R - 0.30f) / 0.70f, 0.f, 1.f);
				T = T * T * (3.f - 2.f * T);
				const float A = R >= 1.f ? 1.f : FMath::Pow(T, 1.2f);
				Data[(Y * N + X) * 4 + 3] = uint8(FMath::Clamp(A, 0.f, 1.f) * 255.f);   // BGRA, black
			}
		}
		TunnelTex = SHAssets::MakeTexture(N, N, Data, false, TEXT("SHTunnel"));
	}
	if (!LidTex)
	{
		const int32 N = 64;
		TArray<uint8> Data;
		Data.SetNumZeroed(4 * N * 4);
		for (int32 Y = 0; Y < N; ++Y)
		{
			float T = 1.f - (Y + 0.5f) / N;
			T = T * T * (3.f - 2.f * T);
			for (int32 X = 0; X < 4; ++X) Data[(Y * 4 + X) * 4 + 3] = uint8(T * 255.f);
		}
		LidTex = SHAssets::MakeTexture(4, N, Data, false, TEXT("SHLid"));
	}
	if (!ShadowTex)
	{
		// A tall soft dark shape, narrower at the top: could be someone, could be nothing.
		const int32 NX = 64, NY = 160;
		TArray<uint8> Data;
		Data.SetNumZeroed(NX * NY * 4);
		for (int32 Y = 0; Y < NY; ++Y)
		{
			const float V = (Y + 0.5f) / NY;                       // 0 top .. 1 bottom
			const float HalfW = V < 0.2f ? 0.28f + 0.1f * FMath::Sin(PI * V / 0.2f) : FMath::Lerp(0.42f, 0.5f, (V - 0.2f) / 0.8f);
			for (int32 X = 0; X < NX; ++X)
			{
				const float U = FMath::Abs((X + 0.5f) / NX * 2.f - 1.f) / (HalfW * 2.f);   // 0 centre .. 0.5 at the shape's edge
				const float Ends = FMath::SmoothStep(0.f, 0.1f, V) * FMath::SmoothStep(0.f, 0.35f, 1.f - V);
				const float A = (1.f - FMath::SmoothStep(0.18f, 0.55f, U)) * Ends;
				Data[(Y * NX + X) * 4 + 3] = uint8(FMath::Clamp(A, 0.f, 1.f) * 255.f);
			}
		}
		ShadowTex = SHAssets::MakeTexture(NX, NY, Data, false, TEXT("SHShadow"));
	}
}

void ASHHUD::DrawSymptomsBelow(ASHCarPawn* Car)
{
	USHSymptoms* Sym = Car->GetSymptoms();
	if (!Sym) return;
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	// Double vision: the screen becomes a blend of two views, the second one offset.
	UTexture* GhostTex = Car->GetGhostTexture();
	if (Sym->Ghost > 0.01f && GhostTex && GhostTex->GetResource())
	{
		// Dim the view by A, then add A of the second one. The canvas applies the display gamma after
		// the tint, so the tint is A^2.2 to add exactly A.
		const float A = 0.45f * FMath::Clamp(Sym->Ghost, 0.f, 1.f);
		const float Tint = FMath::Pow(A, 2.2f);
		DrawRect(FLinearColor(0, 0, 0, A), 0, 0, W, H);
		FCanvasTileItem Tile(FVector2D(Sym->GhostOffset.X * W, Sym->GhostOffset.Y * W), GhostTex->GetResource(), FVector2D(W, H), FLinearColor(Tint, Tint, Tint, 1.f));
		Tile.BlendMode = SE_BLEND_Additive;
		Canvas->DrawItem(Tile);
	}
	// Something at the edge of vision: it leans in from where the tunnel vision closes, over what can
	// still be seen, and is gone.
	if (Sym->ShadowAlpha > 0.01f && ShadowTex)
	{
		const float D = FMath::Sqrt(W * W + H * H);
		const float Tunnel = D * FMath::Lerp(2.0f, 0.72f, FMath::Clamp(Car->GetTunnelAmount(), 0.f, 1.f)) * 0.5f;   // as DrawTunnel
		const float R = FMath::Min(Tunnel * FMath::Lerp(0.5f, 0.3f, Sym->ShadowLean), W * 0.4f);
		const float SH = H * 0.62f * Sym->ShadowScale, SW = SH * 0.32f;
		const float CX = W * 0.5f + Sym->ShadowSide * R;
		DrawTexture(ShadowTex, CX - SW * 0.5f, Sym->ShadowY * H - SH * 0.5f, SW, SH, 0, 0, 1, 1,
			FLinearColor(1, 1, 1, Sym->ShadowAlpha), BLEND_Translucent);
	}
}

void ASHHUD::DrawThought(ASHCarPawn* Car)
{
	USHSymptoms* Sym = Car->GetSymptoms();
	if (!Sym || Sym->ThoughtAlpha < 0.005f) return;
	UFont* Font = GEngine->GetLargeFont();
	const float Scale = 3.0f * S;
	float TW = 0.f, TH = 0.f;
	GetTextSize(Sym->ThoughtText, TW, TH, Font, Scale);
	// Not quite still, like a thought.
	const float T = GetWorld()->GetRealTimeSeconds();
	const float X = Sym->ThoughtPos.X * Canvas->SizeX - TW * 0.5f + 3.f * S * FMath::Sin(T * 0.7f);
	const float Y = Sym->ThoughtPos.Y * Canvas->SizeY + 2.f * S * FMath::Sin(T * 0.53f + 1.f);
	// A soft dark halo so it reads over the lit trees as well as the dark, then the words, and a faint
	// second copy just off them.
	const float A = Sym->ThoughtAlpha;
	for (int32 I = 0; I < 8; ++I)
	{
		const float Ang = I * PI / 4.f;
		DrawText(Sym->ThoughtText, FLinearColor(0, 0, 0, A * 0.45f), X + 2.5f * S * FMath::Cos(Ang), Y + 2.5f * S * FMath::Sin(Ang), Font, Scale);
	}
	DrawText(Sym->ThoughtText, FLinearColor(0.86f, 0.83f, 0.8f, FMath::Min(1.f, A * 1.8f)), X, Y, Font, Scale);
	DrawText(Sym->ThoughtText, FLinearColor(0.86f, 0.83f, 0.8f, A * 0.5f), X + 4.f * S, Y + 1.f * S, Font, Scale);
}

void ASHHUD::DrawCentered(const FString& Text, float Y, UFont* Font, float Scale, const FLinearColor& Color)
{
	TArray<FString> Lines;
	Text.ParseIntoArray(Lines, TEXT("\n"), false);
	for (const FString& Line : Lines)
	{
		float W = 0.f, H = 0.f;
		GetTextSize(Line, W, H, Font, Scale);
		DrawText(Line, Color, (Canvas->SizeX - W) * 0.5f, Y, Font, Scale);
		Y += FMath::Max(H, 10.f) * 1.25f;
	}
}

void ASHHUD::DrawTunnel(float Amount)
{
	if (Amount < 0.01f || !TunnelTex) return;
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const float D = FMath::Sqrt(W * W + H * H);
	const float T = D * FMath::Lerp(2.0f, 0.72f, FMath::Clamp(Amount, 0.f, 1.f));
	const float X = (W - T) * 0.5f, Y = (H - T) * 0.5f;
	DrawTexture(TunnelTex, X, Y, T, T, 0, 0, 1, 1, FLinearColor::White, BLEND_Translucent);
	const FLinearColor Black(0, 0, 0, 1);
	if (Y > 0.f)
	{
		DrawRect(Black, 0, 0, W, Y + 1.f);
		DrawRect(Black, 0, Y + T - 1.f, W, H - (Y + T) + 2.f);
	}
	if (X > 0.f)
	{
		DrawRect(Black, 0, 0, X + 1.f, H);
		DrawRect(Black, X + T - 1.f, 0, W - (X + T) + 2.f, H);
	}
}

void ASHHUD::DrawLids(float Amount)
{
	if (Amount < 0.01f || !LidTex) return;
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const float Lid = Amount * H * 0.5f * 1.1f;
	const float Edge = H * 0.07f;
	const FLinearColor Black(0, 0, 0, 1);
	DrawRect(Black, 0, 0, W, FMath::Max(0.f, Lid - Edge));
	DrawTexture(LidTex, 0, Lid - Edge, W, Edge, 0, 0, 1, 1, FLinearColor::White, BLEND_Translucent);
	DrawRect(Black, 0, H - FMath::Max(0.f, Lid - Edge), W, FMath::Max(0.f, Lid - Edge));
	DrawTexture(LidTex, 0, H - Lid, W, Edge, 0, 1, 1, -1, FLinearColor::White, BLEND_Translucent);
}

void ASHHUD::DrawTimeCard(ASHGameMode* GM, float Alpha)
{
	UFont* Font = GEngine->GetMediumFont();
	const float Sc = 1.1f * S;
	const float W = 520.f * S;
	const float X = Canvas->SizeX - W - 60.f * S;
	float Y = 60.f * S;
	const TArray<FSHSplit>& Splits = GM->GetSplits();
	const float H = (150.f + 32.f * Splits.Num()) * S;
	DrawRect(FLinearColor(0.02f, 0.018f, 0.015f, 0.75f * Alpha), X - 24.f * S, Y - 20.f * S, W + 48.f * S, H);
	const FLinearColor C = Warm * FLinearColor(1, 1, 1, Alpha);
	const FLinearColor D = WarmDim * FLinearColor(1, 1, 1, Alpha);
	auto Row = [&](const FString& L, const FString& R, const FLinearColor& Col)
	{
		DrawText(L, Col, X, Y, Font, Sc);
		float TW, TH;
		GetTextSize(R, TW, TH, Font, Sc);
		DrawText(R, Col, X + W - TW, Y, Font, Sc);
		Y += 32.f * S;
	};
	DrawText(TEXT("LONG NIGHT TRIAL  —  TIME CARD"), C, X, Y, Font, Sc);
	Y += 44.f * S;
	for (const FSHSplit& Split : Splits)
	{
		Row(Split.Name, SHTime::Duration(Split.RunTime), C);
	}
	Row(FString::Printf(TEXT("Naps   %d"), GM->GetNapCount()), FString::Printf(TEXT("(%d:%02d)"), int32(GM->GetNapSeconds()) / 60, int32(GM->GetNapSeconds()) % 60), D);
	Row(FString::Printf(TEXT("Resets   %d"), GM->GetResets()), FString::Printf(TEXT("(+%d:00)"), GM->GetResets() * 10), D);
}

void ASHHUD::DrawMenu(ASHGameMode* GM, float Y, const FLinearColor& Color, const FLinearColor& Selected)
{
	UFont* Font = GEngine->GetMediumFont();
	const TArray<FString> Items = GM->GetMenuItems();
	const float Step = FMath::Min(40.f * S, (Canvas->SizeY * 0.95f - Y) / FMath::Max(1, Items.Num()));   // long lists close up to fit
	for (int32 I = 0; I < Items.Num(); ++I)
	{
		const bool bSel = I == GM->GetMenuIndex();
		DrawCentered(bSel ? FString::Printf(TEXT("›  %s  ‹"), *Items[I]) : Items[I], Y, Font, 1.25f * S, bSel ? Selected : Color);
		Y += Step;
	}
}

void ASHHUD::DrawStoryIntro(ASHGameMode* GM)
{
	const FSHChapter* C = GM->GetChapter();
	if (!C) return;
	UFont* Big = GEngine->GetLargeFont();
	UFont* Med = GEngine->GetMediumFont();
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const FLinearColor Ink(0.96f, 0.93f, 0.86f, 1.f), InkDim(0.82f, 0.78f, 0.70f, 1.f);
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.55f), 0, H * 0.18f, W, H * 0.64f);
	DrawCentered(C->Number, H * 0.23f, Med, 1.1f * S, InkDim);
	DrawCentered(C->Title, H * 0.28f, Big, 2.0f * S, Ink);
	DrawCentered(C->Where, H * 0.37f, Med, 1.05f * S, InkDim);
	DrawCentered(C->Text, H * 0.45f, Med, 1.1f * S, Ink);
	DrawCentered(TEXT("W / S  throttle, brake      A / D  steer      mouse  look around      R  back on the road      L  main beam      T  radio      Esc  menu"),
		H * 0.64f, Med, 0.9f * S, InkDim);
	const float Pulse = 0.55f + 0.45f * FMath::Sin(GetWorld()->GetRealTimeSeconds() * 2.5f);
	DrawCentered(TEXT("press  Enter  to drive"), H * 0.72f, Med, 1.2f * S, Ink * FLinearColor(1, 1, 1, Pulse));
	if (const ASHRouteRoad* R = GM->GetRoute())
	{
		DrawCentered(R->IsLoaded() ? R->GetAttribution() : FString(TEXT("Route data missing: run Tools/routes/build_routes.py")), H * 0.94f, Med, 0.75f * S, InkDim * FLinearColor(1, 1, 1, 0.7f));
	}
}

void ASHHUD::DrawPlaceCaption(ASHGameMode* GM)
{
	const float A = GM->GetPlaceAlpha();
	if (A <= 0.001f) return;
	UFont* Big = GEngine->GetLargeFont();
	UFont* Med = GEngine->GetMediumFont();
	const float H = Canvas->SizeY;
	const FLinearColor Ink(0.97f, 0.95f, 0.90f, A), InkDim(0.88f, 0.85f, 0.78f, 0.85f * A);
	const float X = 70.f * S, Y = H * 0.58f;
	float TW = 0.f, TH = 0.f, SW = 0.f, SH = 0.f;
	GetTextSize(GM->GetPlaceCaption(), TW, TH, Big, 2.0f * S);
	GetTextSize(GM->GetPlaceSubtitle(), SW, SH, Med, 1.4f * S);
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.4f * A), X - 22.f * S, Y - 14.f * S, FMath::Max(TW, SW) + 44.f * S, TH + SH + 42.f * S);
	DrawText(GM->GetPlaceCaption(), Ink, X, Y, Big, 2.0f * S);
	DrawRect(Ink, X, Y + TH + 6.f * S, FMath::Min(TW, 260.f * S), 2.f * S);
	if (!GM->GetPlaceSubtitle().IsEmpty()) DrawText(GM->GetPlaceSubtitle(), InkDim, X, Y + TH + 16.f * S, Med, 1.4f * S);
}

void ASHHUD::DrawStoryEnd(ASHGameMode* GM)
{
	const FSHChapter* C = GM->GetChapter();
	if (!C) return;
	UFont* Big = GEngine->GetLargeFont();
	UFont* Med = GEngine->GetMediumFont();
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const FLinearColor Ink(0.96f, 0.93f, 0.86f, 1.f), InkDim(0.80f, 0.76f, 0.68f, 1.f);
	DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.6f), 0, H * 0.22f, W, H * 0.62f);
	DrawCentered(FString::Printf(TEXT("%s  ·  %s"), *C->Number, *C->Title), H * 0.27f, Big, 1.5f * S, Ink);
	DrawCentered(GM->GetStoryResult(), H * 0.36f, Med, 1.05f * S, InkDim);
	DrawCentered(C->Outro, H * 0.42f, Med, 1.1f * S, Ink);
	DrawMenu(GM, H * 0.52f, InkDim, Ink);
}

void ASHHUD::DrawIntro(ASHGameMode* GM)
{
	if (GM->IsStory())
	{
		DrawStoryIntro(GM);
		return;
	}
	UFont* Big = GEngine->GetLargeFont();
	UFont* Med = GEngine->GetMediumFont();
	const float H = Canvas->SizeY;
	DrawCentered(TEXT("SMALL HOURS"), H * 0.26f, Big, 2.2f * S, Warm);
	const float StageKm = GM->GetRoad() ? (GM->GetRoad()->GetFinishDistance() - GM->GetRoad()->GetStartDistance()) / 100000.f : 0.f;
	DrawCentered(FString::Printf(TEXT("Long Night Trial  ·  prototype  ·  TC2 Saltmarsh  →  TC3 The Pass, mountain road, %.1f km (%.1f mi)  ·  02:40"), StageKm, StageKm / 1.609f), H * 0.36f, Med, 1.1f * S, WarmDim);
	DrawCentered(TEXT(
		"W / S   throttle, brake (hold S to reverse)        A / D   steer        mouse   look around\n"
		"L   high beam        H   heater        O   window        T   radio        I   wipers        M   manual gearbox (Q / E shift)\n"
		"Stopped at the lay-by:   N  sleep     C  coffee     F  fuel          Stopped anywhere:   K  set checkpoint\n"
		"Esc   pause, reset to checkpoint (+10:00), settings        [ ]   brightness        F1   debug readout\n"
		"Gamepad: triggers, left stick, right stick look, Y sleep, X checkpoint, Start pause"),
		H * 0.48f, Med, 0.95f * S, WarmDim);
	DrawCentered(TEXT("Fatigue builds faster than real life in this prototype.  Rest pays off."), H * 0.72f, Med, 1.0f * S, WarmDim);
	const float Pulse = 0.55f + 0.45f * FMath::Sin(GetWorld()->GetRealTimeSeconds() * 2.5f);
	DrawCentered(TEXT("press  Enter  to start"), H * 0.80f, Med, 1.2f * S, Warm * FLinearColor(1, 1, 1, Pulse));
	DrawCentered(TEXT("Z  (gamepad Y)   Zen drive  ·  an endless generated mountain road, no clock, no fatigue"), H * 0.86f, Med, 0.95f * S, WarmDim);
	DrawCentered(FString::Printf(TEXT("S  (gamepad X)   Story  ·  %d real roads, from Big Sur to the Great Ocean Road"), SHStory::Chapters().Num()), H * 0.90f, Med, 0.95f * S, WarmDim);
}

void ASHHUD::DrawDebug(ASHGameMode* GM)
{
	ASHCarPawn* Car = GM->GetCar();
	if (!Car) return;
	USHFatigueComponent* F = Car->GetFatigue();
	const FSHRoadQuery& R = Car->GetRoadInfo();
	TArray<FString> Lines = {
		FString::Printf(TEXT("fatigue %.1f  (base %.1f)  %s"), F->GetEffective(), F->GetBase(), StageNames[int32(F->GetStage())]),
		FString::Printf(TEXT("monotony %.2f   adrenaline %.1f   coffee relief %.1f%s   groggy %.2f"), F->GetMonotony(), F->GetAdrenaline(), F->GetCoffeeRelief(GM->GetClock()), F->HasPendingCoffee(GM->GetClock()) ? TEXT(" (pending)") : TEXT(""), F->GetGrogginess()),
		FString::Printf(TEXT("tunnel %.2f   darkness %.2f   test scale %.0fx"), Car->GetTunnelAmount(), Car->GetDarkness(), F->TestScale),
		FString::Printf(TEXT("symptom %s   heart %.0f bpm %.0f%%"), *UEnum::GetValueAsString(Car->GetSymptoms()->GetActive()).RightChop(13),
			Car->GetSymptoms()->HeartRate, Car->GetSymptoms()->HeartVolume * 100.f),
		FString::Printf(TEXT("clock %s   run %s   stage %.2f / %.2f km"), *SHTime::Clock(GM->GetClock()), *SHTime::Duration(GM->GetRunTime()),
			GM->GetRoad() ? (R.Distance - GM->GetRoad()->GetStartDistance()) / 100000.f : 0.f, GM->GetRoad() ? (GM->GetRoad()->GetFinishDistance() - GM->GetRoad()->GetStartDistance()) / 100000.f : 0.f),
		FString::Printf(TEXT("%.0f km/h   gear %d   %.0f rpm   fuel %.1f L   %s   lateral %.1f m   %.2f km"), Car->GetSpeedKmh(), Car->GetGear(), Car->GetRpm(), Car->GetFuel(), SurfaceNames[int32(R.Surface)], R.Lateral / 100.f, R.Distance / 100000.f),
		FString::Printf(TEXT("microsleeps %d   drifts %d   rest stop %s   exposure %.2f EV"), Car->GetMicrosleepCount(), Car->GetDriftCount(), R.bInRestStop ? TEXT("yes") : TEXT("no"), Car->GetExposure()),
		TEXT("F2/F3 fatigue +/-10   F8 clock +15 min"),
	};
	float Y = 20.f * S;
	for (const FString& L : Lines)
	{
		DrawText(L, FLinearColor(0.6f, 1.f, 0.6f, 0.9f), 20.f * S, Y, GEngine->GetSmallFont(), 1.1f * S);
		Y += 20.f * S;
	}
}

void ASHHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas) return;
	EnsureTextures();
	S = Canvas->SizeY / 1080.f;
	const float W = Canvas->SizeX, H = Canvas->SizeY;

	ASHGameMode* GM = GetWorld() ? Cast<ASHGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM) return;
	ASHCarPawn* Car = GM->GetCar();
	const ESHPhase Phase = GM->GetPhase();
	UFont* Med = GEngine->GetMediumFont();
	UFont* Big = GEngine->GetLargeFont();

	// --- fatigue overlays
	if (Car && !Car->IsCrashing())
	{
		DrawSymptomsBelow(Car);
		DrawTunnel(Car->GetTunnelAmount());
		DrawThought(Car);
		DrawLids(Car->GetBlinkAmount());
	}
	const float Black = FMath::Max(Car ? Car->GetBlackAmount() : 0.f, GM->GetScreenBlack());
	if (Black > 0.001f) DrawRect(FLinearColor(0, 0, 0, FMath::Clamp(Black, 0.f, 1.f)), 0, 0, W, H);

	// --- the crash: white (or black) as the ringing peaks, then the crash screen on it
	const bool bCrashScreen = Phase == ESHPhase::CrashScreen;
	const float White = bCrashScreen ? 1.f : (Car ? Car->GetWhiteAmount() : 0.f);
	if (White > 0.001f)
	{
		const FLinearColor Fade = GM->Settings.bCrashFadeToBlack ? FLinearColor(0, 0, 0, White) : FLinearColor(0.96f, 0.96f, 0.95f, White);
		DrawRect(Fade, 0, 0, W, H);
	}
	if (bCrashScreen)
	{
		const FLinearColor Ink = GM->Settings.bCrashFadeToBlack ? FLinearColor(0.75f, 0.75f, 0.75f, 1) : FLinearColor(0.25f, 0.25f, 0.25f, 1);
		const FLinearColor InkSel = GM->Settings.bCrashFadeToBlack ? FLinearColor(1, 1, 1, 1) : FLinearColor(0.02f, 0.02f, 0.02f, 1);
		DrawCentered(GM->GetCrashSummary(), H * 0.38f, Big, 1.4f * S, InkSel);
		DrawMenu(GM, H * 0.50f, Ink, InkSel);
		return;
	}

	// Recording: what this clip shows.
	if (!GM->GetVideoCaption().IsEmpty())
	{
		DrawText(GM->GetVideoCaption(), FLinearColor(0.85f, 0.82f, 0.78f, 0.85f), 28.f * S, H - 60.f * S, Med, 1.25f * S);
	}

	if (Phase == ESHPhase::Intro && GM->GetMenu() == ESHMenu::None)
	{
		DrawIntro(GM);
	}
	if (GM->IsStory() && Phase == ESHPhase::Driving && GM->GetMenu() == ESHMenu::None)
	{
		DrawPlaceCaption(GM);
	}

	// --- nap: the dashboard clock ticking forward in the dark
	if (GM->IsNapClockVisible())
	{
		DrawCentered(SHTime::Clock(GM->GetClock()), H * 0.42f, Big, 3.0f * S, FLinearColor(1.f, 0.62f, 0.25f, 0.9f));
		DrawCentered(TEXT("Enter  wake"), H * 0.90f, Med, 0.9f * S, WarmDim * FLinearColor(1, 1, 1, 0.35f));
	}

	// --- time card at time controls and the finish
	if (GM->ShouldShowTimeCard() && !GM->IsStory())
	{
		DrawTimeCard(GM, Phase == ESHPhase::Finished ? 1.f : 1.f);
	}

	// --- menus
	switch (GM->GetMenu())
	{
	case ESHMenu::Pause:
	case ESHMenu::Settings:
		DrawRect(FLinearColor(0, 0, 0, GM->GetMenu() == ESHMenu::Settings ? 0.78f : 0.6f), 0, 0, W, H);   // the long list crosses the dashboard
	{
		const bool bLong = GM->GetMenu() == ESHMenu::Settings;
		DrawCentered(GM->GetMenuTitle(), H * (bLong ? 0.11f : 0.28f), Big, 1.3f * S, Warm);
		DrawMenu(GM, H * (bLong ? 0.19f : 0.38f), WarmDim, Warm);
	}
		break;
	case ESHMenu::Graphics:
		// See-through enough to judge the picture behind it.
		DrawRect(FLinearColor(0, 0, 0, 0.5f), 0, H * 0.15f, W, H * 0.68f);
		DrawCentered(GM->GetMenuTitle(), H * 0.19f, Big, 1.3f * S, Warm);
		DrawCentered(GM->GetPerfLine(), H * 0.25f, Med, 0.95f * S, WarmDim);
		DrawMenu(GM, H * 0.31f, WarmDim, Warm);
		DrawCentered(GM->GetGraphicsNote(), H * 0.735f, Med, 0.85f * S, WarmDim * FLinearColor(1, 1, 1, 0.75f));
		DrawCentered(TEXT("Automatic resolution holds the target frame rate. Changes take effect at once; trees as new road is built."), H * 0.77f, Med, 0.85f * S, WarmDim * FLinearColor(1, 1, 1, 0.6f));
		break;
	case ESHMenu::Nap:
		DrawRect(FLinearColor(0, 0, 0, 0.45f), 0, H * 0.55f, W, H * 0.3f);
		DrawCentered(TEXT("How long?"), H * 0.58f, Med, 1.2f * S, WarmDim);
		DrawMenu(GM, H * 0.64f, WarmDim, Warm);
		break;
	case ESHMenu::Story:
		DrawRect(FLinearColor(0, 0, 0, 0.78f), 0, 0, W, H);
		DrawCentered(GM->GetMenuTitle(), H * 0.30f, Big, 1.3f * S, Warm);
		DrawCentered(TEXT("Daytime drives on real roads, built from OpenStreetMap, USGS elevation data and ESA land cover."), H * 0.38f, Med, 0.95f * S, WarmDim);
		DrawMenu(GM, H * 0.46f, WarmDim, Warm);
		break;
	case ESHMenu::StoryEnd:
		DrawStoryEnd(GM);
		break;
	case ESHMenu::Finish:
		DrawRect(FLinearColor(0, 0, 0, 0.55f), 0, H * 0.55f, W, H * 0.35f);
		DrawCentered(FString::Printf(TEXT("FINISH   %s"), *SHTime::Duration(GM->GetRunTime())), H * 0.58f, Big, 1.4f * S, Warm);
		DrawCentered(GM->GetRunBreakdown(), H * 0.66f, Med, 1.0f * S, WarmDim);
		DrawCentered(GM->GetBestText(), H * 0.705f, Med, 1.0f * S, Warm);
		DrawMenu(GM, H * 0.76f, WarmDim, Warm);
		break;
	default:
		break;
	}

	// --- quiet prompts and messages
	const FString Prompt = GM->GetPrompt();
	if (!Prompt.IsEmpty())
	{
		DrawCentered(Prompt, H * 0.90f, Med, 1.0f * S, WarmDim * FLinearColor(1, 1, 1, 0.85f));
	}
	if (GM->IsDetectingGraphics())
	{
		DrawRect(FLinearColor(0, 0, 0, 0.8f), 0, 0, W, H);
		DrawCentered(GM->GetDetectText(), H * 0.47f, Med, 1.1f * S, Warm);
		DrawCentered(TEXT("A few seconds"), H * 0.52f, Med, 0.9f * S, WarmDim * FLinearColor(1, 1, 1, 0.7f));
	}
	const FString Toast = GM->GetToast();
	if (!Toast.IsEmpty())
	{
		DrawCentered(Toast, H * 0.84f, Med, 1.05f * S, Warm * FLinearColor(1, 1, 1, GM->GetToastAlpha()));
	}

	if (GM->IsAutoTest())
	{
		static double NextLog = 0.0;
		const double Now = GetWorld()->GetRealTimeSeconds();
		if (Now > NextLog)
		{
			NextLog = Now + 2.0;
			UE_LOG(LogTemp, Log, TEXT("SmallHours HUD: car=%d debug=%d tunnel=%.2f blink=%.2f canvas=%dx%d"), Car != nullptr, GM->bShowDebug, Car ? Car->GetTunnelAmount() : -1.f, Car ? Car->GetBlinkAmount() : -1.f, Canvas->SizeX, Canvas->SizeY);
		}
	}
	if (GM->bShowDebug) DrawDebug(GM);
}
