#include "PuddleMaskController.h"
#include "PuddleMaskAsset.h"
#include "Components/SceneComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "LandscapeProxy.h"
#include "LandscapeComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "UnrealClient.h"

static const FName MaskParameter(TEXT("PuddleRegionMask"));

APuddleMaskController::APuddleMaskController()
{
    PrimaryActorTick.bCanEverTick = true;
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void APuddleMaskController::PublishEnabled(bool bValue)
{
    if(!bValue && !bOwnsCollection)return;
    if (GetWorld() && Collection)
    {
        auto* Values = GetWorld()->GetParameterCollectionInstance(Collection);
        Values->SetScalarParameterValue(TEXT("PaintMaskEnabled"), bValue ? 1.f : 0.f);
        bOwnsCollection=bValue;
        if (bValue)
        {
            Values->SetVectorParameterValue(TEXT("PaintMaskMinXY"), FLinearColor(LiveMin.X, LiveMin.Y, 0, 0));
            Values->SetVectorParameterValue(TEXT("PaintMaskSizeXY"), FLinearColor(LiveSize.X, LiveSize.Y, 0, 0));
        }
    }
}

void APuddleMaskController::ReloadSavedMask()
{
    LoadedMask = Mask;
    if (!Mask || !Mask->IsValidMask())
    {
        LiveTexture = nullptr;
        Status = TEXT("Mask资产为空或数据不完整，使用原范围。");
        PublishEnabled(false);
        return;
    }
    LiveTexture = UTexture2D::CreateTransient(Mask->Resolution, Mask->Resolution, PF_G8, NAME_None, MakeArrayView(Mask->Pixels));
    if (LiveTexture)
    {
        LiveTexture->SRGB = false;
        LiveTexture->CompressionSettings = TC_Grayscale;
        LiveTexture->Filter = TF_Bilinear;
        LiveTexture->AddressX = LiveTexture->AddressY = TA_Clamp;
        LiveTexture->NeverStream = true;
        LiveTexture->UpdateResource();
        LiveMin = Mask->MinXY; LiveSize = Mask->SizeXY;
    }
}

void APuddleMaskController::BeginPlay()
{
    Super::BeginPlay();
    ReloadSavedMask();
    RefreshBindings();
}

void APuddleMaskController::EndPlay(const EEndPlayReason::Type Reason)
{
    PublishEnabled(false);
    RestoreBindings();
    Super::EndPlay(Reason);
}

void APuddleMaskController::Destroyed()
{
    PublishEnabled(false);
    RestoreBindings();
    Super::Destroyed();
}

void APuddleMaskController::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    RefreshSeconds += DeltaSeconds;
    if (RefreshSeconds >= .2f)
    {
        RefreshSeconds = 0;
        if (!bPreviewActive && LoadedMask != Mask) ReloadSavedMask();
        RefreshBindings();
        if(FParse::Param(FCommandLine::Get(),TEXT("PuddleMaskAcceptance")) && GetWorld()->IsGameWorld())
        {
            ++AcceptanceTicks;
            if(AcceptanceTicks==30)
            {
                const FString Result=ValidateBindings();
                const FString Directory=FPaths::ProjectSavedDir()/TEXT("PuddleMaskTools");
                IFileManager::Get().MakeDirectory(*Directory,true);
                FFileHelper::SaveStringToFile(Result,*(Directory/TEXT("packaged_acceptance.txt")));
                UE_LOG(LogTemp,Display,TEXT("PUDDLE_ACCEPTANCE %s"),*Result);
                FScreenshotRequest::RequestScreenshot(Directory/TEXT("packaged_sample.png"),false,false);
                bAcceptanceWritten=true;
            }
            if(AcceptanceTicks>40 && bAcceptanceWritten && GetWorld()->WorldType==EWorldType::Game) FPlatformMisc::RequestExit(false);
        }
    }
}

void APuddleMaskController::SetEditorPreview(UTexture2D* Texture, FVector2D Min, FVector2D Size)
{
    const bool Changed=!bPreviewActive || LiveTexture!=Texture || LiveMin!=Min || LiveSize!=Size;
    bPreviewActive = true;
    LiveTexture = Texture; LiveMin = Min; LiveSize = Size;
    if(Changed) RefreshBindings();
}

