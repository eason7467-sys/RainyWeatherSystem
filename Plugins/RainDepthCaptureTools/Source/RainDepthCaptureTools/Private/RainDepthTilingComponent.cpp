#include "RainDepthTilingComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/PrimitiveComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "GameFramework/Actor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "UObject/UnrealType.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Crc.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "TextureResource.h"
#include "RHI.h"

// Only the render thread writes results; the game thread reads after CopyFence.
// The cancellation flag is shared because retired render commands can outlive a batch.
struct FRainDepthCopyBatch {
 TAtomic<bool> bCanceled{false};
 int32 CopiedTiles=0;
 bool bCommitCopied=false;
 FString Error;
};

namespace {
double Number(const UObject* Object, const TCHAR* Name, double Default) {
 if (!Object) return Default;
 const FNumericProperty* P=FindFProperty<FNumericProperty>(Object->GetClass(),Name);
 if (!P) return Default;
 const void* Value=P->ContainerPtrToValuePtr<void>(Object);
 return P->IsFloatingPoint()?P->GetFloatingPointPropertyValue(Value):double(P->GetSignedIntPropertyValue(Value));
}
bool Flag(const UObject* Object,const TCHAR* Name,bool Default) {
 const FBoolProperty* P=Object?FindFProperty<FBoolProperty>(Object->GetClass(),Name):nullptr;
 return P?P->GetPropertyValue_InContainer(Object):Default;
}
void SetFlag(UObject* Object,const TCHAR* Name,bool Value) {
 if (Object) if (FBoolProperty* P=FindFProperty<FBoolProperty>(Object->GetClass(),Name)) P->SetPropertyValue_InContainer(Object,Value);
}
uint32 ActorListHash(const AActor* Owner) {
 uint32 Hash=0;
 const FArrayProperty* P=Owner?FindFProperty<FArrayProperty>(Owner->GetClass(),TEXT("CaptureActors")):nullptr;
 const FObjectPropertyBase* Inner=P?CastField<FObjectPropertyBase>(P->Inner):nullptr;
 if (P && Inner) {
  FScriptArrayHelper A(P,P->ContainerPtrToValuePtr<void>(Owner));
  for (int32 I=0;I<A.Num();++I) {
   const AActor* Actor=Cast<AActor>(Inner->GetObjectPropertyValue(A.GetRawPtr(I)));
   if (IsValid(Actor)) {
    Hash=HashCombineFast(Hash,GetTypeHash(Actor->GetUniqueID()));
    Hash=HashCombineFast(Hash,FCrc::StrCrc32(*Actor->GetActorTransform().ToString()));
   }
  }
 }
 return Hash;
}
bool HasValidCaptureActors(const AActor* Owner) {
 const FArrayProperty* P=Owner?FindFProperty<FArrayProperty>(Owner->GetClass(),TEXT("CaptureActors")):nullptr;
 const FObjectPropertyBase* Inner=P?CastField<FObjectPropertyBase>(P->Inner):nullptr;
 if (P && Inner) {
  FScriptArrayHelper A(P,P->ContainerPtrToValuePtr<void>(Owner));
  for (int32 I=0;I<A.Num();++I) {
   if (IsValid(Cast<AActor>(Inner->GetObjectPropertyValue(A.GetRawPtr(I))))) return true;
  }
 }
 return false;
}
void QueueRegionCopy(UTextureRenderTarget2D* Source,UTextureRenderTarget2D* Target,
 FIntPoint SourceExtent,FIntPoint TargetExtent,FIntPoint Destination,int32 Size,
 const TSharedPtr<FRainDepthCopyBatch,ESPMode::ThreadSafe>& Batch,bool bCommit=false) {
 FTextureRenderTargetResource* SourceResource=Source->GameThread_GetRenderTargetResource();
 FTextureRenderTargetResource* TargetResource=Target->GameThread_GetRenderTargetResource();
 ENQUEUE_RENDER_COMMAND(RainDepthRegionCopy)(
  [SourceResource,TargetResource,SourceExtent,TargetExtent,Destination,Size,Batch,bCommit](FRHICommandListImmediate& RHICmdList) {
   if (Batch->bCanceled.Load() || !Batch->Error.IsEmpty()) return;
   FRHITexture* SourceTexture=SourceResource?SourceResource->GetRenderTargetTexture():nullptr;
   FRHITexture* TargetTexture=TargetResource?TargetResource->GetRenderTargetTexture():nullptr;
   if (!SourceTexture || !TargetTexture) {
    Batch->Error=TEXT("深度复制失败：纹理资源未就绪");return;
   }
   const FRHITextureDesc& SrcDesc=SourceTexture->GetDesc();
   const FRHITextureDesc& DstDesc=TargetTexture->GetDesc();
   if (SrcDesc.Extent!=SourceExtent || DstDesc.Extent!=TargetExtent ||
       SrcDesc.Format!=PF_A32B32G32R32F || DstDesc.Format!=PF_A32B32G32R32F ||
       Size<=0 || Size>SrcDesc.Extent.X || Size>SrcDesc.Extent.Y ||
       Destination.X<0 || Destination.Y<0 ||
       Destination.X+Size>DstDesc.Extent.X || Destination.Y+Size>DstDesc.Extent.Y) {
    Batch->Error=FString::Printf(TEXT("深度复制已停止：实际源%d×%d，目标%d×%d，复制%d到(%d,%d)，尺寸或格式不匹配"),
     SrcDesc.Extent.X,SrcDesc.Extent.Y,DstDesc.Extent.X,DstDesc.Extent.Y,Size,Destination.X,Destination.Y);
    return;
   }
   FRDGBuilder Graph(RHICmdList);
   FRDGTextureRef Src=Graph.RegisterExternalTexture(CreateRenderTarget(SourceTexture,TEXT("RainDepthStaging")));
   FRDGTextureRef Dst=Graph.RegisterExternalTexture(CreateRenderTarget(TargetTexture,TEXT("RainDepthPublished")));
   FRHICopyTextureInfo Info;Info.Size=FIntVector(Size,Size,1);
   Info.DestPosition=FIntVector(Destination.X,Destination.Y,0);
   AddCopyTexturePass(Graph,Src,Dst,Info);Graph.Execute();
   if (bCommit) Batch->bCommitCopied=true;else ++Batch->CopiedTiles;
  });
}
FMatrix CropProjection(const FMatrix& Full,int32 Index,int32 N) {
 // D3D/UE image rows run top to bottom. Keep the camera/depth origin fixed.
 const int32 X=Index%N,Y=Index/N;
 const FMatrix Crop(
  FPlane(N,0,0,0),FPlane(0,N,0,0),FPlane(0,0,1,0),
  FPlane(N-1-2*X,2*Y+1-N,0,1));
 return Full*Crop;
}
}

