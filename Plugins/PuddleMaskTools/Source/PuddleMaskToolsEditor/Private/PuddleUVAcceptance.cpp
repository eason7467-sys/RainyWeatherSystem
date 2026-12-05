#include "PuddleMaskEditorLibrary.h"
#include "PuddleUVSession.h"
#include "PuddleMaskAsset.h"
#include "PuddleUVBindingComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshCompiler.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Misc/Crc.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Framework/Docking/TabManager.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

FString UPuddleMaskEditorLibrary::InstallUVInterface(){FString R;PuddleUV::InstallMaterial(R);return R;}
void UPuddleMaskEditorLibrary::OpenUVPainter(){if(!IsRunningCommandlet())FGlobalTabmanager::Get()->TryInvokeTab(FName(TEXT("TA_PuddleMask")));}
FString UPuddleMaskEditorLibrary::PrepareSceneUVMasks()
{
    if(!GEditor)return TEXT("FAIL requires editor");FString Info;if(!PuddleUV::InstallMaterial(Info))return Info;
    auto Result=PuddleUV::PrepareScene(GEditor->GetEditorWorldContext().World());return Result.Summary()+TEXT("\n")+Result.Details;
}
FString UPuddleMaskEditorLibrary::UVPainterStatus()
{
    if(!GPuddleUV)return TEXT("No UV session");FString S=FString::Printf(TEXT("docs=%d dirty=%d undo=%llu redo=%llu preview=%d scene_previews=%d\n"),GPuddleUV->Docs.Num(),GPuddleUV->Dirty(),(uint64)GPuddleUV->ActionCursor,(uint64)(GPuddleUV->Actions.size()-GPuddleUV->ActionCursor),GPuddleUV->bPreview,GPuddleUV->BatchPreviews.Num());
    for(auto& D:GPuddleUV->Docs)S+=FString::Printf(TEXT("%s UV%d crc=%u dirty=%d overlay=%d asset=%s\n"),D->Component.IsValid()?*D->Component->GetOwner()->GetActorLabel():TEXT("deleted"),D->Asset->UVChannel,FCrc::MemCrc32(D->Image.Pixels.data(),D->Image.Pixels.size()),D->bDirty,D->bOverlaid,*D->Asset->GetPathName());return S+GPuddleUV->Status;
}
FString UPuddleMaskEditorLibrary::RunUVPreviewRecoveryChecks()
{
    if(!GEditor || GEditor->PlayWorld)return TEXT("FAIL requires idle editor");
    if(GPuddleUV && (GPuddleUV->Job || GPuddleUV->bStroke))return TEXT("FAIL finish the active stroke/fill first");
    UWorld* World=GEditor->GetEditorWorldContext().World();
    TArray<UPuddleUVBindingComponent*> Bindings;TSet<UStaticMeshComponent*> Targets;
    TMap<UPuddleMaskAsset*,uint32> CRCs;TMap<UPackage*,bool> Dirty;
    for(TObjectIterator<UPuddleUVBindingComponent> It;It;++It)
    {
        auto* B=*It;
        if(!IsValid(B) || B->IsTemplate() || !B->IsRegistered() || B->GetWorld()!=World || !IsValid(B->Target)
            || !B->Target->IsRegistered() || !IsValid(B->Mask) || !B->Mask->bMeshUV || !B->Mask->IsValidMask()
            || B->Target->GetStaticMesh()!=B->Mask->PaintMesh || Targets.Contains(B->Target))continue;
        Targets.Add(B->Target);Bindings.Add(B);auto* A=B->Mask.Get();
        CRCs.Add(A,FCrc::MemCrc32(A->Pixels.GetData(),A->Pixels.Num()));Dirty.Add(A->GetOutermost(),A->GetOutermost()->IsDirty());
        Dirty.Add(B->GetOwner()->GetOutermost(),B->GetOwner()->GetOutermost()->IsDirty());
    }
    if(Bindings.IsEmpty())return TEXT("FAIL no existing UV bindings in the loaded editor world");
    FString Log;int Checks=0,Failures=0;
    auto Check=[&](bool B,const FString& Name){++Checks;if(!B)++Failures;Log+=(B?TEXT("PASS "):TEXT("FAIL "))+Name+TEXT("\n");};
    const bool Resume=GPuddleUV && GPuddleUV->bPreview;
    const FString BeforeStatus=UVPainterStatus();
    if(GPuddleUV)GPuddleUV->Preview(false);
    TMap<UStaticMeshComponent*,TArray<UMaterialInterface*>> Materials;
    TMap<UStaticMeshComponent*,TArray<TObjectPtr<UMaterialInterface>>> Overlays;
    for(auto* B:Bindings)
    {
        TArray<UMaterialInterface*> M;for(int I=0;I<B->Target->GetNumMaterials();++I)M.Add(B->Target->GetMaterial(I));
        Materials.Add(B->Target,M);Overlays.Add(B->Target,B->Target->MaterialSlotsOverlayMaterial);
    }
    TSharedPtr<FPuddleUVSession> S=MakeShared<FPuddleUVSession>();S->Preview(true);
    Check(S->Docs.IsEmpty() && S->BatchPreviews.Num()==Bindings.Num(),TEXT("entry discovers all loaded bindings without edit documents"));
    TMap<UPuddleUVBindingComponent*,UTexture2D*> Textures;
    for(auto& D:S->BatchPreviews)
    {
        Textures.Add(D->Binding,D->Texture);auto* A=D->Asset.Get();
        Check(!D->Surface && D->Image.Pixels.empty(),TEXT("scene preview has no UV raster or CPU paint cache"));
        const auto& Mip=D->Texture->GetPlatformData()->Mips[0];const void* Data=Mip.BulkData.LockReadOnly();
        const bool Matches=Data && FCrc::MemCrc32(Data,A->Pixels.Num())==CRCs[A];Mip.BulkData.Unlock();
        Check(Matches,TEXT("preview texture preserves the saved grayscale values"));
        bool BoundCorrectly=true;int CompatibleSlots=0;
        for(int I=0;I<D->Component->GetNumMaterials();++I)
        {
            UTexture* Bound=nullptr;auto* Material=D->Component->GetMaterial(I);
            if(Material && Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("PuddleRegionMask")),Bound))
            {++CompatibleSlots;BoundCorrectly&=Bound==D->Texture;}
        }
        Check(CompatibleSlots>0 && BoundCorrectly,TEXT("existing receiver binds the preview before any stroke"));
    }
    S->LastBindingTime=0;S->Tick();
    bool Same=true;for(auto& D:S->BatchPreviews)Same&=Textures.FindRef(D->Binding)==D->Texture;
    Check(Same,TEXT("periodic discovery reuses cached textures"));
    auto* Candidate=Bindings[0];auto* SavedMask=Candidate->Mask.Get();
    Candidate->Mask=nullptr;S->LastBindingTime=0;S->Tick();
    Check(!S->BatchPreviews.ContainsByPredicate([Candidate](const auto& D){return D->Binding==Candidate;}),TEXT("invalidated binding is removed from preview"));
    Candidate->Mask=SavedMask;S->LastBindingTime=0;S->Tick();
    Check(S->BatchPreviews.Num()==Bindings.Num(),TEXT("a newly available binding is discovered without painting"));
    S->Preview(false);S->Preview(true);
    Check(S->BatchPreviews.Num()==Bindings.Num(),TEXT("exit and re-entry restore every existing mask"));
    S->Preview(false);
    auto Edit=MakeShared<FPuddleUVDocument>();Edit->Component=Candidate->Target;Edit->Binding=Candidate;Edit->Asset=SavedMask;
    Edit->Image.Width=Edit->Image.Height=SavedMask->Resolution;
    Edit->Image.MinX=SavedMask->MinXY.X;Edit->Image.MinY=SavedMask->MinXY.Y;Edit->Image.SizeX=SavedMask->SizeXY.X;Edit->Image.SizeY=SavedMask->SizeXY.Y;
    Edit->Image.Pixels.assign(SavedMask->Pixels.GetData(),SavedMask->Pixels.GetData()+SavedMask->Pixels.Num());
    Edit->Image.Pixels[0]^=1;Edit->bDirty=true;
    Edit->Texture=UTexture2D::CreateTransient(SavedMask->Resolution,SavedMask->Resolution,PF_G8,NAME_None,
        TConstArrayView<uint8>(Edit->Image.Pixels.data(),int32(Edit->Image.Pixels.size())));Edit->Texture->SRGB=false;Edit->Texture->UpdateResource();
    const uint32 UnsavedCRC=FCrc::MemCrc32(Edit->Image.Pixels.data(),Edit->Image.Pixels.size());
    S->Docs.Add(Edit);S->Preview(true);S->LastBindingTime=0;S->Tick();
    Check(S->BatchPreviews.Num()==Bindings.Num()-1 && Edit->bDirty && FCrc::MemCrc32(Edit->Image.Pixels.data(),Edit->Image.Pixels.size())==UnsavedCRC,
        TEXT("unsaved edit document takes precedence over persisted pixels"));
    Check(S->Actions.empty() && S->Pending.IsEmpty(),TEXT("preview creates no brush action or undo record"));
    S->Preview(false);S.Reset();
    for(auto* B:Bindings)
    {
        bool Restored=B->Target->MaterialSlotsOverlayMaterial==Overlays[B->Target];
        const auto& M=Materials[B->Target];for(int I=0;I<M.Num();++I)Restored&=B->Target->GetMaterial(I)==M[I];
        Check(Restored,TEXT("exit restores the original material slots and overlays"));
    }
    for(auto& Pair:CRCs)Check(FCrc::MemCrc32(Pair.Key->Pixels.GetData(),Pair.Key->Pixels.Num())==Pair.Value,TEXT("mask asset pixels are unchanged"));
    for(auto& Pair:Dirty)Check(Pair.Key->IsDirty()==Pair.Value,TEXT("package dirty state is unchanged"));
    if(GPuddleUV)GPuddleUV->Preview(Resume);
    Check(BeforeStatus==UVPainterStatus(),TEXT("user session documents, dirty state and undo/redo history are preserved"));
    return FString::Printf(TEXT("checks=%d failures=%d bindings=%d\n"),Checks,Failures,Bindings.Num())+Log;
}
FString UPuddleMaskEditorLibrary::RunUVAcceptanceChecks()
{
    if(!GEditor || GEditor->PlayWorld)return TEXT("FAIL requires idle editor");auto* W=GEditor->GetEditorWorldContext().World();if(!W->GetMapName().Contains(TEXT("UV_Acceptance")))return TEXT("FAIL use a UV_Acceptance test map");
    FString Log,Install;if(!PuddleUV::InstallMaterial(Install))return TEXT("FAIL ")+Install;Log+=Install+TEXT("\n");
    int Checks=0,Failures=0;auto Check=[&](bool B,const TCHAR* Name){++Checks;if(!B)++Failures;Log+=FString(B?TEXT("PASS "):TEXT("FAIL "))+Name+TEXT("\n");};
    auto S=MakeShared<FPuddleUVSession>();TArray<UStaticMeshComponent*> Components;auto* Mesh=LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Plane.Plane"));auto* Parent=LoadObject<UMaterial>(nullptr,TEXT("/Game/RainyWeather/Materials/Master/M_Opaque.M_Opaque"));
    for(int I=0;I<4;++I)
    {
        auto* A=W->SpawnActor<AStaticMeshActor>(FVector(I<3?(I-1)*500:0,0,I==3?350:0),FRotator::ZeroRotator);A->SetActorLabel(FString::Printf(TEXT("UV_Receiver_%d"),I));auto* C=A->GetStaticMeshComponent();C->SetStaticMesh(Mesh);C->SetWorldScale3D(FVector(4,4,1));C->SetMaterial(0,Parent);Components.Add(C);int Doc=S->Add(C);Check(Doc==I,TEXT("independent document preparation"));if(Doc==INDEX_NONE)return TEXT("FAIL preparation: ")+S->Status;
    }
    Check(S->Docs[0]->Asset!=S->Docs[1]->Asset && S->Docs[1]->Asset!=S->Docs[3]->Asset,TEXT("one asset per placed component"));
    Check(S->Docs[0]->Asset->PaintMesh==S->Docs[1]->Asset->PaintMesh,TEXT("shared mesh does not require shared mask"));
    FPuddleUVHit Hit;S->PickRay(FVector(0,0,1000),FVector(0,0,-1),Hit);Check(Hit.Doc==3,TEXT("top view hits top floor only"));S->Radius=70;S->Softness=.4f;
    S->Begin(Hit,false);S->End();bool TopPaint=false,BottomClean=true;for(uint8 P:S->Docs[3]->Image.Pixels)TopPaint|=P!=0;for(uint8 P:S->Docs[1]->Image.Pixels)BottomClean&=P==0;Check(TopPaint&&BottomClean,TEXT("upper floor paint never touches lower floor"));S->Undo();
    const auto Peak = [&S]() {
        const auto& Pixels = S->Docs[3]->Image.Pixels;
        return *std::max_element(Pixels.begin(), Pixels.end());
    };
    S->Strength = .5f;
    S->Value = .8f;
    S->Begin(Hit, false, .25f);
    S->End();
    const uint8 Light = Peak();
    S->Undo();
    S->Begin(Hit, false);
    S->End();
    const uint8 Mouse = Peak();
    S->Undo();
    S->Begin(Hit, false, 1.f);
    S->End();
    const uint8 Firm = Peak();
    Check(Light == 51 && Mouse == 102 && Firm == 204, TEXT("pen pressure replaces brush strength while retaining the target gray"));
    S->Undo();
    S->Shape = PuddleMask::BrushShape::Irregular;
    S->Begin(Hit, false, 0.f);
    Check(Peak() == 0, TEXT("zero pen pressure leaves the mask untouched"));
    S->Move(Hit, .5f);
    S->End();
    Check(Peak() > 0 && S->ActionCursor == 1, TEXT("a stamp waits for pressure when contact begins at zero"));
    S->Undo();
    Check(Peak() == 0, TEXT("pressure stroke restores the original mask with one undo"));
    S->Shape = PuddleMask::BrushShape::Round;
    S->Strength = S->Value = 1.f;
    S->Tool=FPuddleUVSession::Fill;S->Begin(Hit,false);Check(S->Job.IsValid(),TEXT("3D oil bucket starts from nearest hit"));
    if(S->Job){S->Future.Wait();S->Tick();}
    bool Filled=false;BottomClean=true;for(uint8 P:S->Docs[3]->Image.Pixels)Filled|=P==255;for(uint8 P:S->Docs[1]->Image.Pixels)BottomClean&=P==0;
    Check(Filled && BottomClean && S->ActionCursor==1,TEXT("3D oil bucket fills only hit object's mask as one action"));S->Undo();S->Tool=FPuddleUVSession::Brush;
    S->Select(0);FPuddleUVHit A;S->PickUV(FVector2D(.5,.5),A);S->Begin(A,false);S->Gap();S->Select(1);FPuddleUVHit B;S->PickUV(FVector2D(.5,.5),B);S->Move(B);S->Gap();S->Select(2);FPuddleUVHit C;S->PickUV(FVector2D(.5,.5),C);S->Move(C);S->End();Check(S->ActionCursor==1,TEXT("three objects and two gaps create one undo action"));
    bool Painted=true;for(int I=0;I<3;++I){bool Any=false;for(auto P:S->Docs[I]->Image.Pixels)Any|=P!=0;Painted&=Any;}Check(Painted,TEXT("stroke continues after both gaps"));S->Undo();bool Cleared=true;for(int I=0;I<3;++I)for(auto P:S->Docs[I]->Image.Pixels)Cleared&=P==0;Check(Cleared,TEXT("one undo restores all three objects"));S->Redo();Check(S->ActionCursor==1,TEXT("multi-object redo"));
    S->Select(0);auto Before=S->Docs[0]->Image;S->Begin(A,true);S->Cancel();Check(S->Docs[0]->Image.Same(Before),TEXT("cancel restores stroke"));
    S->Undo();S->Begin(A,false);S->End();Check(S->Actions.size()==S->ActionCursor,TEXT("new edit removes redo branch"));
    FPuddleUVHit Outside;Check(!S->PickUV(S->Docs[0]->Surface->Min-FVector2D(1,1),Outside),TEXT("UV canvas outside rejected"));
    auto* Existing=Components[0]->CreateDynamicMaterialInstance(0);Existing->SetScalarParameterValue(TEXT("WetDarken"),.777f);UTexture* Previous=nullptr;Existing->GetTextureParameterValue(FMaterialParameterInfo(TEXT("PuddleRegionMask")),Previous);
    S->Preview(true);Check(Components[0]->GetMaterial(0)==Existing,TEXT("existing weather MID reused"));float Sentinel=0;Existing->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WetDarken")),Sentinel);Check(FMath::IsNearlyEqual(Sentinel,.777f),TEXT("weather scalar preserved"));Check(S->Docs[0]->bOverlaid,TEXT("editor-only overlay enabled"));S->Preview(false);
    UTexture* Restored=nullptr;Existing->GetTextureParameterValue(FMaterialParameterInfo(TEXT("PuddleRegionMask")),Restored);Check(Restored==Previous && !S->Docs[0]->bOverlaid,TEXT("temporary texture and overlay restored before save/PIE"));
    Components[0]->SetMaterial(0,Parent);Check(S->SaveAll(),TEXT("all object masks save"));
    // Force an overlapping source UV channel. The generator must preserve this source.
    FString Package=TEXT("/Game/RainyWeather/PuddleMasks/UV_Acceptance/SM_OverlapSource_")+FGuid::NewGuid().ToString(EGuidFormats::Digits);auto* Overlap=DuplicateObject<UStaticMesh>(Mesh,CreatePackage(*Package),*FPackageName::GetLongPackageAssetName(Package));Overlap->SetFlags(RF_Public|RF_Standalone);
    auto* MD=Overlap->GetMeshDescription(0);FStaticMeshAttributes Attr(*MD);auto UV=Attr.GetVertexInstanceUVs();UV.SetNumChannels(1);for(FTriangleID ID:MD->Triangles().GetElementIDs()){auto V=MD->GetTriangleVertexInstances(ID);UV.Set(V[0],0,FVector2f(0,0));UV.Set(V[1],0,FVector2f(1,0));UV.Set(V[2],0,FVector2f(0,1));}Overlap->CommitMeshDescription(0);Overlap->GetSourceModel(0).BuildSettings.bGenerateLightmapUVs=false;Overlap->Build(false);FStaticMeshCompilingManager::Get().FinishCompilation({Overlap});FAssetRegistryModule::AssetCreated(Overlap);PuddleUV::Save(Overlap);
    auto* OA=W->SpawnActor<AStaticMeshActor>(FVector(1200,0,0),FRotator::ZeroRotator);OA->SetActorLabel(TEXT("UV_Overlap_Generated"));auto* OC=OA->GetStaticMeshComponent();OC->SetStaticMesh(Overlap);OC->SetMaterial(0,Parent);int OD=S->Add(OC);Check(OD!=INDEX_NONE,TEXT("overlap automatically generates unique UV"));
    if(OD!=INDEX_NONE){auto* Asset=S->Docs[OD]->Asset.Get();Check(Asset->PaintMesh!=Overlap && Asset->UVChannel==1,TEXT("generated UV uses a separate mesh and channel"));Check(Overlap->GetNumUVChannels(0)==1,TEXT("original UV channel count unchanged"));auto* NewMD=Asset->PaintMesh->GetMeshDescription(0);Check(NewMD->Vertices().Num()==MD->Vertices().Num() && NewMD->Triangles().Num()==MD->Triangles().Num(),TEXT("geometry topology preserved"));}
    // Batch creation is opt-in, selective, idempotent and preserves saved pixels.
    auto* BatchActor=W->SpawnActor<AStaticMeshActor>(FVector(1800,0,0),FRotator::ZeroRotator);BatchActor->SetActorLabel(TEXT("UV_Batch_New"));auto* BatchComponent=BatchActor->GetStaticMeshComponent();BatchComponent->SetStaticMesh(Mesh);BatchComponent->SetMaterial(0,Parent);
    auto* PlainActor=W->SpawnActor<AStaticMeshActor>(FVector(2300,0,0),FRotator::ZeroRotator);PlainActor->GetStaticMeshComponent()->SetStaticMesh(Mesh);
    auto* InstanceActor=W->SpawnActor<AActor>();auto* Instance=NewObject<UInstancedStaticMeshComponent>(InstanceActor);InstanceActor->AddInstanceComponent(Instance);InstanceActor->SetRootComponent(Instance);Instance->SetStaticMesh(Mesh);Instance->SetMaterial(0,Parent);Instance->RegisterComponent();
    auto SavedPixels=S->Docs[0]->Asset->Pixels;auto* SavedAsset=S->Docs[0]->Asset.Get();
    auto FirstBatch=PuddleUV::PrepareScene(W,false);Check(FirstBatch.Created==1 && FirstBatch.Failed==0 && FirstBatch.Skipped==1,TEXT("batch creates only compatible ordinary mesh mask"));
    auto FindBinding=[](UStaticMeshComponent* Component){TInlineComponentArray<UPuddleUVBindingComponent*> All(Component->GetOwner());for(auto* Binding:All)if(Binding->Target==Component)return Binding;return (UPuddleUVBindingComponent*)nullptr;};
    auto* BatchBinding=FindBinding(BatchComponent);Check(BatchBinding && BatchBinding->Mask && BatchBinding->Mask!=SavedAsset,TEXT("batch component gets independent mask"));Check(!FindBinding(PlainActor->GetStaticMeshComponent()) && !FindBinding(Instance),TEXT("incompatible decoration and instanced mesh unchanged"));
    auto SecondBatch=PuddleUV::PrepareScene(W,false);Check(SecondBatch.Created==0 && SecondBatch.Forked==0 && SecondBatch.Failed==0,TEXT("repeating batch never duplicates valid masks"));Check(S->Docs[0]->Asset==SavedAsset && SavedAsset->Pixels==SavedPixels,TEXT("batch preserves existing painted asset and pixels"));
    // A copied binding must fork pixels instead of linking both placed objects.
    auto* CopyActor=W->SpawnActor<AStaticMeshActor>(FVector(2800,0,0),FRotator::ZeroRotator);auto* CopyComponent=CopyActor->GetStaticMeshComponent();CopyComponent->SetStaticMesh(SavedAsset->PaintMesh);CopyComponent->SetMaterial(0,Parent);auto* CopyBinding=NewObject<UPuddleUVBindingComponent>(CopyActor);CopyActor->AddInstanceComponent(CopyBinding);CopyBinding->Target=CopyComponent;CopyBinding->Mask=SavedAsset;CopyBinding->RegisterComponent();
    auto CopyBatch=PuddleUV::PrepareScene(W,false);Check(CopyBatch.Forked==1 && CopyBatch.Created==0 && CopyBatch.Failed==0,TEXT("copied actor receives independent mask on batch"));Check(CopyBinding->Mask!=S->Docs[0]->Binding->Mask && CopyBinding->Mask->Pixels==SavedPixels,TEXT("fork preserves copied painting"));
    auto* AutoActor=W->SpawnActor<AStaticMeshActor>(FVector(3300,0,0),FRotator::ZeroRotator);auto* AutoComponent=AutoActor->GetStaticMeshComponent();AutoComponent->SetStaticMesh(Overlap);AutoComponent->SetMaterial(0,Parent);
    S->SelectAllTargets();Check(S->SelectedTargets.Num()==8,TEXT("select all includes only compatible ordinary mesh components"));Check(!FindBinding(AutoComponent),TEXT("select all alone does not create mask assets"));
    TMap<UStaticMeshComponent*,std::vector<uint8_t>> BeforeFill;
    auto EffectivePixels=[&](UStaticMeshComponent* Component)->std::vector<uint8_t>{for(auto& D:S->Docs)if(D->Component==Component)return D->Image.Pixels;auto* Binding=FindBinding(Component);if(!Binding)return std::vector<uint8_t>(2048*2048,0);return std::vector<uint8_t>(Binding->Mask->Pixels.GetData(),Binding->Mask->Pixels.GetData()+Binding->Mask->Pixels.Num());};
    for(auto Weak:S->SelectedTargets)BeforeFill.Add(Weak.Get(),EffectivePixels(Weak.Get()));
    size_t BeforeCursor=S->ActionCursor;S->Value=.4f;S->Bucket();Check(S->ActionCursor==BeforeCursor+1,TEXT("select all then bucket is one history action"));
    bool AllFilled=true,OutsideBlack=true;
    for(auto Weak:S->SelectedTargets){auto* Binding=FindBinding(Weak.Get());if(!Binding){AllFilled=false;continue;}auto Pixels=EffectivePixels(Weak.Get());FPuddleUVSurface Coverage;FString Error;Coverage.Build(Binding->Mask->PaintMesh,Binding->Mask->UVChannel,Error);Coverage.Raster(2048,Error);for(int I=0;I<Coverage.TexelTriangle.Num();++I)if(Coverage.TexelTriangle[I]!=INDEX_NONE)AllFilled&=Pixels[I]==102;else OutsideBlack&=Pixels[I]==0;}
    Check(AllFilled && OutsideBlack,TEXT("group fill uses current gray value and excludes UV exterior"));Check(FindBinding(AutoComponent) && FindBinding(AutoComponent)->Mask->PaintMesh==S->Docs[OD]->Asset->PaintMesh,TEXT("group fill prepares missing mask and reuses generated UV mesh"));
    S->Undo();bool AllRestored=true;for(auto Weak:S->SelectedTargets)AllRestored&=EffectivePixels(Weak.Get())==BeforeFill[Weak.Get()];Check(AllRestored,TEXT("one undo restores both open and unopened object masks"));
    S->Redo();Check(S->SaveAll() && !S->Dirty(),TEXT("group fill redo saves all masks including unopened ones"));S->Undo();Check(S->Dirty(),TEXT("undo after save correctly becomes unsaved"));S->SaveAll();
    S->ClearTargetSelection();BeforeCursor=S->ActionCursor;S->Bucket();Check(S->SelectedTargets.IsEmpty() && S->Tool==FPuddleUVSession::Fill && S->ActionCursor==BeforeCursor,TEXT("clear all selection restores ordinary connected bucket"));S->Value=1;
    S->Select(0);S->Tool=FPuddleUVSession::Erase;double Start=FPlatformTime::Seconds();S->Begin(A,true);S->End();double Ms=(FPlatformTime::Seconds()-Start)*1000;S->Undo();S->SaveAll();
    Log+=FString::Printf(TEXT("%s %d checks failures=%d 2048_stamp_ms=%.3f history_bytes=%llu\n"),Failures?TEXT("FAIL"):TEXT("PASS"),Checks,Failures,Ms,(uint64)S->HistoryBytes);S->Preview(false);return Log;
}
