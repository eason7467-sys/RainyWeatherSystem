#include "PuddleUVSession.h"
#include "PuddleMaskAsset.h"
#include "PuddleUVBindingComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Editor.h"
#include "Misc/Crc.h"
#include "Misc/ScopedSlowTask.h"

static PuddleMask::Image AssetImage(UPuddleMaskAsset* Asset)
{
    PuddleMask::Image Image;Image.Width=Image.Height=Asset->Resolution;Image.MinX=Asset->MinXY.X;Image.MinY=Asset->MinXY.Y;Image.SizeX=Asset->SizeXY.X;Image.SizeY=Asset->SizeXY.Y;
    Image.Pixels.assign(Asset->Pixels.GetData(),Asset->Pixels.GetData()+Asset->Pixels.Num());return Image;
}
void FPuddleUVSession::SelectAllTargets()
{
    if(!CanEdit())return;End();FString Info;if(!PuddleUV::InstallMaterial(Info)){Status=Info;return;}
    SelectedTargets.Reset();auto* World=GEditor->GetEditorWorldContext().World();
    for(TActorIterator<AActor> It(World);It;++It)
    {
        if(It->IsActorBeingDestroyed() || It->IsEditorOnly())continue;
        TInlineComponentArray<UStaticMeshComponent*> Components(*It);
        for(auto* Component:Components)if(Component && Component->GetStaticMesh() && !Component->IsA<UInstancedStaticMeshComponent>() && PuddleUV::HasCompatibleMaterial(Component))SelectedTargets.Add(Component);
    }
    Status=FString::Printf(TEXT("已全选%d个适配物体组件（仅已加载场景）；点击油漆桶将其有效UV全部填成当前灰度，整批一次撤销。"),SelectedTargets.Num());
}
void FPuddleUVSession::ClearTargetSelection(){SelectedTargets.Reset();Status=TEXT("已取消全选；油漆桶恢复为点击位置的四邻域连通填充。");}
void FPuddleUVSession::Bucket(){if(SelectedTargets.IsEmpty())Tool=Fill;else FillSelected();}

