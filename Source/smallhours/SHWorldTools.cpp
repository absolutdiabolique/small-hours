#include "SHWorldTools.h"
#include "SHRoad.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Async/ParallelFor.h"

FSHLandscapeLayout USHWorldTools::WriteTerrainHeightmap(UObject* WorldContext, const FString& FilePath)
{
	FSHLandscapeLayout Layout;
	UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::LogAndReturnNull) : nullptr;
	if (!World) return Layout;

	FActorSpawnParameters SP;
	SP.ObjectFlags |= RF_Transient;
	ASHRoad* Road = World->SpawnActor<ASHRoad>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
	if (!Road) return Layout;
	Road->BuildLayout();

	Layout.ComponentsX = ASHRoad::LandscapeComponentsX;
	Layout.ComponentsY = ASHRoad::LandscapeComponentsY;
	Layout.QuadsPerComponent = ASHRoad::LandscapeQuadsPerComponent;
	Layout.QuadSize = ASHRoad::LandscapeQuadSize;
	Layout.ScaleZ = ASHRoad::LandscapeScaleZ;
	const int32 ResX = Layout.ComponentsX * Layout.QuadsPerComponent + 1;
	const int32 ResY = Layout.ComponentsY * Layout.QuadsPerComponent + 1;
	const FVector2D Origin = Road->GetTerrainMin();
	const FVector2D Centre = (Road->GetTerrainMin() + Road->GetTerrainMax()) * 0.5;
	const float ZOrigin = ASHRoad::LandscapeZOrigin;

	TArray<uint16> Data;
	Data.SetNumUninitialized(ResX * ResY);
	float MinH = TNumericLimits<float>::Max(), MaxH = -TNumericLimits<float>::Max();
	int32 Clipped = 0;
	FCriticalSection Lock;
	const double T0 = FPlatformTime::Seconds();
	ParallelFor(ResY, [&](int32 IY)
	{
		float RowMin = TNumericLimits<float>::Max(), RowMax = -TNumericLimits<float>::Max();
		int32 RowClipped = 0;
		for (int32 IX = 0; IX < ResX; ++IX)
		{
			const float H = Road->TerrainHeight(Origin.X + IX * Layout.QuadSize, Origin.Y + IY * Layout.QuadSize);
			RowMin = FMath::Min(RowMin, H);
			RowMax = FMath::Max(RowMax, H);
			const int32 V = FMath::RoundToInt(32768.f + (H - ZOrigin) * 128.f / Layout.ScaleZ);
			RowClipped += (V < 0 || V > 65535) ? 1 : 0;
			Data[IY * ResX + IX] = uint16(FMath::Clamp(V, 0, 65535));
		}
		FScopeLock L(&Lock);
		MinH = FMath::Min(MinH, RowMin);
		MaxH = FMath::Max(MaxH, RowMax);
		Clipped += RowClipped;
	});
	Road->Destroy();

	const bool bOk = FFileHelper::SaveArrayToFile(TArrayView<const uint8>(reinterpret_cast<const uint8*>(Data.GetData()), Data.Num() * sizeof(uint16)), *FilePath);
	UE_LOG(LogTemp, Log, TEXT("SmallHours: heightmap %dx%d -> %s (%s) in %.1fs, heights %.1f..%.1f m (%d clipped), centre %s"),
		ResX, ResY, *FilePath, bOk ? TEXT("ok") : TEXT("FAILED"), FPlatformTime::Seconds() - T0, MinH / 100.f, MaxH / 100.f, Clipped, *Centre.ToString());
	Layout.Location = FVector(Centre.X, Centre.Y, ZOrigin);
	Layout.bOk = bOk;
	return Layout;
}

namespace
{
	FProperty* ResolvePath(UObject* Object, const FString& Path, void*& OutValue)
	{
		OutValue = nullptr;
		if (!Object) return nullptr;
		TArray<FString> Parts;
		Path.ParseIntoArray(Parts, TEXT("."));
		const UStruct* Struct = Object->GetClass();
		void* Container = Object;
		for (int32 I = 0; I < Parts.Num(); ++I)
		{
			FProperty* P = FindFProperty<FProperty>(Struct, *Parts[I]);
			if (!P) return nullptr;
			void* Value = P->ContainerPtrToValuePtr<void>(Container);
			if (I == Parts.Num() - 1) { OutValue = Value; return P; }
			FStructProperty* SP = CastField<FStructProperty>(P);
			if (!SP) return nullptr;
			Struct = SP->Struct;
			Container = Value;
		}
		return nullptr;
	}
}

FString USHWorldTools::GetPropertyByPath(UObject* Object, const FString& Path)
{
	void* Value;
	FProperty* P = ResolvePath(Object, Path, Value);
	if (!P) return FString(TEXT("<missing>"));
	FString Out;
	P->ExportTextItem_Direct(Out, Value, nullptr, Object, PPF_None);
	return Out;
}

bool USHWorldTools::SetPropertyByPath(UObject* Object, const FString& Path, const FString& Text)
{
	void* Value;
	FProperty* P = ResolvePath(Object, Path, Value);
	if (!P) return false;
	Object->Modify();
	if (!P->ImportText_Direct(*Text, Value, Object, PPF_None)) return false;
#if WITH_EDITOR
	FPropertyChangedEvent Event(P, EPropertyChangeType::ValueSet);
	Object->PostEditChangeProperty(Event);
#endif
	return true;
}
