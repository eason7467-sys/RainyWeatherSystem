#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "PuddleMaskController.generated.h"
class UPuddleMaskAsset;
class UTexture2D;
class UMaterial;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UMaterialParameterCollection;
class UPrimitiveComponent;
class ALandscapeProxy;

UCLASS()
class PUDDLEMASKTOOLS_API APuddleMaskController : public AActor
{
    GENERATED_BODY()
public:
    APuddleMaskController();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Puddle Mask") TObjectPtr<UPuddleMaskAsset> Mask;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Puddle Mask") bool bEnabled = true;
    UPROPERTY(EditAnywhere, Category="Puddle Mask") TObjectPtr<UMaterial> ReceiverParent;
    UPROPERTY(EditAnywhere, Category="Puddle Mask") TObjectPtr<UMaterialParameterCollection> Collection;
    UPROPERTY(VisibleAnywhere, Transient, Category="Puddle Mask") FString Status;
    UPROPERTY(VisibleAnywhere, Transient, Category="Puddle Mask") int32 BoundSlots = 0;
    UPROPERTY(VisibleAnywhere, Transient, Category="Puddle Mask") double LastBindingMilliseconds = 0;
    UFUNCTION(BlueprintCallable, Category="Puddle Mask") FString ValidateBindings() const;
    UFUNCTION(BlueprintCallable, Category="Puddle Mask") void RefreshBindings();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask") void ReloadSavedMask();
    void SetEditorPreview(UTexture2D* Texture, FVector2D Min, FVector2D Size);
    void EndEditorPreview();
    void RestoreBindings();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void Tick(float DeltaSeconds) override;
    virtual void Destroyed() override;
    virtual bool ShouldTickIfViewportsOnly() const override { return bPreviewActive; }
private:
    struct FBinding
    {
        TWeakObjectPtr<UPrimitiveComponent> Component;
        int32 Slot = 0;
        TWeakObjectPtr<UMaterialInterface> Original;
        TWeakObjectPtr<UMaterialInstanceDynamic> Applied;
        bool bCreatedMID = false;
        TWeakObjectPtr<UTexture> PreviousTexture;
    };
    struct FLandscapeBinding
    {
        TWeakObjectPtr<ALandscapeProxy> Landscape;
        bool bPreviousDynamic = false;
        TArray<TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, TWeakObjectPtr<UTexture>>> PreviousTextures;
    };
    TArray<FBinding> Bindings;
    TArray<FLandscapeBinding> Landscapes;
    UPROPERTY(Transient) TArray<TObjectPtr<UObject>> RetainedBindings;
    UPROPERTY(Transient) TObjectPtr<UTexture2D> LiveTexture;
    UPROPERTY(Transient) TObjectPtr<UPuddleMaskAsset> LoadedMask;
    FVector2D LiveMin, LiveSize;
    bool bPreviewActive = false;
    bool bOwnsCollection = false;
    float RefreshSeconds = 0;
    int32 AcceptanceTicks = 0;
    bool bAcceptanceWritten = false;
    void PublishEnabled(bool bValue);
};
