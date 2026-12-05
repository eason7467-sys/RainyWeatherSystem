#pragma once
#include "CoreMinimal.h"
#include "UObject/GCObject.h"
#include "Async/Future.h"
#include "PuddleUVSurface.h"
class UTexture2D;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPuddleMaskAsset;
class UPuddleUVBindingComponent;
struct FPuddleUVDocument
{
    TWeakObjectPtr<UStaticMeshComponent> Component;
    TObjectPtr<UPuddleUVBindingComponent> Binding;
    TObjectPtr<UPuddleMaskAsset> Asset;
    TObjectPtr<UTexture2D> Texture;
    TObjectPtr<UMaterialInstanceDynamic> Overlay;
    TArray<TObjectPtr<UMaterialInterface>> PreviousOverlays;
    bool bOverlaid=false,bDirty=false;
    PuddleMask::Image Image;
    TSharedPtr<FPuddleUVSurface> Surface;
    uint32 SavedCRC=0;
    PuddleMask::Rect PendingUpload,PendingCanvas;
    TBitArray<> CanvasWire;int32 CanvasWireSize=0;
    TWeakObjectPtr<UTexture2D> OverlayTexture;float OverlayStrength=-1;int32 OverlayChannel=INDEX_NONE;FLinearColor OverlayBounds=FLinearColor::Transparent;
};
struct FPuddleUVHit {TWeakObjectPtr<UStaticMeshComponent> Component;int32 Doc=INDEX_NONE,Face=INDEX_NONE;FVector World;FVector2D UV;bool Valid()const{return Component.IsValid() && Face!=INDEX_NONE;}};
class FPuddleUVSession : public FGCObject
{
public:
    enum ETool{Brush,Erase,Fill};
    ETool Tool=Brush;
    PuddleMask::BrushShape Shape=PuddleMask::BrushShape::Round;
    TArray<TSharedPtr<FPuddleUVDocument>> Docs;
    TArray<TWeakObjectPtr<UStaticMeshComponent>> SelectedTargets;
    TArray<TSharedPtr<FPuddleUVDocument>> BatchPreviews;
    int32 Active=INDEX_NONE;
    float Radius=100,Strength=1,Softness=.5f,Value=1,Tolerance=.05f,Angle=0,PreviewStrength=.35f;
    bool bContinuous=false,bStroke=false,bSegment=false,bPreview=false,bShowOverlay=true,bErase=false;
    bool bCanvasDirty=false;
    int32 CanvasDoc=INDEX_NONE;double LastUploadTime=0,LastCanvasTime=0,LastBindingTime=0;
    uint64 TextureUploadCount=0,CanvasUploadCount=0;
    FPuddleUVHit Cursor,Last;
    FString Status=TEXT("选择接收水坑的物体，点击加入；3D和UV画板编辑每个物体自己的Mask。");
    TObjectPtr<UTexture2D> Canvas;
    struct FChange{int Doc;PuddleMask::Snapshot Before,After;TObjectPtr<UPuddleMaskAsset> Asset=nullptr;};
    struct FAction{std::vector<FChange> Changes;size_t Bytes=0;};
    std::vector<FAction> Actions;
    size_t ActionCursor=0,HistoryBytes=0;
    TMap<int32,TSharedPtr<PuddleMask::Snapshot>> Pending;
    struct FBatchSaved{PuddleMask::Snapshot Before;uint32 CRC=0;bool WasDirty=false,Dirty=false;FBatchSaved(const PuddleMask::Image& Image,uint32 SavedCRC,bool PackageDirty):Before(Image),CRC(SavedCRC),WasDirty(PackageDirty){}};
    TMap<TObjectPtr<UPuddleMaskAsset>,TSharedPtr<FBatchSaved>> BatchSaved;
    struct FFillJob{int Doc;PuddleMask::Image Image;std::vector<uint8_t> Coverage;std::atomic_bool Cancel{false};bool Changed=false;};
    TSharedPtr<FFillJob,ESPMode::ThreadSafe> Job;TFuture<void> Future;
    virtual ~FPuddleUVSession();
    virtual void AddReferencedObjects(FReferenceCollector& C) override;
    virtual FString GetReferencerName()const override{return TEXT("PuddleUVSession");}
    FPuddleUVDocument* Current()const{return Docs.IsValidIndex(Active)?Docs[Active].Get():nullptr;}
    bool CanEdit()const;
    bool Dirty()const;
    bool ConfirmLeave();
    int32 Add(UStaticMeshComponent* Component);
    void AddSelected();
    void PrepareScene();
    void SelectAllTargets();
    void ClearTargetSelection();
    void Bucket();
    void FillSelected();
    void Select(int32 Index);
    bool PickRay(FVector Origin,FVector Direction,FPuddleUVHit& Hit);
    bool PickUV(FVector2D UV,FPuddleUVHit& Hit);
    void Begin(FPuddleUVHit Hit, bool Erase, TOptional<float> Pressure = {});
    void Move(FPuddleUVHit Hit, TOptional<float> Pressure = {});
    void Gap();
    void End(bool Cancel=false);
    void Cancel();
    void Undo();void Redo();
    void Transform(int32 Operation);
    bool SaveAll();
    void Upload(int32 Doc,PuddleMask::Rect Dirty={});
    void UpdateCanvas();
    void FlushUploads(bool Force=false);
    void Preview(bool Enable);
    void Tick();
    bool Key(FKey Key,bool Ctrl);
    void PNG(bool Export);
private:
    void Remember(int32 Doc);
    void Commit();
    void AppendAction(FAction&& Action);
    void ApplyChange(const FChange& Change,bool After);
    void WriteBatchAsset(UPuddleMaskAsset* Asset,const PuddleMask::Image& Image);
    void RefreshBatchPreview(UPuddleMaskAsset* Asset);
    void RefreshScenePreviews(UPuddleMaskAsset* ChangedAsset=nullptr);
    float LastStrokeStrength = 1.f;
    bool bWaitingForPenPressure = false;
    void Stamp(const FPuddleUVHit& Hit, float StrokeStrength);
    void Overlay(FPuddleUVDocument& Doc,bool Enable);
};
extern TSharedPtr<FPuddleUVSession> GPuddleUV;
void StartupPuddleUVEditor();
void ShutdownPuddleUVEditor();
