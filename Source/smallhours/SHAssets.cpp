#include "SHAssets.h"

#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "Engine/Texture2D.h"
#include "UObject/Package.h"

namespace
{
	template <typename T>
	T* LoadCached(TWeakObjectPtr<T>& Cache, const TCHAR* Path)
	{
		if (!Cache.IsValid())
		{
			Cache = LoadObject<T>(nullptr, Path);
			if (!Cache.IsValid())
			{
				UE_LOG(LogTemp, Warning, TEXT("SmallHours: could not load %s"), Path);
			}
		}
		return Cache.Get();
	}

	TWeakObjectPtr<UStaticMesh> GCube, GCylinder, GCone, GSphere, GSky;
	TWeakObjectPtr<UMaterialInterface> GLit, GEmissive, GSkyMat, GText;
}

UStaticMesh* SHAssets::Cube()      { return LoadCached(GCube, TEXT("/Engine/BasicShapes/Cube.Cube")); }
UStaticMesh* SHAssets::Cylinder()  { return LoadCached(GCylinder, TEXT("/Engine/BasicShapes/Cylinder.Cylinder")); }
UStaticMesh* SHAssets::Cone()      { return LoadCached(GCone, TEXT("/Engine/BasicShapes/Cone.Cone")); }
UStaticMesh* SHAssets::Sphere()    { return LoadCached(GSphere, TEXT("/Engine/BasicShapes/Sphere.Sphere")); }
UStaticMesh* SHAssets::SkySphere() { return LoadCached(GSky, TEXT("/Engine/EngineSky/SM_SkySphere.SM_SkySphere")); }

UMaterialInterface* SHAssets::UnlitText()
{
	return LoadCached(GText, TEXT("/Engine/EngineMaterials/UnlitText.UnlitText"));
}

UMaterialInstanceDynamic* SHAssets::Lit(UObject* Outer, const FLinearColor& Color)
{
	UMaterialInterface* Base = LoadCached(GLit, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (!Base) return nullptr;
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, Outer);
	MID->SetVectorParameterValue(TEXT("Color"), Color);
	return MID;
}

UMaterialInstanceDynamic* SHAssets::Interior(UObject* Outer, const FLinearColor& Color, float Roughness, float Metallic, float Specular, float Grain)
{
	static TWeakObjectPtr<UMaterialInterface> GInterior;
	static bool bTried = false;
	if (!GInterior.IsValid() && !bTried)
	{
		bTried = true;
		GInterior = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Interior.M_SH_Interior"));
	}
	if (!GInterior.IsValid()) return Lit(Outer, Color);
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(GInterior.Get(), Outer);
	MID->SetVectorParameterValue(TEXT("Color"), Color);
	MID->SetScalarParameterValue(TEXT("Roughness"), Roughness);
	MID->SetScalarParameterValue(TEXT("Metallic"), Metallic);
	MID->SetScalarParameterValue(TEXT("Specular"), Specular);
	MID->SetScalarParameterValue(TEXT("Grain"), Grain);
	return MID;
}

namespace
{
	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> GRoadMIDs;
	float GRoadWetness = 0.f;
}

void SHAssets::KeepTexturesResident(UMaterialInterface* Material)
{
	if (!Material) return;
	TArray<UTexture*> Used;
	Material->GetUsedTextures(Used);
	for (UTexture* T : Used)
	{
		if (UTexture2D* T2 = Cast<UTexture2D>(T)) T2->bForceMiplevelsToBeResident = true;
	}
}

UMaterialInstanceDynamic* SHAssets::Surface(UObject* Outer, const FLinearColor& Color)
{
	static TWeakObjectPtr<UMaterialInterface> GAsphalt;
	static bool bTried = false;
	if (!GAsphalt.IsValid() && !bTried)
	{
		bTried = true;
		GAsphalt = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Asphalt.M_SH_Asphalt"));
		KeepTexturesResident(GAsphalt.Get());
	}
	if (!GAsphalt.IsValid()) return Lit(Outer, Color);
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(GAsphalt.Get(), Outer);
	MID->SetVectorParameterValue(TEXT("Color"), Color);
	MID->SetScalarParameterValue(TEXT("Wetness"), GRoadWetness);
	GRoadMIDs.Add(MID);
	return MID;
}

void SHAssets::SetRoadWetness(float Wetness)
{
	if (FMath::Abs(Wetness - GRoadWetness) < 0.004f && !(Wetness == 0.f && GRoadWetness != 0.f)) return;
	GRoadWetness = Wetness;
	for (int32 I = GRoadMIDs.Num() - 1; I >= 0; --I)
	{
		if (UMaterialInstanceDynamic* MID = GRoadMIDs[I].Get()) MID->SetScalarParameterValue(TEXT("Wetness"), Wetness);
		else GRoadMIDs.RemoveAtSwap(I, EAllowShrinking::No);
	}
}

