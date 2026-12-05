#pragma once
#include "CoreMinimal.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"

namespace SMB
{
enum class Role : uint8 { Color, Normal, Roughness, Metallic, AO, Height, Count };
struct TextureInput
{
    TWeakObjectPtr<UTexture2D> Texture;
    int Channel=-1;bool Invert=false;
    bool DecodeSRGB=false;
    FString Key()const;
};
struct Row
{
    TWeakObjectPtr<UStaticMesh>Mesh;
    TWeakObjectPtr<UStaticMeshComponent>Component;
    TWeakObjectPtr<UMaterialInterface>Before,Source;
    int Slot=0;bool HadOverride=false,Eligible=false,bNeedsAutoHeight=false;
    FString Reason,SourceSignature,TextureSignature,SlotName;
    TextureInput Inputs[int(Role::Count)];
};
struct Plan
{
    TArray<Row>Rows;
    TWeakObjectPtr<UMaterialInterface>Parent;
    FString Configuration,Report;
    int EligibleCount=0;
};
FString Configuration();
void DetectParameters(FString&report);
Plan Preflight(bool bForceEntireLevel=false);
FString Apply(Plan&plan);
FString RestoreLast(const FString&recordFile=FString());
FString DeployRainyWeather();
}