URainDepthTilingComponent::URainDepthTilingComponent() {
 PrimaryComponentTick.bCanEverTick=true;
 PrimaryComponentTick.bStartWithTickEnabled=true;
 PrimaryComponentTick.TickGroup=TG_PostUpdateWork;
 bAutoActivate=true;
#if WITH_EDITOR
 bTickInEditor=true;
#endif
 CaptureStatus=TEXT("待拍摄");
}

FRainDepthTileLayout URainDepthTilingComponent::ComputeLayout(double CoverageWidthCm,FVector ActorScale,double TileMaxWidthCm,int32 TileResolution,int32 MaxTilesPerAxis) {
 FRainDepthTileLayout L;
 const double Scale=FMath::Max(FMath::Abs(ActorScale.X),FMath::Abs(ActorScale.Y));
 L.EffectiveWidthCm=CoverageWidthCm*Scale;
 if (!FMath::IsFinite(L.EffectiveWidthCm) || L.EffectiveWidthCm<=0 || !FMath::IsFinite(TileMaxWidthCm) || TileMaxWidthCm<=0) {
  L.Reason=TEXT("覆盖宽度、水平缩放和单块最大宽度必须为正数");return L;
 }
 if (TileResolution<16 || TileResolution>4096 || MaxTilesPerAxis<1 || MaxTilesPerAxis>8) {
  L.Reason=TEXT("单块分辨率需为16～4096，每轴上限需为1～8");return L;
 }
 const double AxisDouble=FMath::CeilToDouble(L.EffectiveWidthCm/TileMaxWidthCm);
 if (AxisDouble>double(MaxTilesPerAxis)) {
  L.Reason=FString::Printf(TEXT("需要%.0f×%.0f块，超过当前每轴上限%d；请提高上限或缩小范围"),AxisDouble,AxisDouble,MaxTilesPerAxis);
  return L;
 }
 L.TilesPerAxis=int32(AxisDouble);L.TotalTiles=L.TilesPerAxis*L.TilesPerAxis;
 L.AtlasResolution=L.TilesPerAxis*TileResolution;L.TileWidthCm=L.EffectiveWidthCm/L.TilesPerAxis;
 const int32 DeviceTextureLimit=int32(GMaxTextureDimensions);
 const int32 TextureLimit=DeviceTextureLimit>0?DeviceTextureLimit:8192;
 if (L.AtlasResolution>TextureLimit) {
  L.Reason=FString::Printf(TEXT("整图分辨率%d超过设备纹理上限%d"),L.AtlasResolution,TextureLimit);return L;
 }
 L.bValid=true;return L;
}

FVector2D URainDepthTilingComponent::GetTileCenterOffset(int32 TileIndex,const FRainDepthTileLayout& L) {
 if (!L.bValid || TileIndex<0 || TileIndex>=L.TotalTiles) return FVector2D::ZeroVector;
 const int32 X=TileIndex%L.TilesPerAxis,Y=TileIndex/L.TilesPerAxis;
 return FVector2D((double(X)+.5-double(L.TilesPerAxis)*.5)*L.TileWidthCm,
                  (double(L.TilesPerAxis)*.5-double(Y)-.5)*L.TileWidthCm);
}