void APuddleMaskController::EndEditorPreview()
{
    bPreviewActive = false;
    PublishEnabled(false);
    RestoreBindings();
    LiveTexture = nullptr;
}

void APuddleMaskController::RestoreBindings()
{
    for (auto& Binding : Bindings)
    {
        auto* Component = Binding.Component.Get();
        auto* MID = Binding.Applied.Get();
        if (!Component || !MID || Component->GetMaterial(Binding.Slot) != MID) continue;
        float UVEnabled=0;MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PuddleUVEnabled")),UVEnabled);if(UVEnabled>.5f)continue;
        if (Binding.bCreatedMID) Component->SetMaterial(Binding.Slot, Binding.Original.Get());
        else MID->SetTextureParameterValue(MaskParameter, Binding.PreviousTexture.Get());
    }
    Bindings.Empty();
    for (auto& Binding : Landscapes)
    {
        if (auto* Landscape = Binding.Landscape.Get())
        {
            Landscape->bUseDynamicMaterialInstance = Binding.bPreviousDynamic;
            for (auto& Pair : Binding.PreviousTextures)
                if (Pair.Key.IsValid()) Pair.Key->SetTextureParameterValue(MaskParameter, Pair.Value.Get());
#if WITH_EDITOR
            if (!Binding.bPreviousDynamic) Landscape->UpdateAllComponentMaterialInstances();
#endif
        }
    }
    Landscapes.Empty();
    RetainedBindings.Empty();
    BoundSlots = 0;
}

void APuddleMaskController::RefreshBindings()
{
    const double Start=FPlatformTime::Seconds();
    ON_SCOPE_EXIT { LastBindingMilliseconds=(FPlatformTime::Seconds()-Start)*1000; };
    if (!GetWorld() || !ReceiverParent || !Collection) return;
    int32 ActiveControllers = 0;
    for (TActorIterator<APuddleMaskController> It(GetWorld()); It; ++It) if (It->bEnabled) ++ActiveControllers;
    if (!bEnabled || ActiveControllers != 1 || !LiveTexture)
    {
        PublishEnabled(false);
        if (!Bindings.IsEmpty() || !Landscapes.IsEmpty()) RestoreBindings();
        if (ActiveControllers > 1) Status = TEXT("检测到多个启用的Mask控制器，请保留一个。");
        return;
    }
    BoundSlots = 0;
    Bindings.RemoveAll([](const FBinding& B) { return !B.Component.IsValid() || B.Component->GetMaterial(B.Slot)!=B.Applied.Get(); });
    for (TActorIterator<AActor> Actor(GetWorld()); Actor; ++Actor)
    {
        if (auto* Landscape = Cast<ALandscapeProxy>(*Actor))
        {
            if (Landscape->LandscapeMaterial && Landscape->LandscapeMaterial->GetMaterial() == ReceiverParent)
            {
                if (!Landscapes.ContainsByPredicate([Landscape](const FLandscapeBinding& B) { return B.Landscape == Landscape; }))
                {
                    FLandscapeBinding SavedBinding; SavedBinding.Landscape=Landscape; SavedBinding.bPreviousDynamic=Landscape->bUseDynamicMaterialInstance;
                    if (SavedBinding.bPreviousDynamic)
                        for (ULandscapeComponent* Component : Landscape->LandscapeComponents)
                            if (Component) for (UMaterialInstanceDynamic* MID : Component->MaterialInstancesDynamic)
                                if (MID) { UTexture* Previous=nullptr; MID->GetTextureParameterValue(FMaterialParameterInfo(MaskParameter),Previous); SavedBinding.PreviousTextures.Emplace(MID,Previous); if(Previous)RetainedBindings.AddUnique(Previous); }
                    Landscapes.Add(MoveTemp(SavedBinding));
                    Landscape->bUseDynamicMaterialInstance = true;
#if WITH_EDITOR
                    if (!Landscapes.Last().bPreviousDynamic) Landscape->UpdateAllComponentMaterialInstances();
#else
                    Landscape->ReregisterAllComponents();
#endif
                }
                Landscape->SetLandscapeMaterialTextureParameterValue(MaskParameter, LiveTexture);
                ++BoundSlots;
            }
            continue;
        }
        TInlineComponentArray<UPrimitiveComponent*> Components(*Actor);
        for (auto* Component : Components)
        {
            for (int32 Slot = 0; Slot < Component->GetNumMaterials(); ++Slot)
            {
                auto* Current = Component->GetMaterial(Slot);
                if (!Current || Current->GetMaterial() != ReceiverParent) continue;
                float UVEnabled=0;Current->GetScalarParameterValue(FMaterialParameterInfo(TEXT("PuddleUVEnabled")),UVEnabled);if(UVEnabled>.5f)continue;
                auto* MID = Cast<UMaterialInstanceDynamic>(Current);
                auto* Existing = Bindings.FindByPredicate([Component, Slot, MID](const FBinding& B) {
                    return B.Component == Component && B.Slot == Slot && B.Applied == MID;
                });
                if (!Existing)
                {
                    FBinding Binding;
                    Binding.Component = Component; Binding.Slot = Slot; Binding.Original = Current;
                    Binding.bCreatedMID = !MID;
                    UTexture* Previous = nullptr;
                    Current->GetTextureParameterValue(FMaterialParameterInfo(MaskParameter), Previous);
                    Binding.PreviousTexture = Previous;
                    RetainedBindings.AddUnique(Current);
                    if(Previous) RetainedBindings.AddUnique(Previous);
                    if (!MID) MID = Component->CreateDynamicMaterialInstance(Slot);
                    if (!MID) continue;
                    Binding.Applied = MID;
                    Bindings.Add(Binding);
                }
                MID->SetTextureParameterValue(MaskParameter, LiveTexture);
                ++BoundSlots;
            }
        }
    }
    RetainedBindings.Reset();
    for(const auto& B:Bindings){if(B.Original.IsValid())RetainedBindings.AddUnique(B.Original.Get());if(B.PreviousTexture.IsValid())RetainedBindings.AddUnique(B.PreviousTexture.Get());}
    for(const auto& B:Landscapes)for(const auto& P:B.PreviousTextures)if(P.Value.IsValid())RetainedBindings.AddUnique(P.Value.Get());
    PublishEnabled(true);
    Status = FString::Printf(TEXT("已绑定%d个接收槽/地形，世界XY共享遮罩。"), BoundSlots);
}

