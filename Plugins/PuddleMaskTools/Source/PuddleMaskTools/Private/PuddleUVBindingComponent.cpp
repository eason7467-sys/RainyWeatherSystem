#include "PuddleUVBindingComponent.h"
#include "PuddleMaskAsset.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"

UPuddleUVBindingComponent::UPuddleUVBindingComponent(){PrimaryComponentTick.bCanEverTick=true;PrimaryComponentTick.TickInterval=.2f;}
void UPuddleUVBindingComponent::BeginPlay(){Super::BeginPlay();ReloadMask();RefreshBinding();}
void UPuddleUVBindingComponent::EndPlay(const EEndPlayReason::Type R){Restore();Super::EndPlay(R);}
void UPuddleUVBindingComponent::OnComponentDestroyed(bool B){Restore();Super::OnComponentDestroyed(B);}
void UPuddleUVBindingComponent::TickComponent(float D,ELevelTick T,FActorComponentTickFunction* F){Super::TickComponent(D,T,F);if(!bPreview && GetWorld() && GetWorld()->IsGameWorld()){if(Loaded!=Mask)ReloadMask();RefreshBinding();}}
void UPuddleUVBindingComponent::ReloadMask()
{
    Loaded=Mask;
    if(!Mask || !Mask->bMeshUV || !Mask->IsValidMask()){Restore();Status=TEXT("无有效UV Mask");return;}
    struct FSharedTexEntry { TWeakObjectPtr<UTexture2D> Tex; uint32 Crc = 0; int32 Res = 0; };
    static TMap<TWeakObjectPtr<UPuddleMaskAsset>, FSharedTexEntry> SharedCache;
    const uint32 Crc = FCrc::MemCrc32(Mask->Pixels.GetData(), Mask->Pixels.Num());
    FSharedTexEntry& Entry = SharedCache.FindOrAdd(Mask.Get());
    if (Entry.Tex.IsValid() && Entry.Crc == Crc && Entry.Res == Mask->Resolution)
    {
        Texture = Entry.Tex.Get();
        return;
    }
    Texture=UTexture2D::CreateTransient(Mask->Resolution,Mask->Resolution,PF_G8,NAME_None,MakeArrayView(Mask->Pixels));
    Texture->SRGB=false;Texture->CompressionSettings=TC_Grayscale;Texture->NeverStream=true;Texture->AddressX=Texture->AddressY=TA_Clamp;Texture->Filter=TF_Bilinear;Texture->UpdateResource();
    Entry.Tex = Texture;
    Entry.Crc = Crc;
    Entry.Res = Mask->Resolution;
}
void UPuddleUVBindingComponent::Preview(UTexture2D* In){if(bPreview && Texture==In)return;bPreview=true;Texture=In;RefreshBinding();}
void UPuddleUVBindingComponent::RefreshBinding()
{
    if(!Target || !Mask || !Mask->IsValidMask() || !Texture)return;
    if(Target->GetStaticMesh()!=Mask->PaintMesh){Status=TEXT("绘制网格已变化，重新准备此物体后绘制。");return;}
    Slots.RemoveAll([this](const FSlot& S){return !S.MID.IsValid() || Target->GetMaterial(S.Index)!=S.MID.Get();});
    for(int32 I=0;I<Target->GetNumMaterials();++I)
    {
        auto* Current=Target->GetMaterial(I);if(!Current)continue;
        UTexture* Default=nullptr;if(!Current->GetTextureParameterValue(FMaterialParameterInfo(TEXT("PuddleRegionMask")),Default))continue;
        auto* MID=Cast<UMaterialInstanceDynamic>(Current);
        if(!Slots.ContainsByPredicate([I,MID](const FSlot& S){return S.Index==I && S.MID==MID;}))
        {
            FSlot S;S.Index=I;S.Original=Current;S.Previous=Default;S.Created=!MID;
            Current->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PuddleUVEnabled")),S.Enabled);
            Current->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PuddleUVChannel")),S.Channel);
            Current->GetVectorParameterValue(FMaterialParameterInfo(TEXT("PuddleUVBounds")),S.Bounds);
            if(!MID)MID=Target->CreateDynamicMaterialInstance(I);if(!MID)continue;S.MID=MID;Slots.Add(S);
        }
        MID->SetTextureParameterValue(TEXT("PuddleRegionMask"),Texture);MID->SetScalarParameterValue(TEXT("PuddleUVEnabled"),1);MID->SetScalarParameterValue(TEXT("PuddleUVChannel"),Mask->UVChannel);
        MID->SetVectorParameterValue(TEXT("PuddleUVBounds"),FLinearColor(Mask->MinXY.X,Mask->MinXY.Y,Mask->SizeXY.X,Mask->SizeXY.Y));
    }
    Retained.Reset();for(auto& S:Slots){if(S.Original.IsValid())Retained.Add(S.Original.Get());if(S.Previous.IsValid())Retained.Add(S.Previous.Get());}
    Status=FString::Printf(TEXT("UV%d，%d材质槽，独立物体Mask"),Mask->UVChannel,Slots.Num());
}
void UPuddleUVBindingComponent::Restore()
{
    for(auto& S:Slots)if(Target && S.MID.IsValid() && Target->GetMaterial(S.Index)==S.MID.Get())
    {
        if(S.Created)Target->SetMaterial(S.Index,S.Original.Get());
        else{S.MID->SetTextureParameterValue(TEXT("PuddleRegionMask"),S.Previous.Get());S.MID->SetScalarParameterValue(TEXT("PuddleUVEnabled"),S.Enabled);S.MID->SetScalarParameterValue(TEXT("PuddleUVChannel"),S.Channel);S.MID->SetVectorParameterValue(TEXT("PuddleUVBounds"),S.Bounds);}
    }
    Slots.Reset();Retained.Reset();Texture=nullptr;bPreview=false;Loaded=nullptr;
}