bool URainDepthTilingComponent::ResolveReferences() {
 if (!GetOwner() || !GetWorld() || IsTemplate() || GetOwner()->IsTemplate()) return false;
 if (!IsValid(CaptureComponent)) CaptureComponent=GetOwner()->FindComponentByClass<USceneCaptureComponent2D>();
 if (!IsValid(PublishedDepthRT)) PublishedDepthRT=LoadObject<UTextureRenderTarget2D>(nullptr,TEXT("/Game/RainyWeather/RenderTargets/RT_RainDepth.RT_RainDepth"));
 if (!IsValid(WeatherCollection)) WeatherCollection=LoadObject<UMaterialParameterCollection>(nullptr,TEXT("/Game/RainyWeather/MPC/MPC_Weather.MPC_Weather"));
 return IsValid(CaptureComponent)&&IsValid(PublishedDepthRT)&&IsValid(WeatherCollection);
}

URainDepthTilingComponent::FSnapshot URainDepthTilingComponent::ReadSnapshot() const {
 FSnapshot S;const AActor* Owner=GetOwner();
 S.TileResolution=int32(Number(Owner,TEXT("TileResolution"),512));
 S.Layout=ComputeLayout(Number(Owner,TEXT("CoverageWidthCm"),4000),Owner?Owner->GetActorScale3D():FVector::OneVector,
  Number(Owner,TEXT("TileMaxWidthCm"),4000),S.TileResolution,int32(Number(Owner,TEXT("MaxTilesPerAxis"),4)));
 if (CaptureComponent) S.CameraTransform=CaptureComponent->GetComponentTransform();
 if (CaptureComponent && S.Layout.bValid) {
  if (bRestoring) S.FullProjection=ActiveSnapshot.FullProjection;
  else if (CaptureComponent->bUseCustomProjectionMatrix) S.FullProjection=CaptureComponent->CustomProjectionMatrix;
  else {
   const float Near=CaptureComponent->bOverride_CustomNearClippingPlane?CaptureComponent->CustomNearClippingPlane:0.f;
   const float Far=CaptureComponent->MaxViewDistanceOverride>0?CaptureComponent->MaxViewDistanceOverride:UE_FLOAT_HUGE_DISTANCE/4.f;
   S.FullProjection=FReversedZOrthoMatrix(float(S.Layout.EffectiveWidthCm*.5),float(S.Layout.EffectiveWidthCm*.5),1.f/FMath::Max(Far-Near,KINDA_SMALL_NUMBER),-Near);
  }
 }
 S.DepthScale=Number(Owner,TEXT("DepthScale"),1);S.DepthOffset=Number(Owner,TEXT("DepthOffset"),0);
 S.BiasCm=Number(Owner,TEXT("BiasCm"),2);S.DepthMin=Number(Owner,TEXT("ValidDepthMin"),.01);
 S.DepthMax=Number(Owner,TEXT("ValidDepthMax"),5000);S.FeatherCm=Number(Owner,TEXT("EdgeFeatherCm"),10);
 S.PuddleSlopePower=FMath::Max(Number(Owner,TEXT("PuddleSlopePower"),double(PuddleSlopePower)),0.05);
 const FString Signature=FString::Printf(TEXT("%s|%.12g|%d|%d|%.12g|%.12g|%.12g|%.12g|%.12g|%.12g|%.12g|%d"),
  *S.CameraTransform.ToString(),S.Layout.EffectiveWidthCm,S.TileResolution,int32(Number(Owner,TEXT("MaxTilesPerAxis"),4)),
  Number(Owner,TEXT("TileMaxWidthCm"),4000),S.DepthScale,S.DepthOffset,S.BiasCm,S.DepthMin,S.DepthMax,S.FeatherCm,
  int32(ActorListHash(Owner)));
 S.Signature=FCrc::StrCrc32(*Signature);
 if (CaptureComponent) {
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(int32(CaptureComponent->CaptureSource)));
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(int32(CaptureComponent->ProjectionType)));
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(CaptureComponent->MaxViewDistanceOverride));
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(CaptureComponent->CustomNearClippingPlane));
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(bool(CaptureComponent->bOverride_CustomNearClippingPlane)));
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(CaptureComponent->LODDistanceFactor));
  const uint8 EffectiveRenderMode=bRestoring?SavedPrimitiveRenderMode:static_cast<uint8>(CaptureComponent->PrimitiveRenderMode);
  S.Signature=HashCombineFast(S.Signature,GetTypeHash(int32(EffectiveRenderMode)));
  auto HashActors=[&S](const auto& Actors) {
   S.Signature=HashCombineFast(S.Signature,GetTypeHash(Actors.Num()));
   for (const auto& Actor:Actors) if (IsValid(Actor.Get())) {
    S.Signature=HashCombineFast(S.Signature,GetTypeHash(Actor->GetUniqueID()));
    S.Signature=HashCombineFast(S.Signature,FCrc::StrCrc32(*Actor->GetActorTransform().ToString()));
   }
  };
  HashActors(CaptureComponent->ShowOnlyActors);HashActors(CaptureComponent->HiddenActors);
 }
 return S;
}