FString APuddleMaskController::ValidateBindings() const
{
    if(!GetWorld() || !Collection || !Mask || !Mask->IsValidMask())return TEXT("FAIL invalid world/collection/mask");
    float Enabled=0;GetWorld()->GetParameterCollectionInstance(Collection)->GetScalarParameterValue(TEXT("PaintMaskEnabled"),Enabled);
    FLinearColor Min,Size;auto* Values=GetWorld()->GetParameterCollectionInstance(Collection);
    Values->GetVectorParameterValue(TEXT("PaintMaskMinXY"),Min);Values->GetVectorParameterValue(TEXT("PaintMaskSizeXY"),Size);
    int32 Checked=0,Errors=0;
    for(const auto& B:Bindings)if(B.Component.IsValid())
    {
        auto* MID=Cast<UMaterialInstanceDynamic>(B.Component->GetMaterial(B.Slot));UTexture* T=nullptr;
        if(!MID || !MID->GetTextureParameterValue(FMaterialParameterInfo(MaskParameter),T) || T!=LiveTexture)++Errors;
        ++Checked;
    }
    const bool OK=Enabled==1 && Checked>0 && Errors==0 && FMath::IsNearlyEqual(double(Min.R),LiveMin.X,.01) && FMath::IsNearlyEqual(double(Size.G),LiveSize.Y,.01);
    return FString::Printf(TEXT("%s bound=%d checked=%d errors=%d enabled=%.0f linear=%d resolution=%d last_scan_ms=%.4f world=%d"),OK?TEXT("PASS"):TEXT("FAIL"),BoundSlots,Checked,Errors,Enabled,LiveTexture && !LiveTexture->SRGB,Mask->Resolution,LastBindingMilliseconds,int32(GetWorld()->WorldType));
}