void FPuddleUVSession::WriteBatchAsset(UPuddleMaskAsset* Asset,const PuddleMask::Image& Image)
{
    if(!Asset)return;
    if(!BatchSaved.Contains(Asset))
    {
        auto Saved=MakeShared<FBatchSaved>(AssetImage(Asset),FCrc::MemCrc32(Asset->Pixels.GetData(),Asset->Pixels.Num()),Asset->GetOutermost()->IsDirty());BatchSaved.Add(Asset,Saved);
    }
    auto Saved=BatchSaved[Asset];Asset->Pixels.SetNumUninitialized(Image.Pixels.size());FMemory::Memcpy(Asset->Pixels.GetData(),Image.Pixels.data(),Image.Pixels.size());
    Saved->Dirty=FCrc::MemCrc32(Asset->Pixels.GetData(),Asset->Pixels.Num())!=Saved->CRC;Asset->GetOutermost()->SetDirtyFlag(Saved->WasDirty || Saved->Dirty);
    for(int I=0;I<Docs.Num();++I)if(Docs[I]->Asset==Asset){auto& D=*Docs[I];D.Image=Image;D.SavedCRC=Saved->CRC;D.bDirty=Saved->Dirty;Upload(I);return;}
    RefreshBatchPreview(Asset);
}
void FPuddleUVSession::RefreshBatchPreview(UPuddleMaskAsset* Asset)
{
    RefreshScenePreviews(Asset);
}
void FPuddleUVSession::RefreshScenePreviews(UPuddleMaskAsset* ChangedAsset)
{
    if(!bPreview || !GEditor || GEditor->PlayWorld)return;
    UWorld* World=GEditor->GetEditorWorldContext().World();
    auto Usable=[World](UPuddleUVBindingComponent* B)
    {
        return IsValid(B) && !B->IsTemplate() && B->IsRegistered() && B->GetWorld()==World
            && IsValid(B->Target) && B->Target->IsRegistered() && B->Target->GetWorld()==World
            && B->GetOwner() && !B->GetOwner()->IsActorBeingDestroyed()
            && IsValid(B->Mask) && B->Mask->bMeshUV && B->Mask->IsValidMask()
            && B->Target->GetStaticMesh()==B->Mask->PaintMesh;
    };
    auto Editing=[this](UPuddleUVBindingComponent* B)
    {
        return Docs.ContainsByPredicate([B](const auto& D){return D->Binding==B || D->Component==B->Target;});
    };
    // Keep discovery separate from Add(): previewing must never prepare assets,
    // rasterize UVs, replace an unsaved edit document, or add an undo action.
    for(int I=BatchPreviews.Num()-1;I>=0;--I)
    {
        auto& D=*BatchPreviews[I];auto* B=D.Binding.Get();
        if(!Usable(B) || Editing(B) || D.Component!=B->Target || D.Asset!=B->Mask)
        {
            Overlay(D,false);if(IsValid(B))B->Restore();BatchPreviews.RemoveAt(I);
        }
    }
    struct FSharedPreviewTex { TWeakObjectPtr<UTexture2D> Tex; uint32 Crc = 0; int32 Res = 0; };
    static TMap<TWeakObjectPtr<UPuddleMaskAsset>, FSharedPreviewTex> SharedPreviewCache;

    TSet<UStaticMeshComponent*> Seen;
    TMap<UPuddleMaskAsset*, UTexture2D*> PassResolved;
    for(TObjectIterator<UPuddleUVBindingComponent> It;It;++It)
    {
        auto* B=*It;if(!Usable(B) || Editing(B) || Seen.Contains(B->Target))continue;Seen.Add(B->Target);
        auto* Existing=BatchPreviews.FindByPredicate([B](const auto& D){return D->Binding==B;});
        TSharedPtr<FPuddleUVDocument> Ptr;
        bool bIsNew=false;
        if(Existing)Ptr=*Existing;
        else
        {
            Ptr=MakeShared<FPuddleUVDocument>();Ptr->Component=B->Target;Ptr->Binding=B;Ptr->Asset=B->Mask;
            BatchPreviews.Add(Ptr);
            bIsNew=true;
        }
        auto& D=*Ptr;auto* Asset=B->Mask.Get();
        D.Image.MinX=Asset->MinXY.X;D.Image.MinY=Asset->MinXY.Y;D.Image.SizeX=Asset->SizeXY.X;D.Image.SizeY=Asset->SizeXY.Y;

        UTexture2D* SharedTex=nullptr;
        if(UTexture2D** FoundInPass=PassResolved.Find(Asset))
        {
            SharedTex=*FoundInPass;
        }
        else
        {
            FSharedPreviewTex& Entry=SharedPreviewCache.FindOrAdd(Asset);
            const bool bNeedRecreate=(!Entry.Tex.IsValid() || Entry.Res!=Asset->Resolution || Asset==ChangedAsset);
            uint32 CurCrc=Entry.Crc;
            if(bNeedRecreate || !Entry.Tex.IsValid())
            {
                CurCrc=FCrc::MemCrc32(Asset->Pixels.GetData(),Asset->Pixels.Num());
            }
            if(!Entry.Tex.IsValid() || Entry.Res!=Asset->Resolution || (Asset==ChangedAsset && CurCrc!=Entry.Crc) || (Asset==ChangedAsset))
            {
                UTexture2D* NewTex=UTexture2D::CreateTransient(Asset->Resolution,Asset->Resolution,PF_G8,NAME_None,MakeArrayView(Asset->Pixels));
                NewTex->SRGB=false;NewTex->NeverStream=true;NewTex->CompressionSettings=TC_Grayscale;
                NewTex->Filter=TF_Bilinear;NewTex->AddressX=NewTex->AddressY=TA_Clamp;NewTex->UpdateResource();
                Entry.Tex=NewTex;Entry.Crc=CurCrc;Entry.Res=Asset->Resolution;
            }
            SharedTex=Entry.Tex.Get();
            PassResolved.Add(Asset,SharedTex);
        }

        const bool bTexChanged=(D.Texture.Get()!=SharedTex || Asset==ChangedAsset);
        D.Texture=SharedTex;
        if(bIsNew || bTexChanged || D.bOverlaid!=bShowOverlay)
        {
            B->Preview(D.Texture);B->RefreshBinding();Overlay(D,bShowOverlay);
        }
    }
}
void FPuddleUVSession::FillSelected()
{
    if(!CanEdit() || SelectedTargets.IsEmpty())return;End();Preview(true);FAction Action;int Changed=0,Failed=0;bool Cancelled=false,TooLarge=false;FString Errors;
    FScopedSlowTask Progress(SelectedTargets.Num(),FText::FromString(TEXT("油漆桶：填充全选物体的有效UV")));if(!IsRunningCommandlet())Progress.MakeDialog(true);
    auto* World=GEditor->GetEditorWorldContext().World();const uint8 TargetValue=uint8(FMath::RoundToInt(FMath::Clamp(Value,0.f,1.f)*255));
    for(auto Weak:SelectedTargets)
    {
        if(Progress.ShouldCancel()){Cancelled=true;break;}
        auto* Component=Weak.Get();Progress.EnterProgressFrame(1);if(!Component || Component->GetWorld()!=World || !PuddleUV::HasCompatibleMaterial(Component))continue;
        int Doc=INDEX_NONE;for(int I=0;I<Docs.Num();++I)if(Docs[I]->Component==Component){Doc=I;break;}
        UPuddleUVBindingComponent* Binding=nullptr;FString Error;PuddleMask::Image Local;FPuddleUVSurface Surface;PuddleMask::Image* Image=nullptr;FPuddleUVSurface* Domain=nullptr;
        if(Doc!=INDEX_NONE)
        {
            auto& D=*Docs[Doc];Binding=D.Binding;
            if(D.Asset!=Binding->Mask){D.Asset=Binding->Mask;D.SavedCRC=FCrc::MemCrc32(D.Asset->Pixels.GetData(),D.Asset->Pixels.Num());D.bDirty=FCrc::MemCrc32(D.Image.Pixels.data(),D.Image.Pixels.size())!=D.SavedCRC;}
            Image=&D.Image;Domain=D.Surface.Get();
        }
        else
        {
            if(!PuddleUV::Prepare(Component,Binding,Error)){++Failed;Errors+=Component->GetOwner()->GetActorLabel()+TEXT(": ")+Error+TEXT("\n");continue;}
            auto* Asset=Binding->Mask.Get();if(!Surface.Build(Asset->PaintMesh,Asset->UVChannel,Error) || !Surface.Raster(Asset->Resolution,Error)){++Failed;Errors+=Error+TEXT("\n");continue;}
            Local=AssetImage(Asset);Image=&Local;Domain=&Surface;
        }
        auto Before=PuddleMask::Snapshot(*Image);bool Any=false;
        for(size_t I=0;I<Image->Pixels.size();++I)if(Domain->TexelTriangle[I]!=INDEX_NONE && Image->Pixels[I]!=TargetValue){Image->Pixels[I]=TargetValue;Any=true;}
        if(!Any)continue;
        FChange Change{Doc,std::move(Before),PuddleMask::Snapshot(*Image),Binding->Mask};Action.Bytes+=Change.Before.Data.size()+Change.After.Data.size();Action.Changes.push_back(std::move(Change));
        if(Doc!=INDEX_NONE){Docs[Doc]->bDirty=FCrc::MemCrc32(Image->Pixels.data(),Image->Pixels.size())!=Docs[Doc]->SavedCRC;Upload(Doc);}else WriteBatchAsset(Binding->Mask,*Image);
        ++Changed;if(Action.Bytes>128*1024*1024){TooLarge=true;break;}
    }
    Cancelled|=Progress.ShouldCancel();
    if(Cancelled || TooLarge)
    {
        for(auto& Change:Action.Changes)ApplyChange(Change,false);
        Status=TooLarge?TEXT("整批超过128MiB撤销上限，填充已全部还原；请减少目标数量。"):TEXT("填充已取消，像素全部还原，不产生撤销记录；首次准备的新Mask仍保留。");return;
    }
    AppendAction(std::move(Action));Status=FString::Printf(TEXT("已将%d个物体填为%.3f，失败%d；整批一次撤销，Ctrl+S保存Mask，再保存关卡。"),Changed,TargetValue/255.f,Failed);
    if(Failed)Status+=TEXT("\n")+Errors;
}