void URainDepthTilingComponent::InitializeCapture(USceneCaptureComponent2D* Source,UTextureRenderTarget2D* Target,UMaterialParameterCollection* Collection) {
 if (CaptureComponent && CaptureComponent!=Source && bCaptureInProgress) CancelCapture();
 CaptureComponent=Source;PublishedDepthRT=Target;WeatherCollection=Collection;
 RefreshCoveragePreview();
}
void URainDepthTilingComponent::SetReady(bool bReady) {
 if (GetWorld() && WeatherCollection)
  if (auto* MPC=GetWorld()->GetParameterCollectionInstance(WeatherCollection))
   MPC->SetScalarParameterValue(TEXT("RainCaptureReady"),bReady?1.f:0.f);
}
void URainDepthTilingComponent::SetShelterEnabled(bool bEnabled) {
 SetFlag(GetOwner(),TEXT("EnableDepthShelter"),bEnabled);
 if (!bEnabled && bCaptureInProgress) CancelCapture();
 bLastShelterEnabled=bEnabled;SetReady(bEnabled && bHasPublishedData);
 if (!bEnabled) CaptureStatus=TEXT("遮雨已关闭");
}

void URainDepthTilingComponent::OnRegister() {
 Super::OnRegister();
 if (ResolveReferences()) {
  if (auto* MPC=GetWorld()->GetParameterCollectionInstance(WeatherCollection)) {
   float Ready=0;MPC->GetScalarParameterValue(TEXT("RainCaptureReady"),Ready);bHasPublishedData=Ready>.5f;
  }
  bLastShelterEnabled=Flag(GetOwner(),TEXT("EnableDepthShelter"),true);
  RefreshCoveragePreview();
 }
}
void URainDepthTilingComponent::BeginPlay() {
 Super::BeginPlay();
 // Each game world must acquire its own complete capture before enabling it.
 bHasPublishedData=false;bNeedsRecapture=true;SetReady(false);ClearPreview();
}
void URainDepthTilingComponent::OnComponentDestroyed(bool bDestroyingHierarchy) {
 CancelCapture();ClearPreview();Super::OnComponentDestroyed(bDestroyingHierarchy);
}

void URainDepthTilingComponent::ApplyTranslucentShelterProxies() {
 RestoreTranslucentShelterProxies();
 if (!bIncludeTranslucentGlassShelter || !GetWorld() || !IsValid(CaptureComponent)) return;
 UMaterialInterface* ProxyMat=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/RainyWeather/Materials/Master/M_ShelterProxy_Masked.M_ShelterProxy_Masked"));
 if (!ProxyMat) return;
 UMaterial* GlassMaster=LoadObject<UMaterial>(nullptr,TEXT("/Game/RainyWeather/Materials/Master/M_Translucent.M_Translucent"));
 const bool bUseShowOnly=(CaptureComponent->PrimitiveRenderMode==ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList);
 auto ProcessActor=[&](AActor* Actor) {
  if (!IsValid(Actor) || Actor==GetOwner()) return;
  const bool bTaggedShelter=Actor->ActorHasTag(FName(TEXT("RainShelter")));
  TArray<UPrimitiveComponent*> Prims;
  Actor->GetComponents<UPrimitiveComponent>(Prims);
  for (UPrimitiveComponent* Comp:Prims) {
   if (!IsValid(Comp) || !Comp->IsRegistered() || !Comp->IsVisible() || Comp->bHiddenInSceneCapture) continue;
   const int32 NumMats=Comp->GetNumMaterials();
   for (int32 Slot=0;Slot<NumMats;++Slot) {
    UMaterialInterface* Mat=Comp->GetMaterial(Slot);
    if (!Mat || Mat==ProxyMat) continue;
    UMaterial* Base=Mat->GetMaterial();
    if (!Base || Base->GetBlendMode()!=BLEND_Translucent) continue;
    const bool bIsGlass=(GlassMaster && Base==GlassMaster);
    if (!bIsGlass && !bTaggedShelter) continue;
    SavedTranslucentOverrides.Add({Comp,Slot,Mat});
    Comp->SetMaterial(Slot,ProxyMat);
   }
  }
 };
 if (bUseShowOnly) {
  for (const auto& WeakActor:CaptureComponent->ShowOnlyActors) ProcessActor(WeakActor.Get());
 } else {
  for (TActorIterator<AActor> It(GetWorld());It;++It) ProcessActor(*It);
 }
}