UTexture2D* SHAssets::MakeTexture(int32 W, int32 H, const TArray<uint8>& BGRA, bool bWrap, const TCHAR* Name)
{
	// Fill the mip before the render resource exists: CreateTransient(..., Data) followed by a
	// settings change and UpdateResource re-uploads from emptied bulk data and gives a blank texture.
	UTexture2D* Tex = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8, MakeUniqueObjectName(GetTransientPackage(), UTexture2D::StaticClass(), Name));
	if (!Tex) return nullptr;
	Tex->SRGB = false;
	Tex->Filter = TF_Bilinear;
	Tex->AddressX = bWrap ? TA_Wrap : TA_Clamp;
	Tex->AddressY = TA_Clamp;
#if WITH_EDITORONLY_DATA
	Tex->MipGenSettings = TMGS_NoMipmaps;
#endif
	FTexture2DMipMap& Mip = Tex->GetPlatformData()->Mips[0];
	void* Dest = Mip.BulkData.Lock(LOCK_READ_WRITE);
	FMemory::Memcpy(Dest, BGRA.GetData(), FMath::Min<int64>(BGRA.Num(), int64(W) * H * 4));
	Mip.BulkData.Unlock();
	Tex->UpdateResource();
	return Tex;
}

namespace
{
	// The engine emissive material multiplies its colour by a grid texture; give it plain white.
	UTexture2D* WhiteTexture()
	{
		static UTexture2D* White = nullptr;
		if (!White)
		{
			TArray<uint8> Data;
			Data.Init(255, 4 * 4 * 4);
			White = SHAssets::MakeTexture(4, 4, Data, false, TEXT("SHWhite"));
			White->AddToRoot();
		}
		return White;
	}
}

UMaterialInstanceDynamic* SHAssets::Emissive(UObject* Outer, const FLinearColor& Color, UTexture* Texture)
{
	UMaterialInterface* Base = LoadCached(GEmissive, TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial"));
	if (!Base) return nullptr;
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, Outer);
	MID->SetVectorParameterValue(TEXT("Color"), Color);
	static TArray<FMaterialParameterInfo> TexParams;
	if (TexParams.Num() == 0)
	{
		TArray<FGuid> Ids;
		Base->GetAllTextureParameterInfo(TexParams, Ids);
		for (const FMaterialParameterInfo& Info : TexParams)
		{
			UE_LOG(LogTemp, Log, TEXT("SmallHours: emissive material texture parameter '%s'"), *Info.Name.ToString());
		}
		// A cooked build has no parameter list to read: use the name the editor reports.
		if (TexParams.Num() == 0) TexParams.Add(FMaterialParameterInfo(TEXT("LinearColor")));
	}
	for (const FMaterialParameterInfo& Info : TexParams)
	{
		MID->SetTextureParameterValue(Info.Name, Texture ? Texture : WhiteTexture());
	}
	return MID;
}

UMaterialInstanceDynamic* SHAssets::Lamp(UObject* Outer, const FLinearColor& Color)
{
	static TWeakObjectPtr<UMaterialInterface> GLamp;
	static bool bTried = false;
	if (!GLamp.IsValid() && !bTried)
	{
		bTried = true;
		GLamp = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Environment/Materials/M_SH_Lamp.M_SH_Lamp"));
	}
	if (!GLamp.IsValid()) return Emissive(Outer, Color);
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(GLamp.Get(), Outer);
	MID->SetVectorParameterValue(TEXT("Color"), Color);
	return MID;
}

UMaterialInstanceDynamic* SHAssets::SkyDome(UObject* Outer)
{
	UMaterialInterface* Base = LoadCached(GSkyMat, TEXT("/Engine/EngineSky/M_Sky_Panning_Clouds2.M_Sky_Panning_Clouds2"));
	if (!Base) return nullptr;
	return UMaterialInstanceDynamic::Create(Base, Outer);
}

UStaticMeshComponent* SHAssets::AddShape(AActor* Owner, USceneComponent* Parent, UStaticMesh* Mesh, UMaterialInterface* Material,
	const FVector& Location, const FVector& SizeCm, const FRotator& Rotation, bool bCollision)
{
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Owner);
	C->SetStaticMesh(Mesh);
	if (Material) C->SetMaterial(0, Material);
	C->SetupAttachment(Parent ? Parent : Owner->GetRootComponent());
	C->SetRelativeLocation(Location);
	C->SetRelativeRotation(Rotation);
	C->SetRelativeScale3D(SizeCm / 100.f);
	if (bCollision)
	{
		C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		C->SetCollisionObjectType(ECC_WorldDynamic);
		C->SetCollisionResponseToAllChannels(ECR_Block);
	}
	else
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	C->RegisterComponent();
	Owner->AddInstanceComponent(C);
	return C;
}
