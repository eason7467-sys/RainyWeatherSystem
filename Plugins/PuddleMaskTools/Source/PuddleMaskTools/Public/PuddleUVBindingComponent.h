#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "PuddleUVBindingComponent.generated.h"
class UStaticMeshComponent;
class UPuddleMaskAsset;
class UTexture2D;
class UMaterialInterface;
class UMaterialInstanceDynamic;

UCLASS(ClassGroup=(PuddleMask),meta=(BlueprintSpawnableComponent))
class PUDDLEMASKTOOLS_API UPuddleUVBindingComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UPuddleUVBindingComponent();
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Puddle Mask") TObjectPtr<UStaticMeshComponent> Target;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Puddle Mask") TObjectPtr<UPuddleMaskAsset> Mask;
    UPROPERTY(VisibleAnywhere,Transient,Category="Puddle Mask") FString Status;
    UFUNCTION(BlueprintCallable,Category="Puddle Mask") void RefreshBinding();
    UFUNCTION(BlueprintCallable,Category="Puddle Mask") void ReloadMask();
    void Preview(UTexture2D* InTexture);
    void Restore();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
    virtual void TickComponent(float Delta,ELevelTick Tick,FActorComponentTickFunction* Function) override;
private:
    struct FSlot {int32 Index;TWeakObjectPtr<UMaterialInstanceDynamic> MID;TWeakObjectPtr<UMaterialInterface> Original;TWeakObjectPtr<UTexture> Previous;float Enabled=0,Channel=0;FLinearColor Bounds;bool Created=false;};
    TArray<FSlot> Slots;
    UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Retained;
    UPROPERTY(Transient) TObjectPtr<UTexture2D> Texture;
    UPROPERTY(Transient) TObjectPtr<UPuddleMaskAsset> Loaded;
    bool bPreview=false;
};