void URainDepthTilingComponent::RestoreTranslucentShelterProxies() {
 for (int32 I=SavedTranslucentOverrides.Num()-1;I>=0;--I) {
  const auto& Entry=SavedTranslucentOverrides[I];
  if (UPrimitiveComponent* Comp=Entry.Comp.Get()) {
   Comp->SetMaterial(Entry.Slot,Entry.OriginalMat.Get());
  }
 }
 SavedTranslucentOverrides.Reset();
}

void URainDepthTilingComponent::RestoreCamera() {
 RestoreTranslucentShelterProxies();
 if (!bRestoring || !IsValid(CaptureComponent)) {bRestoring=false;return;}
 CaptureComponent->TextureTarget=SavedCaptureTarget;
 CaptureComponent->OrthoWidth=SavedOrthoWidth;
 CaptureComponent->bEnableOrthographicTiling=bSavedTiling;
 CaptureComponent->NumXTiles=SavedXTiles;CaptureComponent->NumYTiles=SavedYTiles;CaptureComponent->TileID=SavedTileId;
 CaptureComponent->bCaptureEveryFrame=bSavedCaptureEveryFrame;
 CaptureComponent->bCaptureOnMovement=bSavedCaptureOnMovement;
 CaptureComponent->bUseCustomProjectionMatrix=bSavedCustomProjection;
 CaptureComponent->CustomProjectionMatrix=SavedProjection;
 CaptureComponent->PrimitiveRenderMode=static_cast<ESceneCapturePrimitiveRenderMode>(SavedPrimitiveRenderMode);
 CaptureComponent->ShowFlags.SetParticles(bSavedShowParticles);
 CaptureComponent->SetComponentTickEnabled(bSavedTickEnabled);
 // Off-center projections never move or rotate the actual camera.
 bRestoring=false;SavedCaptureTarget=nullptr;
}
void URainDepthTilingComponent::RetireStaging() {
 if (StagingAtlas) {RetiredTargets.Add(StagingAtlas);StagingAtlas=nullptr;}
 if (TileTarget) {RetiredTargets.Add(TileTarget);TileTarget=nullptr;}
 if (!RetiredTargets.IsEmpty()) RetireFence.BeginFence(FRenderCommandFence::ESyncDepth::RHIThread);
}
void URainDepthTilingComponent::CancelCapture() {
 if (CopyBatch) CopyBatch->bCanceled.Store(true);
 CopyBatch.Reset();
 ++BatchId;RestoreCamera();RetireStaging();State=EBatchState::Idle;bCaptureInProgress=false;
 bNeedsRecapture=true;CompletedTiles=0;CaptureStatus=TEXT("已取消，待重新拍摄");
}

