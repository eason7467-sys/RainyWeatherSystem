#pragma once
#include "CoreMinimal.h"
#include "PuddleMaskCore.h"
#include "PuddleBrush.h"
class UStaticMesh;
class UStaticMeshComponent;
class UPuddleUVBindingComponent;
class UMaterial;
class UWorld;
struct FPuddleUVBatchResult
{
    int32 Matched=0,Created=0,Reused=0,Forked=0,Skipped=0,Failed=0;
    bool Cancelled=false;
    FString Details;
    FString Summary() const;
};
struct FPuddleUVTriangle
{
    FVector P[3];FVector2D UV[3];int32 Section=0;TArray<int32> Adjacent;
};
class FPuddleUVSurface
{
public:
    TArray<FPuddleUVTriangle> Triangles;
    TArray<int32> TexelTriangle;
    FVector2D Min=FVector2D::ZeroVector,Size=FVector2D(1,1);
    int32 Resolution=0;
    bool Build(UStaticMesh* Mesh,int32 Channel,FString& Error);
    bool Raster(int32 Res,FString& Error);
    bool Trace(const FTransform& Transform,const FVector& Start,const FVector& Direction,double& Distance,int32& Face,FVector& Point) const;
    int32 AtUV(FVector2D UV) const;
    FVector WorldAt(FVector2D UV,int32 Face,const FTransform& Transform) const;
    PuddleMask::Rect Paint(PuddleMask::Image& Image,const FTransform& Transform,int32 Face,FVector Center,float Radius,float Strength,float Softness,float Value,PuddleMask::BrushShape Shape,float Angle);
    PuddleMask::Rect PaintUV(PuddleMask::Image& Image,FVector2D UV,float Radius,float Strength,float Softness,float Value,PuddleMask::BrushShape Shape,float Angle);
    TArray<TPair<FVector2D,FVector2D>> OutlineEdges;
private:
    struct FNode{FBox Bounds=FBox(ForceInit);int32 Left=INDEX_NONE,Right=INDEX_NONE,Start=0,Count=0;};
    struct FWorldTriangle{FBox Bounds=FBox(ForceInit);FVector P0,Normal,PixelOrigin,StepX,StepY,GradU,GradV;FIntRect Pixels;bool Valid=false;};
    TArray<FNode> Nodes;TArray<int32> Order;
    TArray<FWorldTriangle> WorldTriangles;FTransform CachedTransform;bool bWorldValid=false;
    TArray<uint32> Visited;uint32 VisitGeneration=0;TArray<int32> PaintQueue,PaintAllowed;
    void BuildQueries();int32 BuildNode(int32 Start,int32 Count);void UpdateWorldCache(const FTransform& Transform);
};
namespace PuddleUV
{
bool Prepare(UStaticMeshComponent* Component,UPuddleUVBindingComponent*& Binding,FString& Error);
bool HasCompatibleMaterial(const UStaticMeshComponent* Component);
FPuddleUVBatchResult PrepareScene(UWorld* World,bool ShowProgress=true);
bool Save(UObject* Object);
bool InstallMaterial(FString& Result);
UMaterial* OverlayMaterial();
}
