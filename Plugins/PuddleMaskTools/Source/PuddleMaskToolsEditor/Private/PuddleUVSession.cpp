#include "PuddleUVSession.h"
#include "PuddleMaskAsset.h"
#include "PuddleUVBindingComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Editor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/Material.h"
#include "Async/Async.h"
#include "Misc/MessageDialog.h"
#include "Misc/Crc.h"
#include "Misc/ScopedSlowTask.h"
#include "IImageWrapperModule.h"
#include "IImageWrapper.h"
#include "DesktopPlatformModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/FileHelper.h"
#include "InputCoreTypes.h"

TSharedPtr<FPuddleUVSession> GPuddleUV;
FPuddleUVSession::~FPuddleUVSession(){if(Job){Job->Cancel=true;Future.Wait();}Preview(false);}
void FPuddleUVSession::AddReferencedObjects(FReferenceCollector& C){C.AddReferencedObject(Canvas);for(auto* List:{&Docs,&BatchPreviews})for(auto& D:*List){C.AddReferencedObject(D->Asset);C.AddReferencedObject(D->Texture);C.AddReferencedObject(D->Overlay);C.AddReferencedObjects(D->PreviousOverlays);}for(auto& A:Actions)for(auto& Change:A.Changes)C.AddReferencedObject(Change.Asset);for(auto& Pair:BatchSaved){auto* Asset=Pair.Key.Get();C.AddReferencedObject(Asset);}}
bool FPuddleUVSession::CanEdit()const{return GEditor && !GEditor->PlayWorld && !Job;}
bool FPuddleUVSession::Dirty()const{for(auto& D:Docs)if(D->bDirty)return true;for(auto& Pair:BatchSaved)if(Pair.Value->Dirty)return true;return false;}
bool FPuddleUVSession::ConfirmLeave()
{
    if(Job){Status=TEXT("请取消填充并等待完成。");return false;}End();if(!Dirty())return true;
    auto R=FMessageDialog::Open(EAppMsgType::YesNoCancel,FText::FromString(TEXT("保存本次所有物体的Mask修改？是：保存；否：丢弃；取消：继续编辑。")));
    if(R==EAppReturnType::Cancel)return false;if(R==EAppReturnType::Yes)return SaveAll();
    for(auto& Pair:BatchSaved){auto Image=Pair.Value->Before.Restore();auto* Asset=Pair.Key.Get();Asset->Pixels.SetNumUninitialized(Image.Pixels.size());FMemory::Memcpy(Asset->Pixels.GetData(),Image.Pixels.data(),Image.Pixels.size());Asset->GetOutermost()->SetDirtyFlag(Pair.Value->WasDirty);RefreshBatchPreview(Asset);}BatchSaved.Reset();
    for(int I=0;I<Docs.Num();++I){auto& D=*Docs[I];D.Image.Pixels.assign(D.Asset->Pixels.GetData(),D.Asset->Pixels.GetData()+D.Asset->Pixels.Num());D.SavedCRC=FCrc::MemCrc32(D.Image.Pixels.data(),D.Image.Pixels.size());D.bDirty=false;Upload(I);}Actions.clear();ActionCursor=HistoryBytes=0;return true;
}
int32 FPuddleUVSession::Add(UStaticMeshComponent* Component)
{
    for(int I=0;I<Docs.Num();++I)if(Docs[I]->Component==Component)return I;
    UPuddleUVBindingComponent* Binding=nullptr;if(!PuddleUV::Prepare(Component,Binding,Status))return INDEX_NONE;
    if (!IsValid(Binding) || !IsValid(Binding->Mask) || Binding->Target != Component) return INDEX_NONE;
    if (!Binding->Mask->bMeshUV || !Binding->Mask->IsValidMask() ||
        Component->GetStaticMesh() != Binding->Mask->PaintMesh) return INDEX_NONE;
    auto D=MakeShared<FPuddleUVDocument>();D->Component=Component;D->Binding=Binding;D->Asset=Binding->Mask;auto* A=D->Asset.Get();D->Image.Width=D->Image.Height=A->Resolution;D->Image.MinX=A->MinXY.X;D->Image.MinY=A->MinXY.Y;D->Image.SizeX=A->SizeXY.X;D->Image.SizeY=A->SizeXY.Y;D->Image.Pixels.assign(A->Pixels.GetData(),A->Pixels.GetData()+A->Pixels.Num());D->SavedCRC=FCrc::MemCrc32(D->Image.Pixels.data(),D->Image.Pixels.size());D->Surface=MakeShared<FPuddleUVSurface>();
    if(!D->Surface->Build(A->PaintMesh,A->UVChannel,Status) || !D->Surface->Raster(A->Resolution,Status))return INDEX_NONE;
    if(auto* Saved=BatchSaved.Find(A)){D->SavedCRC=(*Saved)->CRC;D->bDirty=(*Saved)->Dirty;}
    for(int I=BatchPreviews.Num()-1;I>=0;--I)if(BatchPreviews[I]->Binding==Binding){Overlay(*BatchPreviews[I],false);Binding->Restore();BatchPreviews.RemoveAt(I);}
    int Index=Docs.Add(D);Upload(Index);Status=TEXT("已加入：")+Component->GetOwner()->GetActorLabel()+TEXT("；独立UV Mask已创建，关卡也需要保存。");return Index;
}
void FPuddleUVSession::AddSelected()
{
    if(!CanEdit())return;FString Info;if(!PuddleUV::InstallMaterial(Info)){Status=Info;return;}
    for(FSelectionIterator It(*GEditor->GetSelectedActors());It;++It)if(auto* A=Cast<AActor>(*It)){TInlineComponentArray<UStaticMeshComponent*> Meshes(A);for(auto* C:Meshes){int I=Add(C);if(I!=INDEX_NONE)Select(I);}}
    if(Docs.IsEmpty())Status=TEXT("请先选择普通Static Mesh接收物体。");else Preview(true);
}
void FPuddleUVSession::Select(int32 Index){if(Docs.IsValidIndex(Index) && (Active!=Index || !Canvas)){Active=Index;UpdateCanvas();}}
void FPuddleUVSession::PrepareScene()
{
    if(!CanEdit())return;End();FString Info;if(!PuddleUV::InstallMaterial(Info)){Status=Info;return;}
    auto Result=PuddleUV::PrepareScene(GEditor->GetEditorWorldContext().World());
    for(auto& D:Docs)if(D->Binding && D->Binding->Mask && D->Binding->Mask!=D->Asset)
    {
        // A duplicated actor can make a binding fork its saved Mask during preparation.
        // Keep this document's unsaved CPU pixels/history attached to its new independent asset.
        D->Asset=D->Binding->Mask;D->SavedCRC=FCrc::MemCrc32(D->Asset->Pixels.GetData(),D->Asset->Pixels.Num());
        D->bDirty=FCrc::MemCrc32(D->Image.Pixels.data(),D->Image.Pixels.size())!=D->SavedCRC;
    }
    Status=Result.Summary()+TEXT(" 详细记录：Saved/PuddleMaskTools/SceneMaskPreparation.txt。未加载分区需加载后再执行。");
}
bool FPuddleUVSession::PickRay(FVector Origin,FVector Direction,FPuddleUVHit& Hit)
{
    Hit={};if(!GEditor)return false;auto* W=GEditor->GetEditorWorldContext().World();FHitResult Block;FCollisionQueryParams P(SCENE_QUERY_STAT(PuddleUVPick),true);P.bReturnFaceIndex=true;
    bool Blocked=W->LineTraceSingleByChannel(Block,Origin,Origin+Direction*10000000,ECC_Visibility,P);
    double Best=Blocked?Block.Distance+1.:10000000.;
    for(int I=0;I<Docs.Num();++I)
    {
        auto* C=Docs[I]->Component.Get();if(!C || !C->IsVisible() || !C->IsQueryCollisionEnabled() || C->GetCollisionResponseToChannel(ECC_Visibility)!=ECR_Block)continue;
        double T=Best;int Face;FVector Point;
        if(Docs[I]->Surface->Trace(C->GetComponentTransform(),Origin,Direction,T,Face,Point)){Best=T;Hit.Component=C;Hit.Doc=I;Hit.Face=Face;Hit.World=Point;const auto& Tri=Docs[I]->Surface->Triangles[Face];FVector Local=C->GetComponentTransform().InverseTransformPosition(Point),B=FMath::ComputeBaryCentric2D(Local,Tri.P[0],Tri.P[1],Tri.P[2]);Hit.UV=Tri.UV[0]*B.X+Tri.UV[1]*B.Y+Tri.UV[2]*B.Z;}
    }
    if(!Hit.Valid() && Blocked)if(auto* C=Cast<UStaticMeshComponent>(Block.GetComponent()))
    {
        // Hover does not generate assets. A click can prepare this nearest receiver.
        if(PuddleUV::HasCompatibleMaterial(C)){Hit.Component=C;Hit.World=Block.ImpactPoint;}
    }
    Cursor=Hit;if(Hit.Valid()){if(Active!=Hit.Doc)Select(Hit.Doc);Status=TEXT("3D命中：")+Hit.Component->GetOwner()->GetActorLabel();}else Status=Hit.Component.IsValid()?TEXT("点击准备此物体的独立UV Mask。"):TEXT("未命中已准备的接收表面；经过空隙暂停落笔，按住左键可继续。");return Hit.Valid();
}
bool FPuddleUVSession::PickUV(FVector2D UV,FPuddleUVHit& Hit)
{
    Hit={};auto* D=Current();if(!D || !D->Component.IsValid())return false;int Face=D->Surface->AtUV(UV);if(Face==INDEX_NONE){Cursor={};Status=TEXT("UV岛外禁止落笔。");return false;}
    Hit.Component=D->Component;Hit.Doc=Active;Hit.Face=Face;Hit.UV=UV;Hit.World=D->Surface->WorldAt(UV,Face,D->Component->GetComponentTransform());Cursor=Hit;return true;
}
void FPuddleUVSession::Remember(int32 I){if(!Pending.Contains(I))Pending.Add(I,MakeShared<PuddleMask::Snapshot>(Docs[I]->Image));}
void FPuddleUVSession::Stamp(const FPuddleUVHit& H, float StrokeStrength)
{
    if(!H.Valid() || !Docs.IsValidIndex(H.Doc) || StrokeStrength <= 0.f)return;Remember(H.Doc);auto& D=*Docs[H.Doc];auto R=D.Surface->Paint(D.Image,H.Component->GetComponentTransform(),H.Face,H.World,Radius,StrokeStrength,Softness,bErase?0:Value,Shape,Angle);if(!R.Empty()){D.bDirty=true;D.PendingUpload.Add(R);}
}
void FPuddleUVSession::Begin(FPuddleUVHit Hit, bool Erasing, TOptional<float> Pressure)
{
    if(!CanEdit())return;
    if(Hit.Component.IsValid() && Hit.Doc==INDEX_NONE)
    {
        int I=Add(Hit.Component.Get());if(I==INDEX_NONE)return;Select(I);double Distance=DBL_MAX;int Face=INDEX_NONE;FVector Point;auto* C=Hit.Component.Get();
        // Find the nearest point on prepared geometry to the original collision hit.
        for(int T=0;T<Docs[I]->Surface->Triangles.Num();++T){const auto& Tri=Docs[I]->Surface->Triangles[T];FVector Q=FMath::ClosestPointOnTriangleToPoint(Hit.World,C->GetComponentTransform().TransformPosition(Tri.P[0]),C->GetComponentTransform().TransformPosition(Tri.P[1]),C->GetComponentTransform().TransformPosition(Tri.P[2]));double D=(Q-Hit.World).SizeSquared();if(D<Distance){Distance=D;Face=T;Point=Q;}}
        Hit.Doc=I;Hit.Face=Face;Hit.World=Point;
        if(Face!=INDEX_NONE){const auto& T=Docs[I]->Surface->Triangles[Face];FVector B=FMath::ComputeBaryCentric2D(C->GetComponentTransform().InverseTransformPosition(Point),T.P[0],T.P[1],T.P[2]);Hit.UV=T.UV[0]*B.X+T.UV[1]*B.Y+T.UV[2]*B.Z;}
    }
    if(!Hit.Valid())return;Select(Hit.Doc);
    if(Tool==Fill && !Erasing)
    {
        auto& D=*Docs[Hit.Doc];Job=MakeShared<FFillJob,ESPMode::ThreadSafe>();Job->Doc=Hit.Doc;Job->Image=D.Image;Job->Coverage.resize(D.Image.Pixels.size());for(int I=0;I<D.Surface->TexelTriangle.Num();++I)Job->Coverage[I]=D.Surface->TexelTriangle[I]!=INDEX_NONE;
        int X=FMath::Clamp(int((Hit.UV.X-D.Image.MinX)/D.Image.SizeX*D.Image.Width),0,D.Image.Width-1),Y=FMath::Clamp(int((Hit.UV.Y-D.Image.MinY)/D.Image.SizeY*D.Image.Height),0,D.Image.Height-1);auto J=Job;uint8 V=uint8(FMath::RoundToInt(Value*255)),T=uint8(FMath::RoundToInt(Tolerance*255));
        Future=Async(EAsyncExecution::ThreadPool,[J,X,Y,V,T](){J->Changed=PuddleMask::Flood(J->Image,X,Y,V,T,&J->Cancel,&J->Coverage);});Status=TEXT("UV岛内四邻域填充中，可取消。");return;
    }
    bStroke=true;bSegment=true;bErase=Erasing || Tool==Erase;Last=Hit;
    LastStrokeStrength = FMath::Clamp(Pressure.Get(Strength), 0.f, 1.f);
    bWaitingForPenPressure = Pressure.IsSet() && LastStrokeStrength == 0.f;
    Stamp(Hit, LastStrokeStrength);FlushUploads();
}
void FPuddleUVSession::Move(FPuddleUVHit Hit, TOptional<float> Pressure)
{
    Cursor=Hit;if(!bStroke)return;if(!Hit.Valid()){Gap();return;}
    if(Hit.Doc!=Active)Select(Hit.Doc);
    const bool Continuous=Shape==PuddleMask::BrushShape::Round || bContinuous;
    const float StrokeStrength = FMath::Clamp(Pressure.Get(Strength), 0.f, 1.f);
    if (bWaitingForPenPressure)
    {
        Stamp(Hit, StrokeStrength);
        bWaitingForPenPressure = StrokeStrength == 0.f;
    }
    else if(!bSegment || Last.Doc!=Hit.Doc){if(Continuous)Stamp(Hit, StrokeStrength);}
    else if(Continuous)
    {
        const float Spacing=Radius*(Shape==PuddleMask::BrushShape::Round?.18f:.6f);double Distance=(Hit.World-Last.World).Size();int Steps=FMath::Clamp(FMath::CeilToInt(Distance/FMath::Max(Spacing,.1f)),1,4096);
        for (int S = 1; S <= Steps; ++S)
        {
            const double Alpha = double(S) / Steps;
            FPuddleUVHit H = Hit;
            H.World = FMath::Lerp(Last.World, Hit.World, Alpha);
            const float StampStrength = Pressure.IsSet() ? FMath::Lerp(LastStrokeStrength, StrokeStrength, float(Alpha)) : StrokeStrength;
            Stamp(H, StampStrength);
        }
    }
    Last=Hit;LastStrokeStrength=StrokeStrength;bSegment=true;FlushUploads();
}
void FPuddleUVSession::Gap(){bSegment=false;Cursor={};}
void FPuddleUVSession::Commit()
{
    FAction Action;
    for(auto& Pair:Pending){auto Before=Pair.Value->Restore();auto& D=*Docs[Pair.Key];if(Before.Same(D.Image))continue;FChange C{Pair.Key,*Pair.Value,PuddleMask::Snapshot(D.Image)};Action.Bytes+=C.Before.Data.size()+C.After.Data.size();Action.Changes.push_back(std::move(C));}
    Pending.Reset();AppendAction(std::move(Action));
}
void FPuddleUVSession::AppendAction(FAction&& Action)
{
    if(Action.Changes.empty())return;
    while(Actions.size()>ActionCursor){HistoryBytes-=Actions.back().Bytes;Actions.pop_back();}
    HistoryBytes+=Action.Bytes;Actions.push_back(std::move(Action));ActionCursor=Actions.size();
    while(!Actions.empty() && (Actions.size()>50 || HistoryBytes>128*1024*1024)){HistoryBytes-=Actions.front().Bytes;Actions.erase(Actions.begin());--ActionCursor;}
}
void FPuddleUVSession::End(bool Cancelled)
{
    if(!bStroke)return;bStroke=bSegment=false;
    if(Cancelled){for(auto& Pair:Pending){Docs[Pair.Key]->Image=Pair.Value->Restore();Docs[Pair.Key]->bDirty=FCrc::MemCrc32(Docs[Pair.Key]->Image.Pixels.data(),Docs[Pair.Key]->Image.Pixels.size())!=Docs[Pair.Key]->SavedCRC;Upload(Pair.Key);}Pending.Reset();}else{FlushUploads(true);Commit();}
}
void FPuddleUVSession::Cancel(){if(Job)Job->Cancel=true;End(true);}
void FPuddleUVSession::ApplyChange(const FChange& C,bool After)
{
    auto Image=(After?C.After:C.Before).Restore();if(C.Doc==INDEX_NONE){WriteBatchAsset(C.Asset,Image);return;}
    auto& D=*Docs[C.Doc];D.Image=std::move(Image);D.bDirty=FCrc::MemCrc32(D.Image.Pixels.data(),D.Image.Pixels.size())!=D.SavedCRC;Upload(C.Doc);
}
void FPuddleUVSession::Undo(){if(!CanEdit())return;End();if(!ActionCursor)return;for(auto& C:Actions[--ActionCursor].Changes)ApplyChange(C,false);}
void FPuddleUVSession::Redo(){if(!CanEdit())return;End();if(ActionCursor>=Actions.size())return;for(auto& C:Actions[ActionCursor++].Changes)ApplyChange(C,true);}
void FPuddleUVSession::Transform(int Op)
{
    if(!CanEdit() || !Current())return;End();Remember(Active);auto& D=*Current();
    for(size_t I=0;I<D.Image.Pixels.size();++I)if(D.Surface->TexelTriangle[I]!=INDEX_NONE){auto& P=D.Image.Pixels[I];P=Op==0?255-P:Op==1?0:255;}D.bDirty=true;Commit();Upload(Active);
}
bool FPuddleUVSession::SaveAll()
{
    if(!CanEdit())return false;End();for(auto& Ptr:Docs){auto& D=*Ptr;if(!D.bDirty)continue;D.Asset->Modify();D.Asset->Pixels.SetNumUninitialized(D.Image.Pixels.size());FMemory::Memcpy(D.Asset->Pixels.GetData(),D.Image.Pixels.data(),D.Image.Pixels.size());D.Asset->MarkPackageDirty();if(!PuddleUV::Save(D.Asset)){Status=TEXT("保存失败：")+D.Asset->GetPathName();return false;}D.SavedCRC=FCrc::MemCrc32(D.Image.Pixels.data(),D.Image.Pixels.size());D.bDirty=false;BatchSaved.Remove(D.Asset);}
    for(auto& Pair:BatchSaved)if(Pair.Value->Dirty && !PuddleUV::Save(Pair.Key.Get())){Status=TEXT("保存失败：")+Pair.Key->GetPathName();return false;}BatchSaved.Reset();
    Status=TEXT("所有物体Mask已保存；新绑定/绘制UV模型的场景引用还需要保存关卡。");return true;
}
void FPuddleUVSession::Upload(int32 I,PuddleMask::Rect Dirty)
{
    auto& D=*Docs[I];D.PendingUpload={};++TextureUploadCount;int N=D.Image.Width;if(!D.Texture){D.Texture=UTexture2D::CreateTransient(N,N,PF_G8);D.Texture->SRGB=false;D.Texture->NeverStream=true;D.Texture->CompressionSettings=TC_Grayscale;D.Texture->Filter=TF_Bilinear;D.Texture->AddressX=D.Texture->AddressY=TA_Clamp;D.Texture->UpdateResource();}
    if(Dirty.Empty()){Dirty.MinX=Dirty.MinY=0;Dirty.MaxX=Dirty.MaxY=N-1;}int W=Dirty.MaxX-Dirty.MinX+1,H=Dirty.MaxY-Dirty.MinY+1;auto* Bytes=new uint8[W*H];for(int Row=0;Row<H;++Row)FMemory::Memcpy(Bytes+Row*W,D.Image.Pixels.data()+(Row+Dirty.MinY)*N+Dirty.MinX,W);
    D.Texture->UpdateTextureRegions(0,1,new FUpdateTextureRegion2D(Dirty.MinX,Dirty.MinY,0,0,W,H),W,1,Bytes,[](uint8* B,const FUpdateTextureRegion2D* R){delete[] B;delete R;});
    if(bPreview){D.Binding->Preview(D.Texture);Overlay(D,bShowOverlay);}D.PendingCanvas.Add(Dirty);if(Active==I)bCanvasDirty=true;
}
void FPuddleUVSession::FlushUploads(bool Force)
{
    const double Now=FPlatformTime::Seconds();if(!Force && Now-LastUploadTime<1./60)return;LastUploadTime=Now;
    for(int I=0;I<Docs.Num();++I)if(!Docs[I]->PendingUpload.Empty())Upload(I,Docs[I]->PendingUpload);
}
void FPuddleUVSession::UpdateCanvas()
{
    auto* D=Current();if(!D)return;int N=FMath::Min(D->Image.Width,1024),Source=D->Image.Width;bCanvasDirty=false;
    bool Full=CanvasDoc!=Active || !Canvas || Canvas->GetSizeX()!=N;CanvasDoc=Active;
    if(!Canvas || Canvas->GetSizeX()!=N){Canvas=UTexture2D::CreateTransient(N,N,PF_B8G8R8A8);Canvas->SRGB=false;Canvas->NeverStream=true;Canvas->AddressX=Canvas->AddressY=TA_Clamp;Canvas->UpdateResource();}
    if(D->CanvasWireSize!=N)
    {
        D->CanvasWireSize=N;D->CanvasWire.Init(false,N*N);
        for(const auto& Edge:D->Surface->OutlineEdges){FVector2D A=(Edge.Key-D->Surface->Min)/D->Surface->Size*(N-1),B=(Edge.Value-D->Surface->Min)/D->Surface->Size*(N-1);int Steps=FMath::Max(1,FMath::CeilToInt(FMath::Max(FMath::Abs(B.X-A.X),FMath::Abs(B.Y-A.Y))));for(int I=0;I<=Steps;++I){FVector2D P=FMath::Lerp(A,B,double(I)/Steps);int X=FMath::Clamp(FMath::RoundToInt(P.X),0,N-1),Y=FMath::Clamp(FMath::RoundToInt(P.Y),0,N-1);D->CanvasWire[Y*N+X]=true;}}
    }
    auto Dirty=D->PendingCanvas;D->PendingCanvas={};int X0=0,Y0=0,X1=N-1,Y1=N-1;
    if(!Full && !Dirty.Empty()){X0=Dirty.MinX*N/Source;Y0=Dirty.MinY*N/Source;X1=FMath::Min(N-1,FMath::DivideAndRoundUp((Dirty.MaxX+1)*N,Source)-1);Y1=FMath::Min(N-1,FMath::DivideAndRoundUp((Dirty.MaxY+1)*N,Source)-1);}
    const int W=X1-X0+1,H=Y1-Y0+1;auto* Bytes=new uint8[W*H*4];
    for(int Y=Y0;Y<=Y1;++Y)for(int X=X0;X<=X1;++X){int At=(Y*Source/N)*Source+X*Source/N,I=((Y-Y0)*W+X-X0)*4;bool In=D->Surface->TexelTriangle[At]!=INDEX_NONE;uint8 Gray=In?D->Image.Pixels[At]:uint8(((X+Y)/12)%2?38:48);Bytes[I]=Bytes[I+1]=Bytes[I+2]=Gray;if(D->CanvasWire[Y*N+X]){Bytes[I]=(Gray+153)/2;Bytes[I+1]=(Gray+128)/2;Bytes[I+2]=(Gray+20)/2;}Bytes[I+3]=255;}
    Canvas->UpdateTextureRegions(0,1,new FUpdateTextureRegion2D(X0,Y0,0,0,W,H),W*4,4,Bytes,[](uint8* B,const FUpdateTextureRegion2D* R){delete[] B;delete R;});++CanvasUploadCount;
}
void FPuddleUVSession::Overlay(FPuddleUVDocument& D,bool Enable)
{
    auto* C=D.Component.Get();if(!C)return;
    if(!Enable){if(D.bOverlaid){C->MaterialSlotsOverlayMaterial=D.PreviousOverlays;C->MarkRenderStateDirty();D.PreviousOverlays.Reset();D.bOverlaid=false;}return;}
    if(!D.Overlay){auto* M=PuddleUV::OverlayMaterial();if(!M)return;D.Overlay=UMaterialInstanceDynamic::Create(M,GetTransientPackage());}
    const FLinearColor Bounds(D.Image.MinX,D.Image.MinY,D.Image.SizeX,D.Image.SizeY);
    if(D.OverlayTexture!=D.Texture){D.Overlay->SetTextureParameterValue(TEXT("PuddleRegionMask"),D.Texture);D.OverlayTexture=D.Texture;}
    if(D.OverlayChannel!=D.Asset->UVChannel){D.Overlay->SetScalarParameterValue(TEXT("PuddleUVChannel"),D.Asset->UVChannel);D.OverlayChannel=D.Asset->UVChannel;}
    if(D.OverlayBounds!=Bounds){D.Overlay->SetVectorParameterValue(TEXT("PuddleUVBounds"),Bounds);D.OverlayBounds=Bounds;}
    if(D.OverlayStrength!=PreviewStrength){D.Overlay->SetScalarParameterValue(TEXT("PuddlePreviewStrength"),PreviewStrength);D.OverlayStrength=PreviewStrength;}
    if(!D.bOverlaid){D.PreviousOverlays=C->MaterialSlotsOverlayMaterial;D.bOverlaid=true;for(int I=0;I<C->GetNumMaterials();++I){UTexture* T=nullptr;if(C->GetMaterial(I) && C->GetMaterial(I)->GetTextureParameterValue(FMaterialParameterInfo(TEXT("PuddleRegionMask")),T))C->SetOverlayMaterial(D.Overlay,true,I);}}
}
void FPuddleUVSession::Preview(bool Enable)
{
    bPreview=Enable && GEditor && !GEditor->PlayWorld;
    if(bPreview)RefreshScenePreviews();
    for(auto* List:{&Docs,&BatchPreviews})for(auto& D:*List)
    {
        if(bPreview){if(IsValid(D->Binding))D->Binding->Preview(D->Texture);Overlay(*D,bShowOverlay);}
        else{Overlay(*D,false);if(IsValid(D->Binding))D->Binding->Restore();}
    }
    // Entry scans persisted pixels afresh next time; edit documents retain their
    // in-memory pixels and undo history across preview suspension (save/PIE).
    if(!bPreview)BatchPreviews.Reset();
}
void FPuddleUVSession::Tick()
{
    const double Now=FPlatformTime::Seconds();FlushUploads();if(bCanvasDirty && Now-LastCanvasTime>=1./30){UpdateCanvas();LastCanvasTime=Now;}
    if(Job && Future.IsReady()){Future.Get();if(!Job->Cancel && Job->Changed){Remember(Job->Doc);Docs[Job->Doc]->Image=std::move(Job->Image);Docs[Job->Doc]->bDirty=true;Commit();Upload(Job->Doc);}Status=Job->Cancel?TEXT("填充已取消，数据未改变。"):TEXT("填充完成。");Job.Reset();}
    if(bPreview && Now-LastBindingTime>=.2){LastBindingTime=Now;RefreshScenePreviews();for(auto& D:Docs){if(IsValid(D->Binding))D->Binding->RefreshBinding();Overlay(*D,bShowOverlay);}}
}
bool FPuddleUVSession::Key(FKey K,bool Ctrl){if(K==EKeys::Escape){Cancel();return true;}if(Ctrl && K==EKeys::Z){Undo();return true;}if(Ctrl && K==EKeys::Y){Redo();return true;}if(Ctrl && K==EKeys::S){SaveAll();return true;}return false;}
void FPuddleUVSession::PNG(bool Export)
{
    if(!CanEdit() || !Current())return;End();auto* Desktop=FDesktopPlatformModule::Get();if(!Desktop)return;TArray<FString> Files;const void* Parent=FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr);
    bool Chosen=Export?Desktop->SaveFileDialog(Parent,TEXT("导出当前物体UV Mask"),FPaths::ProjectSavedDir(),TEXT("PuddleUV.png"),TEXT("PNG|*.png"),0,Files):Desktop->OpenFileDialog(Parent,TEXT("导入当前物体UV Mask"),FPaths::ProjectDir(),TEXT(""),TEXT("PNG|*.png"),0,Files);if(!Chosen || Files.IsEmpty())return;
    auto W=FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper")).CreateImageWrapper(EImageFormat::PNG);auto& D=*Current();
    if(Export){TArray<uint8> Raw;Raw.SetNumUninitialized(D.Image.Width*D.Image.Height*4);for(size_t I=0;I<D.Image.Pixels.size();++I){Raw[I*4]=Raw[I*4+1]=Raw[I*4+2]=D.Image.Pixels[I];Raw[I*4+3]=255;}if(W->SetRaw(Raw.GetData(),Raw.Num(),D.Image.Width,D.Image.Height,ERGBFormat::RGBA,8))Status=FFileHelper::SaveArrayToFile(W->GetCompressed(),*Files[0])?TEXT("当前物体UV Mask已导出。"):TEXT("PNG保存失败。");return;}
    TArray<uint8> Bytes;TArray64<uint8> Raw;if(!FFileHelper::LoadFileToArray(Bytes,*Files[0]) || !W->SetCompressed(Bytes.GetData(),Bytes.Num()) || W->GetWidth()>4096 || W->GetHeight()>4096 || !W->GetRaw(ERGBFormat::RGBA,8,Raw)){Status=TEXT("PNG无效或大于4096。");return;}
    PuddleMask::Image In;In.Width=W->GetWidth();In.Height=W->GetHeight();In.MinX=D.Image.MinX;In.MinY=D.Image.MinY;In.SizeX=D.Image.SizeX;In.SizeY=D.Image.SizeY;In.Pixels.resize(size_t(In.Width)*In.Height);bool Color=false;for(size_t I=0;I<In.Pixels.size();++I){Color|=Raw[I*4]!=Raw[I*4+1] || Raw[I*4]!=Raw[I*4+2];In.Pixels[I]=Raw[I*4];}
    if(Color && FMessageDialog::Open(EAppMsgType::YesNo,FText::FromString(TEXT("彩色PNG将使用R通道原始数值，继续？")))!=EAppReturnType::Yes)return;
    if(In.Width!=D.Image.Width || In.Height!=D.Image.Height){if(FMessageDialog::Open(EAppMsgType::YesNo,FText::FromString(TEXT("尺寸不同，重采样到当前物体Mask分辨率？")))!=EAppReturnType::Yes)return;In=PuddleMask::Reproject(In,D.Image.Width,In.MinX,In.MinY,In.SizeX,In.SizeY);}
    Remember(Active);for(size_t I=0;I<D.Image.Pixels.size();++I)if(D.Surface->TexelTriangle[I]!=INDEX_NONE)D.Image.Pixels[I]=In.Pixels[I];D.bDirty=true;Commit();Upload(Active);Status=TEXT("UV Mask已导入，岛外不写入，可撤销。");
}