bool URainDepthTilingComponent::RequestCapture() {
 CancelCapture();
 if (!ResolveReferences()) {CaptureStatus=TEXT("缺少相机、深度RT或MPC");return false;}
 if (!Flag(GetOwner(),TEXT("EnableDepthShelter"),true)) {SetReady(false);CaptureStatus=TEXT("遮雨已关闭，未开始捕获");return false;}
 const FSnapshot S=ReadSnapshot();
 RefreshCoveragePreview();
 if (!S.Layout.bValid) {CaptureStatus=S.Layout.Reason;return false;}
 if (CaptureComponent->ProjectionType!=ECameraProjectionMode::Orthographic || CaptureComponent->CaptureSource!=SCS_SceneDepth) {
  CaptureStatus=TEXT("需要正交相机和SceneDepth捕获源");return false;
 }
 if (CaptureComponent->ShouldRenderWithMainViewResolution() || CaptureComponent->bRenderInMainRenderer) {
  CaptureStatus=TEXT("分块深度捕获不能使用主视图分辨率或主渲染器");return false;
 }
 if (!CaptureComponent->IsRegistered() || !CaptureComponent->IsVisible() || !GetWorld()->Scene) {
  CaptureStatus=TEXT("捕获相机未注册、不可见或场景尚未就绪");return false;
 }
 const IConsoleVariable* Override=IConsoleManager::Get().FindConsoleVariable(TEXT("r.SceneCapture.OverrideOrthographicTilingValues"));
 if (Override && Override->GetInt()!=0) {CaptureStatus=TEXT("引擎全局分块覆盖已启用，无法保证当前分块布局");return false;}
 if (!FMath::IsFinite(S.DepthScale) || S.DepthScale<=0 || S.DepthMax<=S.DepthMin) {CaptureStatus=TEXT("深度参数无效");return false;}
 ActiveSnapshot=S;CompletedTiles=0;LastCaptureFrame=MAX_uint64;
 CopyBatch=MakeShared<FRainDepthCopyBatch,ESPMode::ThreadSafe>();
 StagingAtlas=NewObject<UTextureRenderTarget2D>(this,NAME_None,RF_Transient);
 StagingAtlas->RenderTargetFormat=RTF_RGBA32f;StagingAtlas->ClearColor=FLinearColor::Transparent;
 StagingAtlas->bAutoGenerateMips=false;
 StagingAtlas->InitCustomFormat(S.Layout.AtlasResolution,S.Layout.AtlasResolution,PF_A32B32G32R32F,true);
 StagingAtlas->UpdateResourceImmediate(true);
 TileTarget=NewObject<UTextureRenderTarget2D>(this,NAME_None,RF_Transient);
 TileTarget->RenderTargetFormat=RTF_RGBA32f;TileTarget->ClearColor=FLinearColor::Transparent;
 TileTarget->bAutoGenerateMips=false;
 TileTarget->InitCustomFormat(S.TileResolution,S.TileResolution,PF_A32B32G32R32F,true);
 TileTarget->UpdateResourceImmediate(true);
 SavedCaptureTarget=CaptureComponent->TextureTarget;SavedOrthoWidth=CaptureComponent->OrthoWidth;
 SavedRelativeTransform=CaptureComponent->GetRelativeTransform();
 bSavedTickEnabled=CaptureComponent->IsComponentTickEnabled();
 bSavedTiling=CaptureComponent->bEnableOrthographicTiling;SavedXTiles=CaptureComponent->NumXTiles;SavedYTiles=CaptureComponent->NumYTiles;SavedTileId=CaptureComponent->TileID;
 bSavedCaptureEveryFrame=CaptureComponent->bCaptureEveryFrame;bSavedCaptureOnMovement=CaptureComponent->bCaptureOnMovement;
 bSavedCustomProjection=CaptureComponent->bUseCustomProjectionMatrix;SavedProjection=CaptureComponent->CustomProjectionMatrix;
 SavedPrimitiveRenderMode=static_cast<uint8>(CaptureComponent->PrimitiveRenderMode);
 bSavedShowParticles=CaptureComponent->ShowFlags.Particles;
 bRestoring=true;
 CaptureComponent->SetComponentTickEnabled(false);
 CaptureComponent->bCaptureEveryFrame=false;CaptureComponent->bCaptureOnMovement=false;
 // When CaptureActors is empty, automatically capture all scene primitives (excluding particles)
 // so any opaque roof/slab or translucent glass shelter works out-of-the-box without manual registration.
 if (!HasValidCaptureActors(GetOwner())) {
  CaptureComponent->PrimitiveRenderMode=ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
  CaptureComponent->ShowFlags.SetParticles(false);
 }
 // Never give the atlas to SceneCapture: UE resizes its target to CaptureSize.
 CaptureComponent->bEnableOrthographicTiling=false;
 CaptureComponent->bUseCustomProjectionMatrix=true;
 CaptureComponent->TextureTarget=TileTarget;CaptureComponent->OrthoWidth=float(S.Layout.EffectiveWidthCm);
 CaptureComponent->TileID=0;
 bCaptureInProgress=true;State=EBatchState::Capturing;
 if (!bHasPublishedData) SetReady(false);
 CaptureStatus=FString::Printf(TEXT("拍摄中 0/%d"),S.Layout.TotalTiles);return true;
}

