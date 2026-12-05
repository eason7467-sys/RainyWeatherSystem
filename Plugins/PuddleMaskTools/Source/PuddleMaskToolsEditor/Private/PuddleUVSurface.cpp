#include "PuddleUVSurface.h"
#include "PuddleMaskAsset.h"
#include "PuddleUVBindingComponent.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Misc/PackageName.h"
#include "UObject/SavePackage.h"
#include "EngineUtils.h"
#include "Editor.h"
#include "StaticMeshCompiler.h"
#include "ObjectTools.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ScopedSlowTask.h"
#include "Misc/FileHelper.h"

static double Cross2(FVector2D A,FVector2D B){return A.X*B.Y-A.Y*B.X;}
static bool Bary(FVector2D P,const FPuddleUVTriangle& T,FVector& B)
{
    const double D=Cross2(T.UV[1]-T.UV[0],T.UV[2]-T.UV[0]);if(FMath::Abs(D)<1e-14)return false;
    B.Y=Cross2(P-T.UV[0],T.UV[2]-T.UV[0])/D;B.Z=Cross2(T.UV[1]-T.UV[0],P-T.UV[0])/D;B.X=1-B.Y-B.Z;
    return B.X>=-1e-8 && B.Y>=-1e-8 && B.Z>=-1e-8;
}
void FPuddleUVSurface::BuildQueries()
{
    Nodes.Reset();Order.SetNumUninitialized(Triangles.Num());for(int I=0;I<Order.Num();++I)Order[I]=I;if(!Order.IsEmpty())BuildNode(0,Order.Num());
    Visited.Init(0,Triangles.Num());VisitGeneration=0;bWorldValid=false;
    OutlineEdges.Reset();
    if(Triangles.Num()>100000)return; // High-poly Nanite meshes don't need 2M outline line segments in 2D UI
    auto QuantUV=[](FVector2D V)->uint64{const uint32 qx=uint32(FMath::RoundToInt(V.X*100000.0));const uint32 qy=uint32(FMath::RoundToInt(V.Y*100000.0));return (uint64(qx)<<32)|uint64(qy);};
    struct FUVEdgeKey{uint64 A,B;bool operator==(const FUVEdgeKey& O)const{return A==O.A && B==O.B;}};
    struct FUVEdgeKeyFuncs:BaseKeyFuncs<TPair<FUVEdgeKey,int32>,FUVEdgeKey,false>{};
    struct FEdge{FVector2D A,B;int Count=0;};
    TMap<uint64,FEdge> Edges;Edges.Reserve(Triangles.Num()*2);
    for(const auto& T:Triangles)for(int K=0;K<3;++K)
    {
        FVector2D A=T.UV[K],B=T.UV[(K+1)%3];
        uint64 QA=QuantUV(A),QB=QuantUV(B);if(QA>QB)Swap(QA,QB);
        const uint64 H=HashCombineFast(GetTypeHash(QA),GetTypeHash(QB)) ^ (QA*0x9E3779B97F4A7C15ULL) ^ (QB*0xBF58476D1CE4E5B9ULL);
        auto& E=Edges.FindOrAdd(H);E.A=A;E.B=B;++E.Count;
    }
    for(auto& Pair:Edges)if(Pair.Value.Count==1)OutlineEdges.Emplace(Pair.Value.A,Pair.Value.B);
}
int32 FPuddleUVSurface::BuildNode(int32 Start,int32 Count)
{
    int Node=Nodes.AddDefaulted();FBox Box(ForceInit);for(int I=Start;I<Start+Count;++I)for(const auto& P:Triangles[Order[I]].P)Box+=P;
    Nodes[Node].Bounds=Box;Nodes[Node].Start=Start;if(Count<=8){Nodes[Node].Count=Count;return Node;}
    FVector Extent=Box.GetSize();int Axis=Extent.Y>Extent.X?1:0;if(Extent.Z>Extent[Axis])Axis=2;int Middle=Start+Count/2;
    std::nth_element(Order.GetData()+Start,Order.GetData()+Middle,Order.GetData()+Start+Count,[&](int A,int B){const auto& T=Triangles[A];const auto& U=Triangles[B];return T.P[0][Axis]+T.P[1][Axis]+T.P[2][Axis]<U.P[0][Axis]+U.P[1][Axis]+U.P[2][Axis];});
    const int Left=BuildNode(Start,Middle-Start),Right=BuildNode(Middle,Start+Count-Middle);Nodes[Node].Left=Left;Nodes[Node].Right=Right;return Node;
}
void FPuddleUVSurface::UpdateWorldCache(const FTransform& Transform)
{
    if(bWorldValid && CachedTransform.Equals(Transform,0))return;
    CachedTransform=Transform;bWorldValid=true;WorldTriangles.SetNum(Triangles.Num());
    for(int I=0;I<Triangles.Num();++I)
    {
        const auto& T=Triangles[I];auto& W=WorldTriangles[I];W=FWorldTriangle();W.P0=Transform.TransformPosition(T.P[0]);const FVector E1=Transform.TransformVector(T.P[1]-T.P[0]),E2=Transform.TransformVector(T.P[2]-T.P[0]);
        const double A=FVector::DotProduct(E1,E1),B=FVector::DotProduct(E1,E2),C=FVector::DotProduct(E2,E2),Det=A*C-B*B;const FVector2D U=T.UV[1]-T.UV[0],V=T.UV[2]-T.UV[0];const double UVDet=Cross2(U,V);
        if(Det<=1e-20 || FMath::Abs(UVDet)<1e-14)continue;W.Valid=true;W.Normal=FVector::CrossProduct(E1,E2).GetSafeNormal();W.Bounds+=W.P0;W.Bounds+=W.P0+E1;W.Bounds+=W.P0+E2;
        W.GradU=(E1*(U.X*C-V.X*B)+E2*(V.X*A-U.X*B))/Det;W.GradV=(E1*(U.Y*C-V.Y*B)+E2*(V.Y*A-U.Y*B))/Det;
        const FVector DU=(E1*V.Y-E2*U.Y)/UVDet,DV=(E2*U.X-E1*V.X)/UVDet;W.StepX=DU*(Size.X/Resolution);W.StepY=DV*(Size.Y/Resolution);W.PixelOrigin=W.P0+DU*(Min.X+Size.X*.5/Resolution-T.UV[0].X)+DV*(Min.Y+Size.Y*.5/Resolution-T.UV[0].Y);
        FVector2D Lo=T.UV[0],Hi=Lo;for(int K=1;K<3;++K){Lo.X=FMath::Min(Lo.X,T.UV[K].X);Lo.Y=FMath::Min(Lo.Y,T.UV[K].Y);Hi.X=FMath::Max(Hi.X,T.UV[K].X);Hi.Y=FMath::Max(Hi.Y,T.UV[K].Y);}
        W.Pixels.Min=FIntPoint(FMath::Clamp(int((Lo.X-Min.X)/Size.X*Resolution),0,Resolution-1),FMath::Clamp(int((Lo.Y-Min.Y)/Size.Y*Resolution),0,Resolution-1));W.Pixels.Max=FIntPoint(FMath::Clamp(FMath::CeilToInt((Hi.X-Min.X)/Size.X*Resolution),0,Resolution-1),FMath::Clamp(FMath::CeilToInt((Hi.Y-Min.Y)/Size.Y*Resolution),0,Resolution-1));
    }
}
bool FPuddleUVSurface::Build(UStaticMesh* Mesh,int32 Channel,FString& Error)
{
    Triangles.Reset();TexelTriangle.Reset();Nodes.Reset();Resolution=0;bWorldValid=false;
    const FMeshDescription* MD=Mesh?Mesh->GetMeshDescription(0):nullptr;
    if(!MD){Error=TEXT("模型缺少可读取的LOD0网格描述。");return false;}
    FStaticMeshConstAttributes A(*MD);auto Positions=A.GetVertexPositions();auto UV=A.GetVertexInstanceUVs();
    if(Channel<0 || Channel>=UV.GetNumChannels()){Error=TEXT("所选UV通道不存在。");return false;}
    const int32 NumTris=MD->Triangles().Num();
    Triangles.Reserve(NumTris);
    TMap<uint64,TPair<int32,int32>> Edges;
    Edges.Reserve(NumTris*2);
    FVector2D Maximum(-DBL_MAX,-DBL_MAX);Min=FVector2D(DBL_MAX,DBL_MAX);
    for(FTriangleID ID:MD->Triangles().GetElementIDs())
    {
        auto Instances=MD->GetTriangleVertexInstances(ID);FPuddleUVTriangle T;T.Section=MD->GetTrianglePolygonGroup(ID).GetValue();bool Valid=true;
        uint32 VIds[3];
        for(int K=0;K<3;++K){FVertexID VID=MD->GetVertexInstanceVertex(Instances[K]);VIds[K]=uint32(VID.GetValue());T.P[K]=FVector(Positions[VID]);T.UV[K]=FVector2D(UV.Get(Instances[K],Channel));Valid &= !T.UV[K].ContainsNaN();}
        if(!Valid || FVector::CrossProduct(T.P[1]-T.P[0],T.P[2]-T.P[0]).SizeSquared()<1e-16 || FMath::Abs(Cross2(T.UV[1]-T.UV[0],T.UV[2]-T.UV[0]))<1e-14)continue;
        int Index=Triangles.Add(T);
        for(int K=0;K<3;++K)
        {
            Min.X=FMath::Min(Min.X,T.UV[K].X);Min.Y=FMath::Min(Min.Y,T.UV[K].Y);Maximum.X=FMath::Max(Maximum.X,T.UV[K].X);Maximum.Y=FMath::Max(Maximum.Y,T.UV[K].Y);
            uint32 VA=VIds[K],VB=VIds[(K+1)%3];if(VA>VB)Swap(VA,VB);
            const uint64 EKey=(uint64(VA)<<32)|uint64(VB);
            if(TPair<int32,int32>* Found=Edges.Find(EKey))
            {
                const int32 Other=Found->Key;
                if(Other!=INDEX_NONE && Other!=Index)
                {
                    Triangles[Other].Adjacent.AddUnique(Index);
                    Triangles[Index].Adjacent.AddUnique(Other);
                }
                Found->Value=Index;
            }
            else
            {
                Edges.Add(EKey,TPair<int32,int32>(Index,INDEX_NONE));
            }
        }
    }
    Edges.Empty();
    if(Triangles.IsEmpty()){Error=TEXT("UV或几何三角形均退化，无法绘制。");return false;}
    Size=Maximum-Min;if(Size.X<=0 || Size.Y<=0){Error=TEXT("UV范围为空。");return false;}BuildQueries();return true;
}
bool FPuddleUVSurface::Raster(int32 Res,FString& Error)
{
    Resolution=Res;bWorldValid=false;if(Order.Num()!=Triangles.Num() || Nodes.IsEmpty())BuildQueries();TexelTriangle.Init(INDEX_NONE,Res*Res);
    int32 Covered=0,OverlapCount=0;
    const bool bHighPolyNanite=(Triangles.Num()>10000);
    FBox TriBox(ForceInit);
    if(bHighPolyNanite)for(const auto& T:Triangles){TriBox+=T.P[0];TriBox+=T.P[1];TriBox+=T.P[2];}
    const FVector TriExt=TriBox.IsValid?TriBox.GetSize():FVector::ZeroVector;
    const bool bFlatGroundSlab=bHighPolyNanite && (TriExt.Z<FMath::Max(TriExt.X,TriExt.Y)*0.35);
    auto TriUpZ=[this](int32 Idx)->double{const auto& T=Triangles[Idx];return FVector::CrossProduct(T.P[1]-T.P[0],T.P[2]-T.P[0]).GetSafeNormal().Z;};
    for(int I=0;I<Triangles.Num();++I)
    {
        const double UpZ=bFlatGroundSlab?TriUpZ(I):1.0;
        if(bFlatGroundSlab && UpZ<0.15)continue; // Skip underside / vertical crevice faces ONLY on flat dense ground slabs
        const auto& T=Triangles[I];FVector2D Lo=T.UV[0],Hi=Lo;
        for(int K=1;K<3;++K){Lo.X=FMath::Min(Lo.X,T.UV[K].X);Lo.Y=FMath::Min(Lo.Y,T.UV[K].Y);Hi.X=FMath::Max(Hi.X,T.UV[K].X);Hi.Y=FMath::Max(Hi.Y,T.UV[K].Y);}
        int X0=FMath::Clamp(FMath::FloorToInt((Lo.X-Min.X)/Size.X*Res),0,Res-1),X1=FMath::Clamp(FMath::CeilToInt((Hi.X-Min.X)/Size.X*Res),0,Res-1);
        int Y0=FMath::Clamp(FMath::FloorToInt((Lo.Y-Min.Y)/Size.Y*Res),0,Res-1),Y1=FMath::Clamp(FMath::CeilToInt((Hi.Y-Min.Y)/Size.Y*Res),0,Res-1);
        for(int Y=Y0;Y<=Y1;++Y)for(int X=X0;X<=X1;++X)
        {
            FVector B;FVector2D P=Min+Size*FVector2D((X+.5)/Res,(Y+.5)/Res);if(!Bary(P,T,B))continue;
            auto& At=TexelTriangle[Y*Res+X];
            if(At==INDEX_NONE){++Covered;At=I;}
            else
            {
                if(B.X>1e-6 && B.Y>1e-6 && B.Z>1e-6)++OverlapCount;
                if(!bHighPolyNanite || UpZ>=TriUpZ(At))At=I;
            }
        }
    }
    const bool bTooMuchOverlap=bHighPolyNanite?(double(OverlapCount)/double(FMath::Max(1,Covered))>0.45):(OverlapCount>0);
    if(bTooMuchOverlap){Error=TEXT("检测到重叠UV，需要生成独立绘制UV。");return false;}return true;
}
int32 FPuddleUVSurface::AtUV(FVector2D UV) const
{
    FVector2D P=(UV-Min)/Size;if(P.X<0 || P.Y<0 || P.X>=1 || P.Y>=1 || Resolution<=0)return INDEX_NONE;
    return TexelTriangle[FMath::Clamp(int(P.Y*Resolution),0,Resolution-1)*Resolution+FMath::Clamp(int(P.X*Resolution),0,Resolution-1)];
}
FVector FPuddleUVSurface::WorldAt(FVector2D UV,int32 Face,const FTransform& Transform) const
{FVector B;if(!Triangles.IsValidIndex(Face) || !Bary(UV,Triangles[Face],B))return FVector::ZeroVector;const auto& T=Triangles[Face];return Transform.TransformPosition(T.P[0]*B.X+T.P[1]*B.Y+T.P[2]*B.Z);}
bool FPuddleUVSurface::Trace(const FTransform& Transform,const FVector& Start,const FVector& Direction,double& Distance,int32& Face,FVector& Point) const
{
    FVector O=Transform.InverseTransformPosition(Start),D=Transform.InverseTransformVector(Direction);bool Hit=false;
    auto Intersects=[&](const FBox& Box){double Lo=0,Hi=Distance;for(int K=0;K<3;++K){if(FMath::Abs(D[K])<1e-15){if(O[K]<Box.Min[K] || O[K]>Box.Max[K])return false;}else{double A=(Box.Min[K]-O[K])/D[K],B=(Box.Max[K]-O[K])/D[K];if(A>B)std::swap(A,B);Lo=FMath::Max(Lo,A);Hi=FMath::Min(Hi,B);if(Lo>Hi)return false;}}return true;};
    TArray<int32,TInlineAllocator<64>> Queue;if(!Nodes.IsEmpty())Queue.Add(0);
    while(!Queue.IsEmpty())
    {
        const auto& Node=Nodes[Queue.Pop()];if(!Intersects(Node.Bounds))continue;if(!Node.Count){Queue.Add(Node.Left);Queue.Add(Node.Right);continue;}
        for(int At=Node.Start;At<Node.Start+Node.Count;++At){int I=Order[At];
        const auto& T=Triangles[I];FVector E1=T.P[1]-T.P[0],E2=T.P[2]-T.P[0],P=FVector::CrossProduct(D,E2);double Det=FVector::DotProduct(E1,P);if(FMath::Abs(Det)<1e-12)continue;
        FVector S=O-T.P[0];double U=FVector::DotProduct(S,P)/Det;if(U<0 || U>1)continue;FVector Q=FVector::CrossProduct(S,E1);double V=FVector::DotProduct(D,Q)/Det;if(V<0 || U+V>1)continue;
        double L=FVector::DotProduct(E2,Q)/Det;if(L<0 || L>=Distance)continue;Distance=L;Face=I;Point=Start+Direction*L;Hit=true;
        }
    }
    return Hit;
}
PuddleMask::Rect FPuddleUVSurface::Paint(PuddleMask::Image& Image,const FTransform& Transform,int32 Face,FVector Center,float Radius,float Strength,float Softness,float Value,PuddleMask::BrushShape Shape,float Angle)
{
    PuddleMask::Rect Dirty;if(!Triangles.IsValidIndex(Face) || Radius<=0 || Resolution<=0)return Dirty;UpdateWorldCache(Transform);if(!WorldTriangles[Face].Valid)return Dirty;
    FVector N=WorldTriangles[Face].Normal;
    FVector X=FVector::VectorPlaneProject(FVector::ForwardVector,N).GetSafeNormal();if(X.IsNearlyZero())X=FVector::VectorPlaneProject(FVector::RightVector,N).GetSafeNormal();FVector Y=FVector::CrossProduct(N,X);
    if(++VisitGeneration==0){Visited.Init(0,Triangles.Num());VisitGeneration=1;}PaintQueue.Reset();PaintAllowed.Reset();PaintQueue.Add(Face);Visited[Face]=VisitGeneration;
    while(!PaintQueue.IsEmpty())
    {
        int I=PaintQueue.Pop();const auto& W=WorldTriangles[I];if(!W.Valid || FVector::DotProduct(W.Normal,N)<.2 || !W.Bounds.ExpandBy(Radius).IsInsideOrOn(Center))continue;
        PaintAllowed.Add(I);for(int Next:Triangles[I].Adjacent)if(Visited[Next]!=VisitGeneration){Visited[Next]=VisitGeneration;PaintQueue.Add(Next);}
    }
    const double Radians=FMath::DegreesToRadians(Angle),Cos=FMath::Cos(Radians),Sin=FMath::Sin(Radians);const FVector BX=(X*Cos+Y*Sin)/Radius,BY=(-X*Sin+Y*Cos)/Radius;const double PlaneLimit=FMath::Max(1.f,Radius*.1f);
    for(int I:PaintAllowed)
    {
        const auto& T=Triangles[I];const auto& W=WorldTriangles[I];const FVector DeltaCenter=Center-W.P0;const FVector2D Mid=T.UV[0]+FVector2D(FVector::DotProduct(DeltaCenter,W.GradU),FVector::DotProduct(DeltaCenter,W.GradV)),Span(W.GradU.Size()*Radius*1.25,W.GradV.Size()*Radius*1.25);
        const int X0=FMath::Max(W.Pixels.Min.X,FMath::Clamp(int((Mid.X-Span.X-Min.X)/Size.X*Resolution),0,Resolution-1)),X1=FMath::Min(W.Pixels.Max.X,FMath::Clamp(FMath::CeilToInt((Mid.X+Span.X-Min.X)/Size.X*Resolution),0,Resolution-1));
        const int Y0=FMath::Max(W.Pixels.Min.Y,FMath::Clamp(int((Mid.Y-Span.Y-Min.Y)/Size.Y*Resolution),0,Resolution-1)),Y1=FMath::Min(W.Pixels.Max.Y,FMath::Clamp(FMath::CeilToInt((Mid.Y+Span.Y-Min.Y)/Size.Y*Resolution),0,Resolution-1));
        const FVector Base=W.PixelOrigin-Center+W.StepX*X0+W.StepY*Y0;const double AX=FVector::DotProduct(W.StepX,BX),AY=FVector::DotProduct(W.StepY,BX),BXStep=FVector::DotProduct(W.StepX,BY),BYStep=FVector::DotProduct(W.StepY,BY),NX=FVector::DotProduct(W.StepX,N),NY=FVector::DotProduct(W.StepY,N);double RowX=FVector::DotProduct(Base,BX),RowY=FVector::DotProduct(Base,BY),RowN=FVector::DotProduct(Base,N);
        for(int Row=Y0;Row<=Y1;++Row,RowX+=AY,RowY+=BYStep,RowN+=NY)
        {
            double PX=RowX,PY=RowY,PN=RowN;for(int Col=X0;Col<=X1;++Col,PX+=AX,PY+=BXStep,PN+=NX){int At=Row*Resolution+Col;if(TexelTriangle[At]!=I || FMath::Abs(PN)>PlaneLimit)continue;
            float Alpha=PuddleMask::BrushAlphaAligned(Shape,PX,PY,Softness)*Strength;
            auto& P=Image.Pixels[At];uint8 Next=uint8(FMath::Clamp(FMath::RoundToInt(P+(Value*255-P)*Alpha),0,255));if(P!=Next){P=Next;Dirty.Add(Col,Row);}
            }
        }
    }
    return Dirty;
}
PuddleMask::Rect FPuddleUVSurface::PaintUV(PuddleMask::Image& Image,FVector2D UV,float R,float Strength,float Softness,float Value,PuddleMask::BrushShape Shape,float Angle)
{int Face=AtUV(UV);return Paint(Image,FTransform::Identity,Face,WorldAt(UV,Face,FTransform::Identity),R,Strength,Softness,Value,Shape,Angle);}

