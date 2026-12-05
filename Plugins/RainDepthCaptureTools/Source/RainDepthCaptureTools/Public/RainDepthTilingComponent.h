#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "RenderCommandFence.h"
#include "RainDepthTilingComponent.generated.h"
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UMaterialParameterCollection;
class UMaterialInterface;
class UPrimitiveComponent;
class UBoxComponent;
struct FRainDepthCopyBatch;

USTRUCT(BlueprintType)
struct RAINDEPTHCAPTURETOOLS_API FRainDepthTileLayout {
 GENERATED_BODY()
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) bool bValid = false;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) double EffectiveWidthCm = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) int32 TilesPerAxis = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) int32 TotalTiles = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) int32 AtlasResolution = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) double TileWidthCm = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly) FString Reason;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FRainDepthCaptureCommitted);
UCLASS(ClassGroup=(Rendering), meta=(BlueprintSpawnableComponent))
class RAINDEPTHCAPTURETOOLS_API URainDepthTilingComponent : public UActorComponent {
 GENERATED_BODY()
public:
 URainDepthTilingComponent();
 UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rain Depth Tiling") TObjectPtr<USceneCaptureComponent2D> CaptureComponent;
 UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rain Depth Tiling") TObjectPtr<UTextureRenderTarget2D> PublishedDepthRT;
 UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rain Depth Tiling") TObjectPtr<UMaterialParameterCollection> WeatherCollection;
 UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rain Depth Tiling", meta=(ToolTip="启用后，在拍摄遮雨深度瞬间自动将 M_Translucent 玻璃及带 RainShelter 标签的半透明网格写入深度并立即还原，无需手摆代理板。"))
 bool bIncludeTranslucentGlassShelter = true;
 UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Rain Depth Tiling", meta=(ClampMin="0.1", ClampMax="10.0", ToolTip="遮雨边缘过渡曲率指数（>1 越大越收紧屋檐内侧渗水；1.0 为线性过渡）。"))
 float PuddleSlopePower = 2.2f;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") double EffectiveCoverageWidthCm = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") int32 TilesPerAxis = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") int32 TotalTiles = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") int32 OutputResolution = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") int32 CompletedTiles = 0;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") bool bCaptureInProgress = false;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") bool bNeedsRecapture = true;
 UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Rain Depth Tiling|Progress") FString CaptureStatus;
 UPROPERTY(BlueprintAssignable, Category="Rain Depth Tiling") FRainDepthCaptureCommitted OnCaptureCommitted;

 UFUNCTION(BlueprintCallable, Category="Rain Depth Tiling") void InitializeCapture(USceneCaptureComponent2D* Source, UTextureRenderTarget2D* Target, UMaterialParameterCollection* Collection);
 UFUNCTION(BlueprintCallable, CallInEditor, Category="Rain Depth Tiling") bool RequestCapture();
 UFUNCTION(BlueprintCallable, CallInEditor, Category="Rain Depth Tiling") void CancelCapture();
 UFUNCTION(BlueprintCallable, CallInEditor, Category="Rain Depth Tiling") void RefreshCoveragePreview();
 UFUNCTION(BlueprintCallable, Category="Rain Depth Tiling") void SetShelterEnabled(bool bEnabled);
 UFUNCTION(BlueprintCallable, CallInEditor, Category="Rain Depth Tiling") void PushShelterPowerToMPC();
 UFUNCTION(BlueprintPure, Category="Rain Depth Tiling") static FRainDepthTileLayout ComputeLayout(double CoverageWidthCm, FVector ActorScale, double TileMaxWidthCm=4000, int32 TileResolution=512, int32 MaxTilesPerAxis=4);
 UFUNCTION(BlueprintPure, Category="Rain Depth Tiling") static FVector2D GetTileCenterOffset(int32 TileIndex, const FRainDepthTileLayout& Layout);
 virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
 virtual void OnRegister() override;
 virtual void BeginPlay() override;
 virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
private:
 enum class EBatchState : uint8 { Idle, Capturing, WaitingTiles };
 struct FSnapshot {
  FRainDepthTileLayout Layout;
  FTransform CameraTransform;
  FMatrix FullProjection = FMatrix::Identity;
  int32 TileResolution = 512;
  double DepthScale=1, DepthOffset=0, BiasCm=2, DepthMin=.01, DepthMax=5000, FeatherCm=10, PuddleSlopePower=2.2;
  uint32 Signature=0;
 };
 EBatchState State = EBatchState::Idle;
 FSnapshot ActiveSnapshot;
 FSnapshot PublishedSnapshot;
 FRenderCommandFence CopyFence;
 FRenderCommandFence RetireFence;
 TSharedPtr<FRainDepthCopyBatch, ESPMode::ThreadSafe> CopyBatch;
 uint64 BatchId=0;
 uint64 LastCaptureFrame=MAX_uint64;
 uint32 LastPreviewSignature=0;
 bool bHasPublishedData=false;
 bool bRestoring=false;
 bool bLastShelterEnabled=true;
 FTransform SavedRelativeTransform;
 FMatrix SavedProjection = FMatrix::Identity;
 float SavedOrthoWidth=4000;
 int32 SavedXTiles=4, SavedYTiles=4, SavedTileId=0;
 uint8 SavedPrimitiveRenderMode=0;
 bool bSavedShowParticles=true;
 bool bSavedTickEnabled=false, bSavedTiling=false, bSavedCaptureEveryFrame=false, bSavedCaptureOnMovement=false, bSavedCustomProjection=false;
 struct FSavedMatOverride {
  TWeakObjectPtr<UPrimitiveComponent> Comp;
  int32 Slot = 0;
  TWeakObjectPtr<UMaterialInterface> OriginalMat;
 };
 TArray<FSavedMatOverride> SavedTranslucentOverrides;
 void ApplyTranslucentShelterProxies();
 void RestoreTranslucentShelterProxies();
 UPROPERTY(Transient, DuplicateTransient) TObjectPtr<UTextureRenderTarget2D> StagingAtlas;
 UPROPERTY(Transient, DuplicateTransient) TObjectPtr<UTextureRenderTarget2D> TileTarget;
 UPROPERTY(Transient, DuplicateTransient) TObjectPtr<UTextureRenderTarget2D> SavedCaptureTarget;
 UPROPERTY(Transient, DuplicateTransient) TArray<TObjectPtr<UTextureRenderTarget2D>> RetiredTargets;
 UPROPERTY(Transient, DuplicateTransient) TArray<TObjectPtr<UBoxComponent>> PreviewBoxes;
 bool ResolveReferences();
 FSnapshot ReadSnapshot() const;
 void RestoreCamera();
 void RetireStaging();
 void QueueAtlasCommit();
 void PublishSnapshot(const FSnapshot& Snapshot);
 void SetReady(bool bReady);
 void BuildPreview(const FSnapshot& Snapshot);
 void ClearPreview();
};