void URainDepthTilingComponent::PublishSnapshot(const FSnapshot& S) {
 auto* MPC=GetWorld()?GetWorld()->GetParameterCollectionInstance(WeatherCollection):nullptr;
 if (!MPC) return;
 auto Scalar=[MPC](const TCHAR* Name,double Value){MPC->SetScalarParameterValue(Name,float(Value));};
 auto Vector=[MPC](const TCHAR* Name,FVector Value){MPC->SetVectorParameterValue(Name,FLinearColor(float(Value.X),float(Value.Y),float(Value.Z),0));};
 Scalar(TEXT("RainHalfWidthCm"),S.Layout.EffectiveWidthCm*.5);Scalar(TEXT("RainHalfHeightCm"),S.Layout.EffectiveWidthCm*.5);
 Scalar(TEXT("RainDepthScale"),S.DepthScale);Scalar(TEXT("RainDepthOffset"),S.DepthOffset);
 Scalar(TEXT("RainBiasCm"),S.BiasCm);Scalar(TEXT("RainValidDepthMin"),S.DepthMin);Scalar(TEXT("RainValidDepthMax"),S.DepthMax);
 Scalar(TEXT("RainEdgeFeatherCm"),S.FeatherCm);
 Scalar(TEXT("PuddleSlopePower"),FMath::Max(S.PuddleSlopePower,0.05));
 Vector(TEXT("RainCaptureOrigin"),S.CameraTransform.GetLocation());
 Vector(TEXT("RainCaptureRight"),S.CameraTransform.GetRotation().GetRightVector());
 Vector(TEXT("RainCaptureUp"),S.CameraTransform.GetRotation().GetUpVector());
 Vector(TEXT("RainCaptureForward"),S.CameraTransform.GetRotation().GetForwardVector());
 SetReady(Flag(GetOwner(),TEXT("EnableDepthShelter"),true));
}
void URainDepthTilingComponent::PushShelterPowerToMPC() {
 if (!ResolveReferences()) return;
 if (auto* MPC=GetWorld()?GetWorld()->GetParameterCollectionInstance(WeatherCollection):nullptr) {
  const double Val=FMath::Max(Number(GetOwner(),TEXT("PuddleSlopePower"),double(PuddleSlopePower)),0.05);
  MPC->SetScalarParameterValue(TEXT("PuddleSlopePower"),float(Val));
 }
}
void URainDepthTilingComponent::QueueAtlasCommit() {
 if (!StagingAtlas || !PublishedDepthRT || !CopyBatch) {CancelCapture();return;}
 const int32 R=ActiveSnapshot.Layout.AtlasResolution;
 // All tile copies have passed their RHI fence and bounds checks. The published
 // object is touched only in this final commit, never during tile accumulation.
 const auto CommitBatch=CopyBatch;
 PublishedDepthRT->bAutoGenerateMips=false;
 if (PublishedDepthRT->SizeX!=R || PublishedDepthRT->SizeY!=R || PublishedDepthRT->GetFormat()!=PF_A32B32G32R32F)
  PublishedDepthRT->InitCustomFormat(R,R,PF_A32B32G32R32F,true);
 PublishedDepthRT->UpdateResourceImmediate(false);
 QueueRegionCopy(StagingAtlas,PublishedDepthRT,FIntPoint(R,R),FIntPoint(R,R),FIntPoint::ZeroValue,R,CommitBatch,true);
 // Wait without processing game-thread callbacks: no cancel/new request can
 // interleave a resized output texture with another batch's mapping parameters.
 // Render commands remain ordered; the next scene frame gets the complete copy
 // and its matching MPC data together. Tile captures themselves remain async.
 CopyFence.BeginFence(FRenderCommandFence::ESyncDepth::RHIThread);
 CopyFence.Wait(false);
 if (!CommitBatch->Error.IsEmpty() || !CommitBatch->bCommitCopied) {
  const FString Error=CommitBatch->Error.IsEmpty()?TEXT("完整深度图发布失败"):CommitBatch->Error;
  bHasPublishedData=false;SetReady(false);CancelCapture();CaptureStatus=Error;return;
 }
 bHasPublishedData=true;PublishedSnapshot=ActiveSnapshot;
 PublishSnapshot(PublishedSnapshot);
 State=EBatchState::Idle;bCaptureInProgress=false;bNeedsRecapture=ReadSnapshot().Signature!=PublishedSnapshot.Signature;
 StagingAtlas=nullptr;TileTarget=nullptr;CopyBatch.Reset();
 CaptureStatus=FString::Printf(TEXT("已完成 %d/%d"),CompletedTiles,PublishedSnapshot.Layout.TotalTiles);
 OnCaptureCommitted.Broadcast();
}

void URainDepthTilingComponent::TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* ThisTickFunction) {
 Super::TickComponent(DeltaTime,TickType,ThisTickFunction);
 if (!ResolveReferences()) return;
 if (!RetiredTargets.IsEmpty() && RetireFence.IsFenceComplete()) RetiredTargets.Empty();
 PushShelterPowerToMPC();
 const bool Enabled=Flag(GetOwner(),TEXT("EnableDepthShelter"),true);
 if (Enabled!=bLastShelterEnabled) {
  bLastShelterEnabled=Enabled;
  if (!Enabled && bCaptureInProgress) CancelCapture();
  SetReady(Enabled && bHasPublishedData);
 }
 const FSnapshot Current=ReadSnapshot();
 if (Current.Signature!=LastPreviewSignature) {
  if (bCaptureInProgress && Current.Signature!=ActiveSnapshot.Signature) {CancelCapture();CaptureStatus=TEXT("参数或范围已变化，待重新拍摄");}
  RefreshCoveragePreview();
 }
 if (State==EBatchState::Capturing) {
  if (GFrameCounter==LastCaptureFrame) return;
  LastCaptureFrame=GFrameCounter;
  CaptureComponent->CustomProjectionMatrix=CropProjection(ActiveSnapshot.FullProjection,CompletedTiles,ActiveSnapshot.Layout.TilesPerAxis);
  ApplyTranslucentShelterProxies();
  CaptureComponent->CaptureScene();
  RestoreTranslucentShelterProxies();
  const int32 TileSize=ActiveSnapshot.TileResolution,AtlasSize=ActiveSnapshot.Layout.AtlasResolution,N=ActiveSnapshot.Layout.TilesPerAxis;
  QueueRegionCopy(TileTarget,StagingAtlas,FIntPoint(TileSize,TileSize),FIntPoint(AtlasSize,AtlasSize),
   FIntPoint((CompletedTiles%N)*TileSize,(CompletedTiles/N)*TileSize),TileSize,CopyBatch);
  ++CompletedTiles;CaptureStatus=FString::Printf(TEXT("拍摄中 %d/%d"),CompletedTiles,ActiveSnapshot.Layout.TotalTiles);
  if (CompletedTiles>=ActiveSnapshot.Layout.TotalTiles) {
   RestoreCamera();CopyFence.BeginFence(FRenderCommandFence::ESyncDepth::RHIThread);State=EBatchState::WaitingTiles;CaptureStatus=TEXT("所有块已提交，等待深度复制完成");
  }
 } else if (State==EBatchState::WaitingTiles && CopyFence.IsFenceComplete()) {
  if (ReadSnapshot().Signature!=ActiveSnapshot.Signature) {CancelCapture();return;}
  if (!CopyBatch || !CopyBatch->Error.IsEmpty() || CopyBatch->CopiedTiles!=ActiveSnapshot.Layout.TotalTiles) {
   const FString Error=CopyBatch && !CopyBatch->Error.IsEmpty()?CopyBatch->Error:TEXT("深度块未全部复制，保留上一批缓存");
   CancelCapture();CaptureStatus=Error;return;
  }
  QueueAtlasCommit();
 }
}