bool PuddleUV::Save(UObject* Object)
{
    if(!Object)return false;auto* Package=Object->GetOutermost();Package->FullyLoad();const FString File=FPackageName::LongPackageNameToFilename(Package->GetName(),FPackageName::GetAssetPackageExtension());IFileManager::Get().MakeDirectory(*FPaths::GetPath(File),true);FSavePackageArgs Args;Args.TopLevelFlags=RF_Public|RF_Standalone;return UPackage::SavePackage(Package,Object,*File,Args);
}
bool PuddleUV::Prepare(UStaticMeshComponent* Component,UPuddleUVBindingComponent*& Binding,FString& Error)
{
    if(!Component || !Component->GetStaticMesh()){Error=TEXT("请选择普通Static Mesh物体。");return false;}
    if(Component->IsA<UInstancedStaticMeshComponent>()){Error=TEXT("暂不支持实例化网格或植被，请使用普通Static Mesh物体绘制独立Mask。");return false;}
    Binding=nullptr;TArray<UPuddleUVBindingComponent*> Existing;Component->GetOwner()->GetComponents(Existing);for(auto* B:Existing)if(B->Target==Component){Binding=B;break;}
    if(Binding && Binding->Mask && Binding->Mask->IsValidMask() && Component->GetStaticMesh()==Binding->Mask->PaintMesh)
    {
        bool Shared=false;for(TObjectIterator<UPuddleUVBindingComponent> It;It;++It)if(*It!=Binding && It->GetWorld()==Component->GetWorld() && It->Mask==Binding->Mask && It->Target!=Component)Shared=true;
        if(Shared){FString Package,Name;FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().CreateUniqueAssetName(Binding->Mask->GetOutermost()->GetName(),TEXT("_Instance"),Package,Name);auto* Fork=DuplicateObject<UPuddleMaskAsset>(Binding->Mask,CreatePackage(*Package),*Name);Fork->SetFlags(RF_Public|RF_Standalone|RF_Transactional);FAssetRegistryModule::AssetCreated(Fork);if(!Save(Fork)){Error=TEXT("复制物体的独立Mask保存失败。");return false;}Binding->Modify();Binding->Mask=Fork;Component->GetOwner()->MarkPackageDirty();}
        return true;
    }
    UStaticMesh* Original=Component->GetStaticMesh();FPuddleUVSurface Surface;int Channel=INDEX_NONE;
    // Prefer an already unique source channel, including lightmap UVs. Never rewrite them.
    for(int C=0;C<Original->GetNumUVChannels(0);++C)if(Surface.Build(Original,C,Error) && Surface.Raster(1024,Error) && Surface.Raster(2048,Error)){Channel=C;break;}
    UStaticMesh* PaintMesh=Original;
    if(Channel==INDEX_NONE)
    {
        // Repeated placements share a generated mesh/UV layout, never their mask pixels.
        for(TObjectIterator<UPuddleUVBindingComponent> It;It;++It)
        {
            auto* Candidate=It->Mask.Get();
            if(!Candidate || !Candidate->bMeshUV || Candidate->OriginalMesh!=Original || Candidate->PaintMesh==Original
                || Candidate->OriginalBuildGuid!=Original->GetLightingGuid())continue;
            if(Surface.Build(Candidate->PaintMesh,Candidate->UVChannel,Error) && Surface.Raster(2048,Error))
            {PaintMesh=Candidate->PaintMesh;Channel=Candidate->UVChannel;break;}
        }
    }
    if(Channel==INDEX_NONE)
    {
        FString Package,Name;FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().CreateUniqueAssetName(TEXT("/Game/RainyWeather/PuddleMasks/_Meshes/")+Original->GetName()+TEXT("_PaintUV"),TEXT(""),Package,Name);
        PaintMesh=DuplicateObject<UStaticMesh>(Original,CreatePackage(*Package),*Name);PaintMesh->SetFlags(RF_Public|RF_Standalone);Channel=Original->GetNumUVChannels(0);
        if(Channel>=8){Error=TEXT("8个UV通道均已占用且重叠，不能覆盖原UV；请提供空闲通道。");return false;}
        FMeshDescription* MD=PaintMesh->GetMeshDescription(0);if(!MD)return false;
        FStaticMeshAttributes A(*MD);auto UV=A.GetVertexInstanceUVs();UV.SetNumChannels(Channel+1);
        const FBox MeshBox=Original->GetBoundingBox();const FVector BoxSize=MeshBox.GetSize();
        const bool bHighPolyFlat=(MD->Triangles().Num()>10000 && BoxSize.Z<FMath::Max(BoxSize.X,BoxSize.Y)*0.35);
        if(bHighPolyFlat)
        {
            auto Pos=A.GetVertexPositions();
            const double Sx=FMath::Max(double(BoxSize.X),1.0),Sy=FMath::Max(double(BoxSize.Y),1.0);
            for(FVertexInstanceID V:MD->VertexInstances().GetElementIDs())
            {
                const FVector3f P=Pos[MD->GetVertexInstanceVertex(V)];
                const float U=float(FMath::Clamp((double(P.X)-double(MeshBox.Min.X))/Sx,0.0,1.0));
                const float W=float(FMath::Clamp((double(P.Y)-double(MeshBox.Min.Y))/Sy,0.0,1.0));
                UV.Set(V,Channel,FVector2f(U,W));
            }
        }
        else
        {
            FStaticMeshOperations::FGenerateUVOptions Options;Options.TextureResolution=2048;Options.bMergeTrianglesWithIdenticalAttributes=false;Options.UVMethod=FStaticMeshOperations::EGenerateUVMethod::XAtlas;
            TArray<FVector2D> Coordinates;if(!FStaticMeshOperations::GenerateUV(*MD,Options,Coordinates)){Error=TEXT("独立UV展开失败，原模型未改变。");return false;}
            int N=0;
            for(FVertexInstanceID V:MD->VertexInstances().GetElementIDs()){if(!Coordinates.IsValidIndex(N)){Error=TEXT("独立UV数量不匹配。");return false;}UV.Set(V,Channel,FVector2f(Coordinates[N++]));}
        }
        PaintMesh->CommitMeshDescription(0);
        if(!Surface.Build(PaintMesh,Channel,Error))return false;
        // Preserve the same UV layout across existing lower LODs by projecting onto LOD0.
        for(int L=1;L<PaintMesh->GetNumSourceModels();++L)if(auto* Low=PaintMesh->GetMeshDescription(L))
        {
            FStaticMeshAttributes LA(*Low);auto LP=LA.GetVertexPositions();auto LU=LA.GetVertexInstanceUVs();LU.SetNumChannels(Channel+1);
            for(FVertexInstanceID V:Low->VertexInstances().GetElementIDs())
            {
                FVector P(LP[Low->GetVertexInstanceVertex(V)]);double Best=DBL_MAX;FVector2D Result;
                for(const auto& T:Surface.Triangles){FVector Q=FMath::ClosestPointOnTriangleToPoint(P,T.P[0],T.P[1],T.P[2]);double D=(P-Q).SizeSquared();if(D>=Best)continue;Best=D;FVector B=FMath::ComputeBaryCentric2D(Q,T.P[0],T.P[1],T.P[2]);Result=T.UV[0]*B.X+T.UV[1]*B.Y+T.UV[2]*B.Z;}
                LU.Set(V,Channel,FVector2f(Result));
            }
            PaintMesh->CommitMeshDescription(L);
        }
        for(int L=0;L<PaintMesh->GetNumSourceModels();++L)PaintMesh->GetSourceModel(L).BuildSettings.bGenerateLightmapUVs=false;
        PaintMesh->Build(false);FStaticMeshCompilingManager::Get().FinishCompilation({PaintMesh});
        FAssetRegistryModule::AssetCreated(PaintMesh);if(!Save(PaintMesh)){Error=TEXT("绘制UV模型保存失败。");return false;}
    }
    if(!Surface.Build(PaintMesh,Channel,Error) || !Surface.Raster(2048,Error))return false;
    FString Package,Name;FString Map=Component->GetWorld()->GetMapName();
    FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().CreateUniqueAssetName(TEXT("/Game/RainyWeather/PuddleMasks/")+Map+TEXT("/PM_")+ObjectTools::SanitizeObjectName(Component->GetOwner()->GetActorLabel())+TEXT("_")+Component->GetName(),TEXT(""),Package,Name);
    auto* Mask=NewObject<UPuddleMaskAsset>(CreatePackage(*Package),*Name,RF_Public|RF_Standalone|RF_Transactional);Mask->FormatVersion=2;Mask->bMeshUV=true;Mask->UVChannel=Channel;Mask->PaintMesh=PaintMesh;Mask->OriginalMesh=Original;Mask->OriginalBuildGuid=Original->GetLightingGuid();Mask->MinXY=Surface.Min;Mask->SizeXY=Surface.Size;Mask->Pixels.SetNumZeroed(2048*2048);FAssetRegistryModule::AssetCreated(Mask);
    if(!Save(Mask)){Error=TEXT("独立Mask保存失败。");return false;}
    Component->Modify();if(PaintMesh!=Original)Component->SetStaticMesh(PaintMesh);
    if(!Binding){auto* Owner=Component->GetOwner();Owner->Modify();Binding=NewObject<UPuddleUVBindingComponent>(Owner,NAME_None,RF_Transactional);Owner->AddInstanceComponent(Binding);Binding->RegisterComponent();}
    Binding->Modify();Binding->Target=Component;Binding->Mask=Mask;Component->GetOwner()->MarkPackageDirty();return true;
}

