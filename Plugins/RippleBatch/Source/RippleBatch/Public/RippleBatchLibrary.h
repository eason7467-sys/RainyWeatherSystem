#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RippleBatchLibrary.generated.h"

class UMeshComponent;
class UMaterialInstanceDynamic;
class UNiagaraComponent;
class UNiagaraSystem;
class UTextureRenderTarget2D;

UCLASS(Transient)
class RIPPLEBATCH_API URippleBenchmarkComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    URippleBenchmarkComponent();
    virtual void TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* Function) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    void Finish();
    int32 TargetCount=500,OriginalLimit=500;
    double BeginReal=0,LastReal=0,Warmup=5,Duration=60;
    FString Label,Rows;
    bool Finished=false;
    int32 Samples=0;
};

struct FRippleBatchLive
{
    FVector Position, Normal;
    double Start = 0, Lifetime = 0, Amplitude = 0;
    int32 Slot = INDEX_NONE;
};

struct FWetImpactLive
{
    FVector Position;
    double Start = 0;
    float Lifetime = .2f, Strength = .12f, Radius = 3.f;
};

UCLASS(Transient)
class RIPPLEBATCH_API URippleBatchComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    URippleBatchComponent();
    virtual void TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* Function) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    void EnsurePool();
    void Sync();
    bool Trigger(const FVector& Position,const FVector& Normal);
    bool TriggerWetImpact(const FVector& Position,const FVector& Normal);
    void Draw(UObject* Region);
    void Clear();
    void FlushSplashes();
    UPROPERTY(Transient) TObjectPtr<UNiagaraComponent> Splash;
    UPROPERTY(Transient) TObjectPtr<UNiagaraSystem> SourceSplash;
    TArray<FRippleBatchLive> Live;
    TArray<FWetImpactLive> WetLive;
    TArray<int32> FreeSlots;
    TArray<FVector> PendingPositions;
    TArray<FQuat> PendingRotations;
    TArray<float> PendingLifetimes,PendingStarts;
    TArray<int32> PendingRoles;
    int32 KnownPoolSize = 0;
    uint64 LastSyncFrame = MAX_uint64;
    bool bInitialized = false;
    bool bFrustumCull = true;
    bool bMeasureWithoutSplashes = false,bMeasureWithoutRipples = false;
    int32 LastSubmitted = 0,LastCulled = 0;
    int32 SplashBatchSequence=0;
};

UCLASS()
class RIPPLEBATCH_API URippleBatchLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchEnsurePool(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchSync(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchUpdate(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static bool BatchTryTriggerImpact(UObject* Manager,FVector PositionWS,FVector NormalWS);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Wet Impact") static bool BatchTryWetImpact(UObject* Manager,FVector PositionWS,FVector NormalWS);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchDrawRegion(UObject* Manager,int32 RegionIndex,UObject* OverrideRegion);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchClear(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchEnsureRegion(UObject* Manager,UObject* Region);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static FString BatchDiagnostics(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchSetFrustumCulling(UObject* Manager,bool Enabled);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchScanAutoReceivers(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static bool BatchRegisterSurface(UObject* Manager,UMeshComponent* Mesh,int32 SlotIndex,UMaterialInstanceDynamic* ExistingMID);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch") static void BatchRefreshReceiverBindings(UObject* Manager);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Weather") static void InitializeWeatherSkyNative(UObject* WeatherController);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Weather") static void ApplyWeatherSkyLightingNative(UObject* WeatherController);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Verification") static void StartControlledBenchmark(UObject* Manager,int32 TargetCount,float DurationSeconds,FString Label);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Verification") static void SetMeasurementStages(UObject* Manager,bool WithoutSplashes,bool WithoutRipples);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Verification") static UObject* CreateVerificationRegion(UObject* Manager,UObject* Source,UTextureRenderTarget2D* Target,FVector Size);
    UFUNCTION(BlueprintCallable,Category="Ripple Batch|Editor") static FString SyncBlueprintDefaultsFromActor(AActor* InstanceActor,bool bApplyChanges);
};