void URainDepthTilingComponent::ClearPreview() {
#if WITH_EDITOR
 for (UBoxComponent* Box:PreviewBoxes) if (IsValid(Box)) Box->DestroyComponent();
 PreviewBoxes.Empty();
#endif
}
void URainDepthTilingComponent::BuildPreview(const FSnapshot& S) {
#if WITH_EDITOR
 if (!GetWorld() || GetWorld()->IsGameWorld() || !GetOwner() || GetOwner()->IsTemplate()) {ClearPreview();return;}
 if (!Flag(GetOwner(),TEXT("ShowCoverageGrid"),true) || S.Layout.EffectiveWidthCm<=0 || !FMath::IsFinite(S.Layout.EffectiveWidthCm)) {ClearPreview();return;}
 const int32 Count=S.Layout.bValid?S.Layout.TotalTiles+1:1;
 if (PreviewBoxes.Num()!=Count) {
  ClearPreview();
  for (int32 I=0;I<Count;++I) {
   auto* Box=NewObject<UBoxComponent>(GetOwner(),NAME_None,RF_Transient|RF_DuplicateTransient);
   Box->SetIsVisualizationComponent(true);Box->bIsEditorOnly=true;Box->SetHiddenInGame(true);
   Box->SetHiddenInSceneCapture(true);
   Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);Box->SetGenerateOverlapEvents(false);
   Box->SetCanEverAffectNavigation(false);Box->SetCastShadow(false);
   Box->SetupAttachment(GetOwner()->GetRootComponent());Box->SetAbsolute(false,false,true);
   Box->RegisterComponent();PreviewBoxes.Add(Box);
  }
 }
 const FVector Right=S.CameraTransform.GetRotation().GetRightVector(),Up=S.CameraTransform.GetRotation().GetUpVector(),Forward=S.CameraTransform.GetRotation().GetForwardVector();
 const FVector Origin=S.CameraTransform.GetLocation()+Forward*1000.;
 const FQuat Rotation=FRotationMatrix::MakeFromXY(Right,Up).ToQuat();
 for (int32 I=0;I<PreviewBoxes.Num();++I) {
  UBoxComponent* Box=PreviewBoxes[I];const bool Outer=I==0;
  const FVector2D Offset=Outer?FVector2D::ZeroVector:GetTileCenterOffset(I-1,S.Layout);
  const double Width=Outer?S.Layout.EffectiveWidthCm:S.Layout.TileWidthCm;
  Box->ShapeColor=Outer?(S.Layout.bValid?FColor::Green:FColor::Red):FColor::Cyan;
  Box->SetWorldTransform(FTransform(Rotation,Origin+Right*Offset.X+Up*Offset.Y,FVector::OneVector));
  Box->SetBoxExtent(FVector(Width*.5,Width*.5,1),false);Box->MarkRenderStateDirty();
 }
#endif
}
void URainDepthTilingComponent::RefreshCoveragePreview() {
 if (!ResolveReferences()) return;
 const FSnapshot S=ReadSnapshot();
 EffectiveCoverageWidthCm=S.Layout.EffectiveWidthCm;TilesPerAxis=S.Layout.TilesPerAxis;TotalTiles=S.Layout.TotalTiles;OutputResolution=S.Layout.AtlasResolution;
 bNeedsRecapture=!bHasPublishedData || S.Signature!=PublishedSnapshot.Signature;
 if (!bCaptureInProgress) {
  if (S.Layout.bValid) {
   CaptureComponent->OrthoWidth=float(S.Layout.EffectiveWidthCm);
   CaptureStatus=bNeedsRecapture?TEXT("设置已变化，待重新拍摄"):TEXT("深度图已就绪");
  } else CaptureStatus=S.Layout.Reason;
 }
 BuildPreview(S);LastPreviewSignature=S.Signature;
}