bool PuddleUV::HasCompatibleMaterial(const UStaticMeshComponent* Component)
{
    if(!Component)return false;
    for(int32 Slot=0;Slot<Component->GetNumMaterials();++Slot)
    {
        auto* Material=Component->GetMaterial(Slot);if(!Material)continue;
        UTexture* Texture=nullptr;float Enabled=0,Channel=0;FLinearColor Bounds;
        if(Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("PuddleRegionMask")),Texture)
            && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PuddleUVEnabled")),Enabled)
            && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PuddleUVChannel")),Channel)
            && Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("PuddleUVBounds")),Bounds))return true;
    }
    return false;
}
FString FPuddleUVBatchResult::Summary()const
{
    return FString::Printf(TEXT("%s：匹配%d，新建%d，复用%d，独立副本%d，不支持%d，失败%d。已完成部分保留；请保存关卡。"),
        Cancelled?TEXT("准备已取消"):TEXT("场景Mask准备完成"),Matched,Created,Reused,Forked,Skipped,Failed);
}
FPuddleUVBatchResult PuddleUV::PrepareScene(UWorld* World,bool ShowProgress)
{
    FPuddleUVBatchResult Result;
    if(!GEditor || !World || World->IsGameWorld() || GEditor->PlayWorld){Result.Failed=1;Result.Details=TEXT("只能在非游戏的编辑器场景中准备Mask。");return Result;}
    TArray<TWeakObjectPtr<UStaticMeshComponent>> Targets;
    for(TActorIterator<AActor> It(World);It;++It)
    {
        if(It->IsActorBeingDestroyed() || It->IsEditorOnly())continue;
        TInlineComponentArray<UStaticMeshComponent*> Components(*It);
        for(auto* Component:Components)if(Component && Component->GetWorld()==World && HasCompatibleMaterial(Component))
        {
            ++Result.Matched;
            if(Component->IsA<UInstancedStaticMeshComponent>() || !Component->GetStaticMesh())
            {++Result.Skipped;Result.Details+=Component->GetPathName()+TEXT("：实例化网格/植被或无网格，未修改。\n");continue;}
            Targets.Add(Component);
        }
    }
    FScopedSlowTask Progress(Targets.Num(),FText::FromString(TEXT("为当前已加载场景的适配物体准备独立Mask")));
    if(ShowProgress && !IsRunningCommandlet())Progress.MakeDialog(true);
    for(auto Weak:Targets)
    {
        if(Progress.ShouldCancel()){Result.Cancelled=true;break;}
        auto* Component=Weak.Get();if(!Component){++Result.Skipped;continue;}
        Progress.EnterProgressFrame(1,FText::FromString(Component->GetOwner()->GetActorLabel()+TEXT(" / ")+Component->GetName()));
        UPuddleMaskAsset* Previous=nullptr;TInlineComponentArray<UPuddleUVBindingComponent*> Bindings(Component->GetOwner());
        for(auto* Binding:Bindings)if(Binding->Target==Component && Binding->Mask && Binding->Mask->IsValidMask()){Previous=Binding->Mask;break;}
        UPuddleUVBindingComponent* Binding=nullptr;FString Error;
        if(!Prepare(Component,Binding,Error)){++Result.Failed;Result.Details+=Component->GetPathName()+TEXT("：")+Error+TEXT("\n");continue;}
        if(!Previous)++Result.Created;else if(Previous==Binding->Mask)++Result.Reused;else ++Result.Forked;
    }
    // Batch preparation does not open every 2048 UV raster/preview in the painter.
    // This keeps scene-wide preparation from retaining one large editing cache per object.
    const FString Report=FPaths::ProjectSavedDir()/TEXT("PuddleMaskTools/SceneMaskPreparation.txt");
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Report),true);
    FFileHelper::SaveStringToFile(Result.Summary()+TEXT("\n仅扫描当前已加载关卡/分区；未加载物体未处理。\n")+Result.Details,*Report);
    return Result;
}
