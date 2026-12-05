#include "RippleBatchLibrary.h"
#include "RippleBatchRender.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "NiagaraDataInterfaceArrayFunctionLibrary.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/LocalPlayer.h"
#include "Engine/GameViewportClient.h"
#include "EngineUtils.h"
#include "Components/BoxComponent.h"
#include "Components/MeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/SkyLight.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "SceneView.h"
#include "UObject/UnrealType.h"
#include "UObject/StructOnScope.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "RHI.h"
#include "RenderTimer.h"
#include "TimerManager.h"
#include "Widgets/SWindow.h"
#include "HAL/PlatformApplicationMisc.h"
#include "NiagaraSystemInstanceController.h"
#include "NiagaraSystemInstance.h"
#include "NiagaraEmitterInstance.h"
#include "NiagaraEmitter.h"

CSV_DEFINE_CATEGORY(RippleBatch,true);
namespace
{
FProperty* Prop(UObject* O,FName N){return O?FindFProperty<FProperty>(O->GetClass(),N):nullptr;}
double Num(UObject* O,FName N){if(auto* P=CastField<FNumericProperty>(Prop(O,N))){const void* V=P->ContainerPtrToValuePtr<void>(O);return P->IsFloatingPoint()?P->GetFloatingPointPropertyValue(V):P->GetSignedIntPropertyValue(V);}return 0;}
void SetNum(UObject* O,FName N,double V){if(auto* P=CastField<FNumericProperty>(Prop(O,N))){void* D=P->ContainerPtrToValuePtr<void>(O);if(P->IsFloatingPoint())P->SetFloatingPointPropertyValue(D,V);else P->SetIntPropertyValue(D,int64(V));}}
bool Flag(UObject* O,FName N){auto* P=CastField<FBoolProperty>(Prop(O,N));return P&&P->GetPropertyValue_InContainer(O);}
void SetFlag(UObject* O,FName N,bool V){if(auto* P=CastField<FBoolProperty>(Prop(O,N)))P->SetPropertyValue_InContainer(O,V);}
FVector Vec(UObject* O,FName N){if(auto* P=CastField<FStructProperty>(Prop(O,N)))if(P->Struct==TBaseStructure<FVector>::Get())return *P->ContainerPtrToValuePtr<FVector>(O);return FVector::ZeroVector;}
void SetVec(UObject* O,FName N,const FVector& V){if(auto* P=CastField<FStructProperty>(Prop(O,N)))if(P->Struct==TBaseStructure<FVector>::Get())*P->ContainerPtrToValuePtr<FVector>(O)=V;}
UObject* Obj(UObject* O,FName N){auto* P=CastField<FObjectPropertyBase>(Prop(O,N));return P?P->GetObjectPropertyValue_InContainer(O):nullptr;}
FArrayProperty* ArrayProp(UObject* O,FName N){return CastField<FArrayProperty>(Prop(O,N));}
UObject* At(UObject* O,FName N,int32 I){auto* P=ArrayProp(O,N);if(!P)return nullptr;FScriptArrayHelper A(P,P->ContainerPtrToValuePtr<void>(O));auto* OP=CastField<FObjectPropertyBase>(P->Inner);return OP&&A.IsValidIndex(I)?OP->GetObjectPropertyValue(A.GetRawPtr(I)):nullptr;}
int32 Length(UObject* O,FName N){auto* P=ArrayProp(O,N);return P?FScriptArrayHelper(P,P->ContainerPtrToValuePtr<void>(O)).Num():0;}
void Invoke(UObject* O,FName N){if(auto* F=O->FindFunction(N)){FStructOnScope Args(F);O->ProcessEvent(F,Args.GetStructMemory());}}
bool Receiving(UObject* O,const FVector& Position)
{
    auto* F=O->FindFunction(TEXT("HasReceivingRegion"));if(!F)return false;
    FStructOnScope Args(F);auto* P=FindFProperty<FStructProperty>(F,TEXT("PositionWS"));auto* R=FindFProperty<FBoolProperty>(F,TEXT("Inside"));
    if(!P||!R)return false;*P->ContainerPtrToValuePtr<FVector>(Args.GetStructMemory())=Position;O->ProcessEvent(F,Args.GetStructMemory());return R->GetPropertyValue_InContainer(Args.GetStructMemory());
}
URippleBatchComponent* Backend(UObject* Manager)
{
    auto* A=Cast<AActor>(Manager);if(!IsValid(A)||!A->GetWorld()||!A->GetWorld()->IsGameWorld())return nullptr;
    if(auto* C=A->FindComponentByClass<URippleBatchComponent>())return C;
    auto* C=NewObject<URippleBatchComponent>(A,NAME_None,RF_Transient);A->AddInstanceComponent(C);C->RegisterComponent();return C;
}
}

URippleBatchComponent::URippleBatchComponent()
{
    PrimaryComponentTick.bCanEverTick=true;PrimaryComponentTick.bStartWithTickEnabled=true;PrimaryComponentTick.TickGroup=TG_PrePhysics;
}
void URippleBatchComponent::EnsurePool()
{
    auto* M=GetOwner();auto* P=ArrayProp(M,TEXT("ActiveRippleEvents"));if(!P)return;
    FScriptArrayHelper A(P,P->ContainerPtrToValuePtr<void>(M));auto* OP=CastField<FObjectPropertyBase>(P->Inner);if(!OP)return;
    if(bInitialized&&KnownPoolSize!=A.Num())bInitialized=false;
    int32 Desired=FMath::Max(0,int32(Num(M,TEXT("MaxActiveRipples"))));
    if(!bInitialized)
    {
        FreeSlots.Reset();Live.Reset();KnownPoolSize=A.Num();
        for(int32 I=A.Num()-1;I>=0;--I)
        {
            UObject* E=OP->GetObjectPropertyValue(A.GetRawPtr(I));
            if(E&&Flag(E,TEXT("Active")))Live.Add({Vec(E,TEXT("PositionWS")),Vec(E,TEXT("NormalWS")),Num(E,TEXT("StartSeconds")),Num(E,TEXT("LifetimeSeconds")),Num(E,TEXT("AmplitudeCm")),I});
            else FreeSlots.Add(I);
        }
        bInitialized=true;
    }
    if(A.Num()<Desired)
    {
        UClass* EventClass=OP->PropertyClass;const int32 Old=A.Num();A.AddValues(Desired-Old);
        for(int32 I=Desired-1;I>=Old;--I){OP->SetObjectPropertyValue(A.GetRawPtr(I),NewObject<UObject>(M,EventClass));FreeSlots.Add(I);}
        KnownPoolSize=Desired;Live.Reserve(Desired);FreeSlots.Reserve(Desired);
    }
}
void URippleBatchComponent::Sync()
{
    TRACE_CPUPROFILER_EVENT_SCOPE(RippleBatch_Sync);EnsurePool();if(LastSyncFrame==GFrameCounter)return;LastSyncFrame=GFrameCounter;
    auto* M=GetOwner();const double Now=GetWorld()->GetTimeSeconds();
    // Independent short-lived ground impacts never consume the water ripple pool.
    if(!Flag(M,TEXT("WetImpactEnabled")))WetLive.Reset();
    WetLive.RemoveAllSwap([Now](const FWetImpactLive& E){return Now>=E.Start+E.Lifetime;},EAllowShrinking::No);
    const double CurrentLifetime=Num(M,TEXT("RippleLifetime")),CurrentAmplitude=Num(M,TEXT("RippleAmplitude"));
    SetNum(M,TEXT("DrawNowSeconds"),Now);
    for(int32 I=Live.Num()-1;I>=0;--I)
    {
        auto& E=Live[I];UObject* Mirror=At(M,TEXT("ActiveRippleEvents"),E.Slot);
        if(E.Lifetime!=CurrentLifetime){E.Lifetime=CurrentLifetime;SetNum(Mirror,TEXT("LifetimeSeconds"),CurrentLifetime);}
        if(E.Amplitude!=CurrentAmplitude){E.Amplitude=CurrentAmplitude;SetNum(Mirror,TEXT("AmplitudeCm"),CurrentAmplitude);}
        if(Now>=E.Start+E.Lifetime||!IsValid(Mirror)||!Flag(Mirror,TEXT("Active")))
        {
            if(Mirror)SetFlag(Mirror,TEXT("Active"),false);FreeSlots.Add(E.Slot);Live.RemoveAtSwap(I,1,EAllowShrinking::No);
        }
    }
    SetNum(M,TEXT("ActiveCount"),Live.Num());SetNum(M,TEXT("LastRipplePoolSyncSeconds"),Now);
}
bool URippleBatchComponent::Trigger(const FVector& Position,const FVector& InNormal)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(RippleBatch_AcceptImpact);auto* M=GetOwner();
    if(!Flag(M,TEXT("Ready"))||!Flag(M,TEXT("RippleEnabled"))||Position.ContainsNaN()||InNormal.ContainsNaN())return false;
    if(!Receiving(M,Position))return false;Sync();
    const int32 Limit=FMath::Max(0,int32(Num(M,TEXT("MaxActiveRipples"))));
    if(Live.Num()>=Limit){SetNum(M,TEXT("DroppedFull"),Num(M,TEXT("DroppedFull"))+1);return false;}
    if(FreeSlots.IsEmpty())return false;
    const double Life=Num(M,TEXT("RippleLifetime")),Duration=Num(M,TEXT("SplashDurationSeconds"));
    if(!FMath::IsFinite(Life)||Life<=0||!FMath::IsFinite(Duration)||Duration<=0)return false;
    FVector Normal=InNormal.GetSafeNormal();if(Normal.IsNearlyZero())Normal=FVector::UpVector;
    const int32 Slot=FreeSlots.Pop(EAllowShrinking::No);const double Now=GetWorld()->GetTimeSeconds();
    FRippleBatchLive E{Position,Normal,Now,Life,Num(M,TEXT("RippleAmplitude")),Slot};Live.Add(E);
    auto* Mirror=At(M,TEXT("ActiveRippleEvents"),Slot);SetFlag(Mirror,TEXT("Active"),true);SetVec(Mirror,TEXT("PositionWS"),Position);SetVec(Mirror,TEXT("NormalWS"),Normal);
    SetNum(Mirror,TEXT("StartSeconds"),Now);SetNum(Mirror,TEXT("LifetimeSeconds"),Life);SetNum(Mirror,TEXT("AmplitudeCm"),E.Amplitude);
    const int32 Accepted=int32(Num(M,TEXT("AcceptedCount")))+1;SetNum(Mirror,TEXT("EventID"),Accepted);SetNum(M,TEXT("AcceptedCount"),Accepted);SetNum(M,TEXT("ActiveCount"),Live.Num());SetNum(M,TEXT("AcceptNowSeconds"),Now);
    const FQuat Rotation=FRotationMatrix::MakeFromZ(Normal).ToQuat();
    const int32 ParticleCount=FMath::Max(0,Prop(M,TEXT("SplashParticlesPerImpact"))?int32(Num(M,TEXT("SplashParticlesPerImpact"))):4);
    for(int32 I=0;I<ParticleCount;++I){PendingPositions.Add(Position+Normal*.5);PendingRotations.Add(Rotation);PendingLifetimes.Add(Duration);PendingStarts.Add(Now);PendingRoles.Add(I==0?0:1);}
    Invoke(M,TEXT("StartUpdates"));return true;
}
bool URippleBatchComponent::TriggerWetImpact(const FVector& Position,const FVector& InNormal)
{
    auto* M=GetOwner();
    if(!Flag(M,TEXT("Ready"))||!Flag(M,TEXT("WetImpactEnabled"))||Position.ContainsNaN()||InNormal.ContainsNaN())return false;
    if(InNormal.GetSafeNormal().Z<=.60||!Receiving(M,Position))return false;
    Sync();
    const int32 Limit=FMath::Max(0,int32(Num(M,TEXT("MaxActiveWetImpacts"))));
    if(WetLive.Num()>=Limit)return false;
    const float Life=Num(M,TEXT("WetImpactLifetime")),Strength=Num(M,TEXT("WetImpactStrength")),Radius=Num(M,TEXT("WetImpactRadiusCm"));
    if(!FMath::IsFinite(Life)||Life<=0||!FMath::IsFinite(Strength)||Strength<=0||!FMath::IsFinite(Radius)||Radius<=0)return false;
    WetLive.Add({Position,GetWorld()->GetTimeSeconds(),Life,Strength,Radius});
    Invoke(M,TEXT("StartUpdates"));return true;
}
void URippleBatchComponent::FlushSplashes()
{
    TRACE_CPUPROFILER_EVENT_SCOPE(RippleBatch_SubmitSplashes);
    if(bMeasureWithoutSplashes)
    {
        if(Splash)Splash->DeactivateImmediate();
        PendingPositions.Reset();PendingRotations.Reset();PendingLifetimes.Reset();PendingStarts.Reset();PendingRoles.Reset();return;
    }
    auto* Template=Cast<UNiagaraSystem>(Obj(GetOwner(),TEXT("SplashTemplate")));
    if(!Template){PendingPositions.Reset();PendingRotations.Reset();PendingLifetimes.Reset();PendingStarts.Reset();PendingRoles.Reset();return;}
    if(!Splash||SourceSplash!=Template)
    {
        if(Splash)Splash->DestroyComponent();
        Splash=NewObject<UNiagaraComponent>(GetOwner(),NAME_None,RF_Transient);SourceSplash=Template;
        Splash->SetAutoActivate(false);Splash->SetAutoDestroy(false);Splash->SetForceSolo(true);Splash->SetAsset(Template);Splash->SetWorldLocation(FVector::ZeroVector);Splash->RegisterComponent();
        Splash->AddTickPrerequisiteComponent(this);Splash->SetVariableInt(TEXT("User.BatchSpawnCount"),0);Splash->Activate(true);
    }
    if(!PendingPositions.IsEmpty())
    {
        check(PendingPositions.Num()==PendingRotations.Num()&&PendingPositions.Num()==PendingLifetimes.Num()&&PendingPositions.Num()==PendingStarts.Num()&&PendingPositions.Num()==PendingRoles.Num());
        SplashBatchSequence=SplashBatchSequence==MAX_int32?1:SplashBatchSequence+1;
        UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayPosition(Splash,TEXT("User.BatchPositions"),PendingPositions);
        UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayQuat(Splash,TEXT("User.BatchRotations"),PendingRotations);
        UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayFloat(Splash,TEXT("User.BatchDurations"),PendingLifetimes);
        UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayFloat(Splash,TEXT("User.BatchStarts"),PendingStarts);
        UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayInt32(Splash,TEXT("User.BatchRoles"),PendingRoles);
        Splash->SetVariableFloat(TEXT("User.CrownDiameterCm"),FMath::Max(.01,Num(GetOwner(),TEXT("CrownDiameterCm"))));
        Splash->SetVariableFloat(TEXT("User.CrownHeightCm"),FMath::Max(.01,Num(GetOwner(),TEXT("CrownHeightCm"))));
        Splash->SetVariableInt(TEXT("User.BatchSequence"),SplashBatchSequence);
        Splash->SetVariableInt(TEXT("User.BatchSpawnCount"),PendingPositions.Num());
        if(!Splash->IsActive())Splash->Activate(true);
    }
    else Splash->SetVariableInt(TEXT("User.BatchSpawnCount"),0);
    CSV_CUSTOM_STAT(RippleBatch,SplashSubmitted,PendingPositions.Num(),ECsvCustomStatOp::Set);
    PendingPositions.Reset();PendingRotations.Reset();PendingLifetimes.Reset();PendingStarts.Reset();PendingRoles.Reset();
}
void URippleBatchComponent::Draw(UObject* Region)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(RippleBatch_BuildDraw);if(!IsValid(Region))return;Sync();
    auto* Target=Cast<UTextureRenderTarget2D>(Obj(Region,TEXT("RenderTarget")));if(!Target)return;
    auto* M=GetOwner();const FVector Center=Vec(Region,TEXT("Center")),Size=Vec(Region,TEXT("Size"));
    if(Size.X<=0||Size.Y<=0)return;
    const float Radius=Num(M,TEXT("MaxRadiusCm"));
    FConvexVolume Frustum;bool HasFrustum=false;
    if(bFrustumCull)if(auto* PC=UGameplayStatics::GetPlayerController(this,0))if(auto* LP=PC->GetLocalPlayer())if(LP->ViewportClient&&LP->ViewportClient->Viewport)
    {FSceneViewProjectionData View;if(LP->GetProjectionData(LP->ViewportClient->Viewport,View)){GetViewFrustumBounds(Frustum,View.ComputeViewProjectionMatrix(),true);HasFrustum=true;}}
    TArray<FRippleBatchGPUEvent> Data;Data.Reserve(Live.Num());LastCulled=0;
    if(bMeasureWithoutRipples)
    {
        FRippleBatchShape EmptyShape{FVector4f(0,0,0,0),FVector4f(0,0,0,0),FVector4f(0,0,0,0),FVector4f(0,0,0,0),0};RenderRippleBatch(Target,EmptyShape,MoveTemp(Data));return;
    }
    for(const auto& E:Live)
    {
        if(FMath::Abs(E.Position.X-Center.X)>Size.X*.5+Radius||FMath::Abs(E.Position.Y-Center.Y)>Size.Y*.5+Radius||E.Position.Z<Num(Region,TEXT("MinReceiverZ"))||E.Position.Z>Num(Region,TEXT("MaxReceiverZ")))continue;
        // Culling affects drawing only. The event and its clock remain alive.
        if(HasFrustum&&!Frustum.IntersectSphere(E.Position,FMath::Sqrt(2.f)*Radius+2.f)){++LastCulled;continue;}
        const FVector2D Low(Center.X-Size.X*.5,Center.Y-Size.Y*.5);
        const float X0=FMath::Clamp((E.Position.X-Radius-Low.X)/Size.X,0.,1.),Y0=FMath::Clamp((E.Position.Y-Radius-Low.Y)/Size.Y,0.,1.);
        const float X1=FMath::Clamp((E.Position.X+Radius-Low.X)/Size.X,0.,1.),Y1=FMath::Clamp((E.Position.Y+Radius-Low.Y)/Size.Y,0.,1.);
        Data.Add({FVector4f(E.Position.X,E.Position.Y,E.Position.Z,E.Start),FVector4f(E.Lifetime,E.Amplitude,0,0),FVector4f(X0,Y0,X1,Y1)});
    }
    for(const auto& E:WetLive)
    {
        const float R=E.Radius;
        if(FMath::Abs(E.Position.X-Center.X)>Size.X*.5+R||FMath::Abs(E.Position.Y-Center.Y)>Size.Y*.5+R||E.Position.Z<Num(Region,TEXT("MinReceiverZ"))||E.Position.Z>Num(Region,TEXT("MaxReceiverZ")))continue;
        if(HasFrustum&&!Frustum.IntersectSphere(E.Position,FMath::Sqrt(2.f)*R+2.f)){++LastCulled;continue;}
        const FVector2D Low(Center.X-Size.X*.5,Center.Y-Size.Y*.5);
        const float X0=FMath::Clamp((E.Position.X-R-Low.X)/Size.X,0.,1.),Y0=FMath::Clamp((E.Position.Y-R-Low.Y)/Size.Y,0.,1.);
        const float X1=FMath::Clamp((E.Position.X+R-Low.X)/Size.X,0.,1.),Y1=FMath::Clamp((E.Position.Y+R-Low.Y)/Size.Y,0.,1.);
        // z = footprint radius, w = event kind; RG stays reserved for water.
        Data.Add({FVector4f(E.Position.X,E.Position.Y,E.Position.Z,E.Start),FVector4f(E.Lifetime,E.Strength,R,1),FVector4f(X0,Y0,X1,Y1)});
    }
    LastSubmitted=Data.Num();SetNum(Region,TEXT("DrawCount"),Data.Num());
    FRippleBatchShape Shape{FVector4f(Center.X,Center.Y,Center.Z,0),FVector4f(Size.X,Size.Y,Target->SizeX,Target->SizeY),FVector4f(Num(M,TEXT("SpeedCmPerSec")),Num(M,TEXT("WavelengthCm")),Num(M,TEXT("BandWidthCm")),Radius),FVector4f(Num(M,TEXT("RangeFadeCm")),Num(M,TEXT("CoreRadiusCm")),0,0),float(Num(M,TEXT("DrawNowSeconds")))};
    RenderRippleBatch(Target,Shape,MoveTemp(Data));CSV_CUSTOM_STAT(RippleBatch,VisibleRipples,LastSubmitted,ECsvCustomStatOp::Set);CSV_CUSTOM_STAT(RippleBatch,CulledRipples,LastCulled,ECsvCustomStatOp::Set);
}
void URippleBatchComponent::Clear()
{
    EnsurePool();auto* M=GetOwner();for(const auto& E:Live)SetFlag(At(M,TEXT("ActiveRippleEvents"),E.Slot),TEXT("Active"),false);
    Live.Reset();FreeSlots.Reset();for(int32 I=KnownPoolSize-1;I>=0;--I)FreeSlots.Add(I);SetNum(M,TEXT("ActiveCount"),0);
    WetLive.Reset();
    PendingPositions.Reset();PendingRotations.Reset();PendingLifetimes.Reset();PendingStarts.Reset();PendingRoles.Reset();
    if(Splash){Splash->SetVariableInt(TEXT("User.BatchSpawnCount"),0);Splash->DeactivateImmediate();}
}
void URippleBatchComponent::TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,TickType,Function);Sync();FlushSplashes();CSV_CUSTOM_STAT(RippleBatch,ActiveRipples,Live.Num(),ECsvCustomStatOp::Set);
}
void URippleBatchComponent::EndPlay(const EEndPlayReason::Type Reason){if(Splash)Splash->DestroyComponent();Super::EndPlay(Reason);}
void URippleBatchLibrary::BatchEnsurePool(UObject* M){if(auto* B=Backend(M))B->EnsurePool();}
void URippleBatchLibrary::BatchSync(UObject* M){if(auto* B=Backend(M))B->Sync();}
void URippleBatchLibrary::BatchUpdate(UObject* M)
{
    auto* B=Backend(M);if(!B||!Flag(M,TEXT("Ready")))return;
    Invoke(M,TEXT("FreezeCoverageSnapshot"));SetNum(M,TEXT("DrawNowSeconds"),B->GetWorld()->GetTimeSeconds());SetNum(M,TEXT("UpdateCount"),Num(M,TEXT("UpdateCount"))+1);B->Sync();
    if(B->Live.IsEmpty()&&B->WetLive.IsEmpty())
    {
        Invoke(M,TEXT("ClearAllRegions"));
        if(auto* P=CastField<FStructProperty>(Prop(M,TEXT("UpdateTimer"))))if(P->Struct==FTimerHandle::StaticStruct())B->GetWorld()->GetTimerManager().ClearTimer(*P->ContainerPtrToValuePtr<FTimerHandle>(M));
    }
    else
    {
        for(int32 I=0;I<Length(M,TEXT("Regions"));++I){auto* Region=At(M,TEXT("Regions"),I);if(Flag(Region,TEXT("Enabled")))B->Draw(Region);}
        Invoke(M,TEXT("PublishRippleMPC"));Invoke(M,TEXT("UpdateCoveragePreview"));
    }
}
bool URippleBatchLibrary::BatchTryTriggerImpact(UObject* M,FVector P,FVector N){auto* B=Backend(M);return B&&B->Trigger(P,N);}
bool URippleBatchLibrary::BatchTryWetImpact(UObject* M,FVector P,FVector N){auto* B=Backend(M);return B&&B->TriggerWetImpact(P,N);}
void URippleBatchLibrary::BatchDrawRegion(UObject* M,int32 I,UObject* Override){if(auto* B=Backend(M))B->Draw(Override?Override:At(M,TEXT("Regions"),I));}
void URippleBatchLibrary::BatchClear(UObject* M){if(auto* B=Backend(M)){B->Clear();Invoke(M,TEXT("UpdateRipples"));}}
void URippleBatchLibrary::BatchEnsureRegion(UObject* M,UObject* Region){if(auto* P=ArrayProp(Region,TEXT("WriterMIDs")))FScriptArrayHelper(P,P->ContainerPtrToValuePtr<void>(Region)).EmptyValues();}
FString URippleBatchLibrary::BatchDiagnostics(UObject* M)
{
    if(auto* B=Backend(M))
    {
        int32 Particles=0,Execution=-1;bool Ready=false;
        if(B->Splash)
        {
            if(auto* Asset=B->Splash->GetAsset())Ready=Asset->IsReadyToRun();
            if(auto C=B->Splash->GetSystemInstanceController())if(auto* S=C->GetSystemInstance_Unsafe())
            {Execution=int32(S->GetActualExecutionState());for(auto& E:S->GetEmitters())Particles+=E->GetNumParticles();}
        }
        return FString::Printf(TEXT("{\"active\":%d,\"pool\":%d,\"submitted\":%d,\"culled\":%d,\"pendingSplashParticles\":%d,\"persistentSplashComponents\":%d,\"frustumCulling\":%s,\"splashReady\":%s,\"splashRegistered\":%s,\"splashActive\":%s,\"splashExecutionState\":%d,\"splashParticles\":%d,\"foreground\":%s}"),B->Live.Num(),B->KnownPoolSize,B->LastSubmitted,B->LastCulled,B->PendingPositions.Num(),IsValid(B->Splash)?1:0,B->bFrustumCull?TEXT("true"):TEXT("false"),Ready?TEXT("true"):TEXT("false"),(B->Splash&&B->Splash->IsRegistered())?TEXT("true"):TEXT("false"),(B->Splash&&B->Splash->IsActive())?TEXT("true"):TEXT("false"),Execution,Particles,FPlatformApplicationMisc::IsThisApplicationForeground()?TEXT("true"):TEXT("false"));
    }
    return TEXT("{}");
}
void URippleBatchLibrary::BatchSetFrustumCulling(UObject* M,bool Enabled){if(auto* B=Backend(M))B->bFrustumCull=Enabled;}

namespace
{
UTextureRenderTarget2D* GetPrimaryRegionRT(UObject* M)
{
    if(UObject* Region=At(M,TEXT("Regions"),0))
    {
        return Cast<UTextureRenderTarget2D>(Obj(Region,TEXT("RenderTarget")));
    }
    return nullptr;
}

bool GetAutoBoxBounds(UObject* M,FVector& OutOrigin,FVector& OutExtent)
{
    UBoxComponent* Box=Cast<UBoxComponent>(Obj(M,TEXT("KnownWaterBounds")));
    if(!Box)
    {
        if(AActor* A=Cast<AActor>(M))Box=A->FindComponentByClass<UBoxComponent>();
    }
    if(!IsValid(Box))return false;
    OutOrigin=Box->GetComponentLocation();
    OutExtent=Box->GetScaledBoxExtent();
    return true;
}

bool BoundsOverlapAutoBox(const UMeshComponent* Mesh,const FVector& BoxOrigin,const FVector& BoxExtent)
{
    const FBoxSphereBounds& B=Mesh->Bounds;
    return FMath::Abs(B.Origin.X-BoxOrigin.X)<=B.BoxExtent.X+BoxExtent.X
        && FMath::Abs(B.Origin.Y-BoxOrigin.Y)<=B.BoxExtent.Y+BoxExtent.Y
        && FMath::Abs(B.Origin.Z-BoxOrigin.Z)<=B.BoxExtent.Z+BoxExtent.Z;
}

void CollectAllowedBases(UObject* M,TSet<UMaterial*>& OutBases)
{
    if(UMaterial* ParentMat=Cast<UMaterial>(Obj(M,TEXT("ReceiverParentMaterial"))))
    {
        OutBases.Add(ParentMat);
    }
    if(FArrayProperty* P=ArrayProp(M,TEXT("CompatibleMaterialBases")))
    {
        if(FObjectPropertyBase* OP=CastField<FObjectPropertyBase>(P->Inner))
        {
            FScriptArrayHelper A(P,P->ContainerPtrToValuePtr<void>(M));
            for(int32 I=0;I<A.Num();++I)
            {
                if(UMaterial* Base=Cast<UMaterial>(OP->GetObjectPropertyValue(A.GetRawPtr(I))))
                {
                    OutBases.Add(Base);
                }
            }
        }
    }
}
}

bool URippleBatchLibrary::BatchRegisterSurface(UObject* M,UMeshComponent* Mesh,int32 SlotIndex,UMaterialInstanceDynamic* ExistingMID)
{
    if(!IsValid(M)||!IsValid(Mesh)||!IsValid(ExistingMID))return false;
    if(SlotIndex<0||SlotIndex>=Mesh->GetNumMaterials())return false;
    if(Mesh->GetMaterial(SlotIndex)!=ExistingMID)return false;

    FArrayProperty* MeshesProp=ArrayProp(M,TEXT("ReceiverMeshes"));
    FArrayProperty* SlotsProp=ArrayProp(M,TEXT("ReceiverSlots"));
    FArrayProperty* MidsProp=ArrayProp(M,TEXT("SurfaceMIDs"));
    if(!MeshesProp||!SlotsProp||!MidsProp)return false;

    FObjectPropertyBase* MeshElem=CastField<FObjectPropertyBase>(MeshesProp->Inner);
    FNumericProperty* SlotElem=CastField<FNumericProperty>(SlotsProp->Inner);
    FObjectPropertyBase* MidElem=CastField<FObjectPropertyBase>(MidsProp->Inner);
    if(!MeshElem||!SlotElem||!MidElem)return false;

    FScriptArrayHelper MeshesArr(MeshesProp,MeshesProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper SlotsArr(SlotsProp,SlotsProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper MidsArr(MidsProp,MidsProp->ContainerPtrToValuePtr<void>(M));

    const int32 Count=FMath::Min3(MeshesArr.Num(),SlotsArr.Num(),MidsArr.Num());
    int32 FoundIdx=INDEX_NONE;
    for(int32 I=0;I<Count;++I)
    {
        if(MeshElem->GetObjectPropertyValue(MeshesArr.GetRawPtr(I))==Mesh
           && int32(SlotElem->GetSignedIntPropertyValue(SlotsArr.GetRawPtr(I)))==SlotIndex)
        {
            FoundIdx=I;
            break;
        }
    }

    if(FoundIdx!=INDEX_NONE)
    {
        MidElem->SetObjectPropertyValue(MidsArr.GetRawPtr(FoundIdx),ExistingMID);
    }
    else
    {
        const int32 NewMeshIdx=MeshesArr.AddValue();
        const int32 NewSlotIdx=SlotsArr.AddValue();
        const int32 NewMidIdx=MidsArr.AddValue();
        MeshElem->SetObjectPropertyValue(MeshesArr.GetRawPtr(NewMeshIdx),Mesh);
        SlotElem->SetIntPropertyValue(SlotsArr.GetRawPtr(NewSlotIdx),int64(SlotIndex));
        MidElem->SetObjectPropertyValue(MidsArr.GetRawPtr(NewMidIdx),ExistingMID);
    }

    if(Flag(M,TEXT("Ready")))
    {
        if(UTextureRenderTarget2D* RT=GetPrimaryRegionRT(M))
        {
            ExistingMID->SetTextureParameterValue(TEXT("RippleAtlas"),RT);
        }
    }
    return true;
}

void URippleBatchLibrary::BatchScanAutoReceivers(UObject* M)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(RippleBatch_ScanAutoReceivers);
    AActor* ManagerActor=Cast<AActor>(M);
    if(!IsValid(ManagerActor)||!ManagerActor->GetWorld())return;

    FArrayProperty* ActorsProp=ArrayProp(M,TEXT("ReceiverActors"));
    FArrayProperty* MeshesProp=ArrayProp(M,TEXT("ReceiverMeshes"));
    FArrayProperty* SlotsProp=ArrayProp(M,TEXT("ReceiverSlots"));
    FArrayProperty* MidsProp=ArrayProp(M,TEXT("SurfaceMIDs"));
    if(!ActorsProp||!MeshesProp||!SlotsProp||!MidsProp)return;

    FObjectPropertyBase* ActorElem=CastField<FObjectPropertyBase>(ActorsProp->Inner);
    FObjectPropertyBase* MeshElem=CastField<FObjectPropertyBase>(MeshesProp->Inner);
    FNumericProperty* SlotElem=CastField<FNumericProperty>(SlotsProp->Inner);
    FObjectPropertyBase* MidElem=CastField<FObjectPropertyBase>(MidsProp->Inner);
    if(!ActorElem||!MeshElem||!SlotElem||!MidElem)return;

    TSet<UMaterial*> AllowedBases;
    CollectAllowedBases(M,AllowedBases);
    if(AllowedBases.IsEmpty())return;

    FVector BoxOrigin=FVector::ZeroVector,BoxExtent=FVector::ZeroVector;
    const bool bHasBox=GetAutoBoxBounds(M,BoxOrigin,BoxExtent);
    const bool bReady=Flag(M,TEXT("Ready"));
    UTextureRenderTarget2D* RegionRT=bReady?GetPrimaryRegionRT(M):nullptr;

    FScriptArrayHelper ActorsArr(ActorsProp,ActorsProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper MeshesArr(MeshesProp,MeshesProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper SlotsArr(SlotsProp,SlotsProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper MidsArr(MidsProp,MidsProp->ContainerPtrToValuePtr<void>(M));

    ActorsArr.EmptyValues();

    const int32 ExistingCount=FMath::Min3(MeshesArr.Num(),SlotsArr.Num(),MidsArr.Num());
    TMap<TPair<UMeshComponent*,int32>,int32> ExistingMap;
    ExistingMap.Reserve(ExistingCount+256);
    for(int32 I=0;I<ExistingCount;++I)
    {
        if(UMeshComponent* ExistingMesh=Cast<UMeshComponent>(MeshElem->GetObjectPropertyValue(MeshesArr.GetRawPtr(I))))
        {
            const int32 ExistingSlot=int32(SlotElem->GetSignedIntPropertyValue(SlotsArr.GetRawPtr(I)));
            ExistingMap.Add(TPair<UMeshComponent*,int32>(ExistingMesh,ExistingSlot),I);
        }
    }

    TSet<AActor*> SeenActors;
    for(TActorIterator<AActor> It(ManagerActor->GetWorld());It;++It)
    {
        AActor* Actor=*It;
        if(!IsValid(Actor)||Actor==ManagerActor||Actor->IsHidden())continue;

        TInlineComponentArray<UMeshComponent*> MeshComps;
        Actor->GetComponents(MeshComps);
        bool bActorAccepted=false;

        for(UMeshComponent* Mesh:MeshComps)
        {
            if(!IsValid(Mesh)||!Mesh->IsRegistered()||!Mesh->IsVisible())continue;
            if(bHasBox&&!BoundsOverlapAutoBox(Mesh,BoxOrigin,BoxExtent))continue;

            const int32 NumMats=Mesh->GetNumMaterials();
            for(int32 Slot=0;Slot<NumMats;++Slot)
            {
                UMaterialInterface* Mat=Mesh->GetMaterial(Slot);
                UMaterial* Base=Mat?Mat->GetMaterial():nullptr;
                if(!Base||!AllowedBases.Contains(Base))continue;

                UMaterialInstanceDynamic* MID=Cast<UMaterialInstanceDynamic>(Mat);
                if(!MID)
                {
                    MID=Mesh->CreateDynamicMaterialInstance(Slot);
                }
                if(!IsValid(MID))continue;

                const TPair<UMeshComponent*,int32> Key(Mesh,Slot);
                if(int32* FoundIdx=ExistingMap.Find(Key))
                {
                    MidElem->SetObjectPropertyValue(MidsArr.GetRawPtr(*FoundIdx),MID);
                }
                else
                {
                    const int32 NewIdx=MeshesArr.AddValue();
                    SlotsArr.AddValue();
                    MidsArr.AddValue();
                    MeshElem->SetObjectPropertyValue(MeshesArr.GetRawPtr(NewIdx),Mesh);
                    SlotElem->SetIntPropertyValue(SlotsArr.GetRawPtr(NewIdx),int64(Slot));
                    MidElem->SetObjectPropertyValue(MidsArr.GetRawPtr(NewIdx),MID);
                    ExistingMap.Add(Key,NewIdx);
                }

                if(RegionRT)
                {
                    MID->SetTextureParameterValue(TEXT("RippleAtlas"),RegionRT);
                }
                bActorAccepted=true;
            }
        }

        if(bActorAccepted&&!SeenActors.Contains(Actor))
        {
            SeenActors.Add(Actor);
            const int32 Idx=ActorsArr.AddValue();
            ActorElem->SetObjectPropertyValue(ActorsArr.GetRawPtr(Idx),Actor);
        }
    }

    SetNum(M,TEXT("AutoReceiverScanCount"),Num(M,TEXT("AutoReceiverScanCount"))+1);
}

void URippleBatchLibrary::BatchRefreshReceiverBindings(UObject* M)
{
    if(!IsValid(M))return;
    FArrayProperty* MeshesProp=ArrayProp(M,TEXT("ReceiverMeshes"));
    FArrayProperty* SlotsProp=ArrayProp(M,TEXT("ReceiverSlots"));
    FArrayProperty* MidsProp=ArrayProp(M,TEXT("SurfaceMIDs"));
    if(!MeshesProp||!SlotsProp||!MidsProp)return;

    FObjectPropertyBase* MeshElem=CastField<FObjectPropertyBase>(MeshesProp->Inner);
    FNumericProperty* SlotElem=CastField<FNumericProperty>(SlotsProp->Inner);
    FObjectPropertyBase* MidElem=CastField<FObjectPropertyBase>(MidsProp->Inner);
    if(!MeshElem||!SlotElem||!MidElem)return;

    FScriptArrayHelper MeshesArr(MeshesProp,MeshesProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper SlotsArr(SlotsProp,SlotsProp->ContainerPtrToValuePtr<void>(M));
    FScriptArrayHelper MidsArr(MidsProp,MidsProp->ContainerPtrToValuePtr<void>(M));

    FVector BoxOrigin=FVector::ZeroVector,BoxExtent=FVector::ZeroVector;
    const bool bHasBox=GetAutoBoxBounds(M,BoxOrigin,BoxExtent);
    const bool bReady=Flag(M,TEXT("Ready"));
    UTextureRenderTarget2D* RegionRT=bReady?GetPrimaryRegionRT(M):nullptr;

    const int32 Count=FMath::Min3(MeshesArr.Num(),SlotsArr.Num(),MidsArr.Num());
    for(int32 I=Count-1;I>=0;--I)
    {
        UMeshComponent* Mesh=Cast<UMeshComponent>(MeshElem->GetObjectPropertyValue(MeshesArr.GetRawPtr(I)));
        const int32 Slot=int32(SlotElem->GetSignedIntPropertyValue(SlotsArr.GetRawPtr(I)));
        UMaterialInstanceDynamic* MID=Cast<UMaterialInstanceDynamic>(MidElem->GetObjectPropertyValue(MidsArr.GetRawPtr(I)));

        const bool bValid=IsValid(Mesh)&&Mesh->IsRegistered()&&Slot>=0&&Slot<Mesh->GetNumMaterials()
            &&(!bHasBox||BoundsOverlapAutoBox(Mesh,BoxOrigin,BoxExtent));
        if(!bValid)
        {
            MeshesArr.RemoveValues(I,1);
            SlotsArr.RemoveValues(I,1);
            MidsArr.RemoveValues(I,1);
            continue;
        }
        if(Mesh->GetMaterial(Slot)!=MID)
        {
            if(UMaterialInstanceDynamic* CurMID=Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Slot)))
            {
                MID=CurMID;
                MidElem->SetObjectPropertyValue(MidsArr.GetRawPtr(I),MID);
            }
        }
        if(IsValid(MID)&&RegionRT)
        {
            MID->SetTextureParameterValue(TEXT("RippleAtlas"),RegionRT);
        }
    }
}

URippleBenchmarkComponent::URippleBenchmarkComponent(){PrimaryComponentTick.bCanEverTick=true;PrimaryComponentTick.bStartWithTickEnabled=true;PrimaryComponentTick.TickGroup=TG_PostUpdateWork;}
void URippleBenchmarkComponent::TickComponent(float Delta,ELevelTick Type,FActorComponentTickFunction* F)
{
    Super::TickComponent(Delta,Type,F);if(Finished)return;
    const double Real=FPlatformTime::Seconds();if(!BeginReal){BeginReal=Real;LastReal=Real;}
    auto* M=GetOwner();const double Now=GetWorld()->GetTimeSeconds();
    Invoke(M,TEXT("SyncActiveRippleEvents"));
    int32 Actual=0;
    for(int32 I=0;I<Length(M,TEXT("ActiveRippleEvents"));++I){auto* E=At(M,TEXT("ActiveRippleEvents"),I);if(Flag(E,TEXT("Active"))&&Now<Num(E,TEXT("StartSeconds"))+Num(E,TEXT("LifetimeSeconds")))++Actual;}
    auto* Region=At(M,TEXT("Regions"),0);
    if(Region&&Actual<TargetCount)
    {
        const FVector Center=Vec(Region,TEXT("Center")),Size=Vec(Region,TEXT("Size"));auto* Trigger=M->FindFunction(TEXT("TryTriggerImpact"));
        const int32 Deficit=TargetCount-Actual;
        for(int32 I=0;Trigger&&I<Deficit;++I)
        {
            FStructOnScope Args(Trigger);const FVector Position=Center+FVector(FMath::FRandRange(-.4,.4)*Size.X,FMath::FRandRange(-.4,.4)*Size.Y,0);
            if(auto* P=FindFProperty<FStructProperty>(Trigger,TEXT("PositionWS")))*P->ContainerPtrToValuePtr<FVector>(Args.GetStructMemory())=Position;
            if(auto* P=FindFProperty<FStructProperty>(Trigger,TEXT("NormalWS")))*P->ContainerPtrToValuePtr<FVector>(Args.GetStructMemory())=FVector::UpVector;
            M->ProcessEvent(Trigger,Args.GetStructMemory());
            if(auto* P=FindFProperty<FBoolProperty>(Trigger,TEXT("Accepted")))if(P->GetPropertyValue_InContainer(Args.GetStructMemory()))++Actual;
        }
    }
    if(Real-BeginReal>=Warmup)
    {
        Rows+=FString::Printf(TEXT("%.6f,%.4f,%.4f,%.4f,%.4f,%d,%d\n"),Real-BeginReal-Warmup,(Real-LastReal)*1000,FPlatformTime::ToMilliseconds(GGameThreadTime),FPlatformTime::ToMilliseconds(GRenderThreadTime),FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()),Actual,FPlatformApplicationMisc::IsThisApplicationForeground()?1:0);++Samples;
    }
    LastReal=Real;if(Real-BeginReal>=Warmup+Duration)Finish();
}
void URippleBenchmarkComponent::Finish()
{
    if(Finished)return;Finished=true;
    SetNum(GetOwner(),TEXT("MaxActiveRipples"),OriginalLimit);
    FString Dir=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("RippleBatchWork"));IFileManager::Get().MakeDirectory(*Dir,true);
    FFileHelper::SaveStringToFile(FString(TEXT("Seconds,FrameMs,GameMs,RenderMs,GpuMs,ActualActive,Foreground\n"))+Rows,*FPaths::Combine(Dir,FPaths::MakeValidFileName(Label)+TEXT(".csv")));
    SetComponentTickEnabled(false);
    UE_LOG(LogTemp,Display,TEXT("RIPPLE_BENCHMARK_DONE %s samples=%d target=%d restoredLimit=%d"),*Label,Samples,TargetCount,OriginalLimit);
}
void URippleBenchmarkComponent::EndPlay(const EEndPlayReason::Type Reason){Finish();Super::EndPlay(Reason);}
void URippleBatchLibrary::StartControlledBenchmark(UObject* M,int32 Count,float Seconds,FString Label)
{
    auto* A=Cast<AActor>(M);if(!A||!A->GetWorld()->IsGameWorld())return;
    if(auto* Existing=A->FindComponentByClass<URippleBenchmarkComponent>()){Existing->Finish();Existing->DestroyComponent();}
    auto* B=NewObject<URippleBenchmarkComponent>(A,NAME_None,RF_Transient);B->TargetCount=FMath::Max(0,Count);B->OriginalLimit=Num(M,TEXT("MaxActiveRipples"));B->Duration=FMath::Max(1.f,Seconds);B->Label=Label;
    SetNum(M,TEXT("MaxActiveRipples"),B->TargetCount);A->AddInstanceComponent(B);B->RegisterComponent();
    if(auto* Viewport=A->GetWorld()->GetGameViewport())if(auto Window=Viewport->GetWindow()){Window->ShowWindow();Window->BringToFront(true);}
}
void URippleBatchLibrary::SetMeasurementStages(UObject* M,bool S,bool R){if(auto* B=Backend(M)){B->bMeasureWithoutSplashes=S;B->bMeasureWithoutRipples=R;}}
UObject* URippleBatchLibrary::CreateVerificationRegion(UObject* M,UObject* Source,UTextureRenderTarget2D* Target,FVector Size)
{
    if(!M||!Source)return nullptr;
    auto* R=NewObject<UObject>(M,Source->GetClass(),NAME_None,RF_Transient,Source);
    SetVec(R,TEXT("Size"),Size);SetFlag(R,TEXT("Enabled"),true);
    if(auto* P=CastField<FObjectPropertyBase>(Prop(R,TEXT("RenderTarget"))))P->SetObjectPropertyValue_InContainer(R,Target);
    return R;
}

void URippleBatchLibrary::InitializeWeatherSkyNative(UObject* WeatherController)
{
    AActor* Actor = Cast<AActor>(WeatherController);
    UWorld* World = Actor ? Actor->GetWorld() : nullptr;
    if (!Actor || !World) return;

    auto SetObjProp = [](UObject* Target, FName PropName, UObject* Value)
    {
        if (auto* P = CastField<FObjectPropertyBase>(Prop(Target, PropName)))
        {
            P->SetObjectPropertyValue_InContainer(Target, Value);
        }
    };

    // 1. Resolve VolumetricCloudComponent in the controller's CURRENT world (fixes PIE cross-world component pointer mismatch)
    UVolumetricCloudComponent* CloudComp = Cast<UVolumetricCloudComponent>(Obj(Actor, TEXT("WeatherCloudComponent")));
    if (!IsValid(CloudComp) || CloudComp->GetWorld() != World)
    {
        CloudComp = nullptr;
        UVolumetricCloudComponent* FirstValid = nullptr;
        for (TActorIterator<AVolumetricCloud> It(World); It; ++It)
        {
            if (AVolumetricCloud* CloudActor = *It)
            {
                if (UVolumetricCloudComponent* Found = CloudActor->FindComponentByClass<UVolumetricCloudComponent>())
                {
                    if (!FirstValid) FirstValid = Found;
                    // Prefer the VolumetricCloud that already has a material assigned over an empty duplicate
                    if (!CloudComp && Found->GetMaterial() != nullptr)
                    {
                        CloudComp = Found;
                    }
                }
            }
        }
        if (!CloudComp) CloudComp = FirstValid;
        // Only persist WeatherCloudComponent on the actor when in a game world or same package (avoids cross-sublevel save error in editor)
        if (World->IsGameWorld() || (CloudComp && CloudComp->GetOutermost() == Actor->GetOutermost()))
        {
            SetObjProp(Actor, TEXT("WeatherCloudComponent"), CloudComp);
        }
        else
        {
            SetObjProp(Actor, TEXT("WeatherCloudComponent"), nullptr);
        }
    }
    else if (!World->IsGameWorld() && CloudComp->GetOutermost() != Actor->GetOutermost())
    {
        SetObjProp(Actor, TEXT("WeatherCloudComponent"), nullptr);
    }

    // 2. Also ensure WeatherFog points to an ExponentialHeightFog in the CURRENT world
    AExponentialHeightFog* FogActor = Cast<AExponentialHeightFog>(Obj(Actor, TEXT("WeatherFog")));
    if (!IsValid(FogActor) || FogActor->GetWorld() != World)
    {
        FogActor = nullptr;
        for (TActorIterator<AExponentialHeightFog> It(World); It; ++It)
        {
            if (IsValid(*It))
            {
                FogActor = *It;
                break;
            }
        }
        if (FogActor && (World->IsGameWorld() || FogActor->GetOutermost() == Actor->GetOutermost()))
        {
            SetObjProp(Actor, TEXT("WeatherFog"), FogActor);
        }
    }

    if (!IsValid(CloudComp)) return;

    // 3. Resolve parent cloud material: prefer WeatherCloudMaterial, then official RWS MI_Weather_VolumetricCloud,
    //    only falling back to CloudComp's existing material if RWS asset is unavailable.
    UMaterialInterface* CloudMat = Cast<UMaterialInterface>(Obj(Actor, TEXT("WeatherCloudMaterial")));
    if (auto* ExistingMidAsParent = Cast<UMaterialInstanceDynamic>(CloudMat))
    {
        CloudMat = ExistingMidAsParent->Parent;
    }
    if (!CloudMat)
    {
        CloudMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/RainyWeather/Materials/Instances/MI_Weather_VolumetricCloud.MI_Weather_VolumetricCloud"));
        if (!CloudMat)
        {
            CloudMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/RainyWeather/Materials/Sky/MI_Weather_VolumetricCloud.MI_Weather_VolumetricCloud"));
        }
        if (CloudMat)
        {
            SetObjProp(Actor, TEXT("WeatherCloudMaterial"), CloudMat);
        }
    }
    if (!CloudMat)
    {
        CloudMat = CloudComp->GetMaterial();
        if (auto* CompMid = Cast<UMaterialInstanceDynamic>(CloudMat))
        {
            CloudMat = CompMid->Parent;
        }
    }
    if (!CloudMat) return;

    // 4. Create or reuse a MID (owned by Actor in game world; TransientPackage in editor to avoid cross-sublevel save errors)
    UObject* MidOuter = World->IsGameWorld() ? static_cast<UObject*>(Actor) : static_cast<UObject*>(GetTransientPackage());
    UMaterialInstanceDynamic* CloudMID = Cast<UMaterialInstanceDynamic>(Obj(Actor, TEXT("WeatherCloudMID")));
    if (!IsValid(CloudMID) || CloudMID->GetOuter() != MidOuter || CloudMID->Parent != CloudMat)
    {
        CloudMID = UMaterialInstanceDynamic::Create(CloudMat, MidOuter);
        SetObjProp(Actor, TEXT("WeatherCloudMID"), CloudMID);
    }
    if (IsValid(CloudMID))
    {
        CloudComp->SetMaterial(CloudMID);
        CloudComp->MarkRenderStateDirty();
    }
}

namespace
{
    struct FWeatherLightBaseline
    {
        float Intensity = 1.0f;
        FLinearColor Color = FLinearColor::White;
    };
    // Keyed by normalized actor path (stripping UEDPIE_X_ prefix) so PIE inherits the true sunny baseline from Editor
    // instead of treating an already-darkened editor light as a new sunny baseline.
    TMap<FString, FWeatherLightBaseline>& GetWeatherLightBaselines()
    {
        static TMap<FString, FWeatherLightBaseline> Map;
        return Map;
    }
    FString NormalizeLightKey(const ULightComponentBase* Comp)
    {
        if (!Comp) return FString();
        FString Path = Comp->GetPathName();
        // Strip PIE prefix like "UEDPIE_0_" so editor & PIE map to the exact same baseline key
        int32 PieIdx = Path.Find(TEXT("UEDPIE_"));
        while (PieIdx != INDEX_NONE)
        {
            int32 UnderIdx = Path.Find(TEXT("_"), ESearchCase::CaseSensitive, ESearchDir::FromStart, PieIdx + 7);
            if (UnderIdx != INDEX_NONE)
            {
                Path.RemoveAt(PieIdx, UnderIdx - PieIdx + 1);
            }
            else
            {
                break;
            }
            PieIdx = Path.Find(TEXT("UEDPIE_"));
        }
        return Path;
    }
}

void URippleBatchLibrary::ApplyWeatherSkyLightingNative(UObject* WeatherController)
{
    AActor* Actor = Cast<AActor>(WeatherController);
    UWorld* World = Actor ? Actor->GetWorld() : nullptr;
    if (!Actor || !World) return;

    const float Progress = FMath::Clamp(static_cast<float>(Num(Actor, TEXT("WeatherProgress"))), 0.0f, 1.0f);
    // Smooth curve so clear sky stays crisp and storm clouds/lighting darken naturally as rain builds
    const float DarkenAlpha = FMath::SmoothStep(0.05f, 0.95f, Progress);

    // 0. Auto-heal VolumetricCloud MID binding in PIE/Game worlds so entering Play directly always shows live dynamic clouds
    UVolumetricCloudComponent* CloudComp = Cast<UVolumetricCloudComponent>(Obj(Actor, TEXT("WeatherCloudComponent")));
    UMaterialInstanceDynamic* CloudMID = Cast<UMaterialInstanceDynamic>(Obj(Actor, TEXT("WeatherCloudMID")));
    const bool bNeedSkyInit =
        !IsValid(CloudComp) || CloudComp->GetWorld() != World ||
        !IsValid(CloudMID) || (World->IsGameWorld() && CloudMID->GetOuter() != Actor) ||
        CloudComp->GetMaterial() != CloudMID;
    if (bNeedSkyInit)
    {
        InitializeWeatherSkyNative(WeatherController);
        CloudMID = Cast<UMaterialInstanceDynamic>(Obj(Actor, TEXT("WeatherCloudMID")));
    }

    // 1. Darken storm cloud albedo & scattering on WeatherCloudMID (prevents overcast clouds from acting like a bright white softbox)
    if (IsValid(CloudMID))
    {
        const FLinearColor SunnyAlbedo(1.0f, 1.0f, 1.0f, 1.0f);
        const FLinearColor StormAlbedo(0.60f, 0.66f, 0.76f, 1.0f);
        CloudMID->SetVectorParameterValue(TEXT("Cloud_AlbedoColor"), FMath::Lerp(SunnyAlbedo, StormAlbedo, DarkenAlpha));
        CloudMID->SetScalarParameterValue(TEXT("MultiScatteringContribution"), FMath::Lerp(0.65f, 0.46f, DarkenAlpha));
        CloudMID->SetScalarParameterValue(TEXT("FillScatterIntensity"), FMath::Lerp(0.50f, 0.30f, DarkenAlpha));
    }

    auto& Baselines = GetWeatherLightBaselines();

    // 2. Modulate SkyLight intensity & subtle cool-grey tint relative to each scene's original sunny baseline
    const FLinearColor RainSkyTint(0.86f, 0.92f, 1.00f, 1.0f);
    const float SkyScale = FMath::Lerp(1.0f, 0.84f, DarkenAlpha);
    const FLinearColor SkyTint = FMath::Lerp(FLinearColor::White, RainSkyTint, DarkenAlpha);

    for (TActorIterator<ASkyLight> It(World); It; ++It)
    {
        if (USkyLightComponent* SLC = (*It) ? (*It)->GetLightComponent() : nullptr)
        {
            const FString Key = NormalizeLightKey(SLC);
            FWeatherLightBaseline& Base = Baselines.FindOrAdd(Key, FWeatherLightBaseline{ SLC->Intensity, FLinearColor(SLC->LightColor) });
            const float TargetIntensity = Base.Intensity * SkyScale;
            const FLinearColor TargetColor = Base.Color * SkyTint;
            if (SLC->Mobility == EComponentMobility::Movable)
            {
                SLC->SetIntensity(TargetIntensity);
                SLC->SetLightColor(TargetColor);
            }
            else
            {
                SLC->Intensity = TargetIntensity;
                SLC->LightColor = TargetColor.ToFColor(true);
                SLC->MarkRenderStateDirty();
            }
        }
    }

    // 3. Softly attenuate primary DirectionalLight under storm clouds while keeping subtle directional form & shadows
    const float SunScale = FMath::Lerp(1.0f, 0.56f, DarkenAlpha);
    const FLinearColor RainSunTint(0.88f, 0.93f, 1.00f, 1.0f);
    const FLinearColor SunTint = FMath::Lerp(FLinearColor::White, RainSunTint, DarkenAlpha);

    for (TActorIterator<ADirectionalLight> It(World); It; ++It)
    {
        if (UDirectionalLightComponent* DLC = (*It) ? Cast<UDirectionalLightComponent>((*It)->GetComponent()) : nullptr)
        {
            const FString Key = NormalizeLightKey(DLC);
            FWeatherLightBaseline& Base = Baselines.FindOrAdd(Key, FWeatherLightBaseline{ DLC->Intensity, FLinearColor(DLC->LightColor) });
            const float TargetIntensity = Base.Intensity * SunScale;
            const FLinearColor TargetColor = Base.Color * SunTint;
            if (DLC->Mobility == EComponentMobility::Movable)
            {
                DLC->SetIntensity(TargetIntensity);
                DLC->SetLightColor(TargetColor);
            }
            else
            {
                DLC->Intensity = TargetIntensity;
                DLC->LightColor = TargetColor.ToFColor(true);
                DLC->MarkRenderStateDirty();
            }
        }
    }
}

FString URippleBatchLibrary::SyncBlueprintDefaultsFromActor(AActor* InstanceActor, bool bApplyChanges)
{
    if (!InstanceActor)
    {
        return TEXT("ERROR: InstanceActor is null");
    }

    UClass* Cls = InstanceActor->GetClass();
    UBlueprintGeneratedClass* BPGC = Cast<UBlueprintGeneratedClass>(Cls);
    UBlueprint* BP = BPGC ? Cast<UBlueprint>(BPGC->ClassGeneratedBy) : nullptr;
    UObject* CDO = Cls ? Cls->GetDefaultObject() : nullptr;
    if (!BP || !CDO)
    {
        return FString::Printf(TEXT("ERROR: %s is not a Blueprint actor"), *InstanceActor->GetName());
    }

    static const TSet<FName> IgnoredActorProps = {
        TEXT("RootComponent"), TEXT("DefaultSceneRoot"), TEXT("ActorLabel"), TEXT("ActorGuid"),
        TEXT("ActorInstanceGuid"), TEXT("ContentBundleGuid"), TEXT("FolderPath"), TEXT("Tags"),
        TEXT("Layers"), TEXT("DataLayers"), TEXT("PrimaryActorTick"), TEXT("Owner"), TEXT("Instigator"),
        TEXT("Children"), TEXT("BlueprintCreatedComponents"), TEXT("InstanceComponents"),
        TEXT("ReplicatedComponents"), TEXT("OwnedComponents"), TEXT("HLODLayer"),
        TEXT("bIsEditorOnlyActor"), TEXT("bHiddenEd"), TEXT("bHiddenEdLayer"), TEXT("bHiddenEdLevel"),
        TEXT("bLockLocation"), TEXT("bActorLabelEditable"), TEXT("bListedInSceneOutliner"),
        TEXT("PuddleLimitSources"), TEXT("CaptureActors")
    };

    static const TSet<FName> IgnoredCompProps = {
        TEXT("RelativeLocation"), TEXT("RelativeRotation"), TEXT("RelativeScale3D"),
        TEXT("AttachParent"), TEXT("AttachSocketName"), TEXT("AttachChildren"),
        TEXT("ComponentToWorld"), TEXT("PrimaryComponentTick"), TEXT("BodyInstance"),
        TEXT("LightingChannels"), TEXT("PostProcessSettings"), TEXT("CustomPrimitiveData"),
        TEXT("DefaultCustomPrimitiveData"), TEXT("BoundsScale"), TEXT("bIsEditorOnly"),
        TEXT("Sprite"), TEXT("DecalMaterial"), TEXT("CaptureStatus"),
        TEXT("EffectiveCoverageWidthCm"), TEXT("OutputResolution"), TEXT("TilesPerAxis"), TEXT("TotalTiles"),
        TEXT("bAbsoluteLocation"), TEXT("bAbsoluteRotation"), TEXT("bAbsoluteScale")
    };

    auto IsSceneSpecificValue = [](FProperty* Prop, const void* ValuePtr) -> bool
    {
        if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
        {
            UObject* Obj = ObjProp->GetObjectPropertyValue(ValuePtr);
            if (!Obj) return false;
            if (Obj->IsA<AActor>() || Obj->IsA<UActorComponent>() || Obj->IsA<UMaterialInstanceDynamic>())
            {
                return true;
            }
            if (Obj->GetTypedOuter<UWorld>() != nullptr)
            {
                return true;
            }
        }
        else if (FArrayProperty* ArrProp = CastField<FArrayProperty>(Prop))
        {
            if (FObjectPropertyBase* InnerObj = CastField<FObjectPropertyBase>(ArrProp->Inner))
            {
                FScriptArrayHelper Helper(ArrProp, ValuePtr);
                for (int32 i = 0; i < Helper.Num(); ++i)
                {
                    UObject* Elem = InnerObj->GetObjectPropertyValue(Helper.GetRawPtr(i));
                    if (Elem && (Elem->IsA<AActor>() || Elem->IsA<UActorComponent>() || Elem->GetTypedOuter<UWorld>() != nullptr))
                    {
                        return true;
                    }
                }
            }
        }
        return false;
    };

    FString Report;
    Report += FString::Printf(TEXT("=== %s (Apply=%s) ===\n"), *BP->GetName(), bApplyChanges ? TEXT("true") : TEXT("false"));

    auto SyncObjectProps = [&](UObject* SrcObj, UObject* DstObj, const FString& Prefix, const TSet<FName>& IgnoredNames, UClass* PropClass, bool bOnlyBlueprintOrEditable)
    {
        for (TFieldIterator<FProperty> It(PropClass, EFieldIteratorFlags::IncludeSuper); It; ++It)
        {
            FProperty* Prop = *It;
            if (!Prop) continue;
            if (IgnoredNames.Contains(Prop->GetFName())) continue;
            if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_DuplicateTransient | CPF_NonPIEDuplicateTransient | CPF_EditConst | CPF_DisableEditOnTemplate | CPF_Deprecated))
            {
                continue;
            }
            if (CastField<FMulticastDelegateProperty>(Prop) || CastField<FDelegateProperty>(Prop))
            {
                continue;
            }
            const bool bIsOwnBPProp = (Prop->GetOwnerStruct() == PropClass);
            if (bOnlyBlueprintOrEditable && !Prop->HasAnyPropertyFlags(CPF_Edit) && !bIsOwnBPProp)
            {
                continue;
            }

            if (Prop->Identical_InContainer(SrcObj, DstObj))
            {
                continue;
            }

            const void* SrcPtr = Prop->ContainerPtrToValuePtr<void>(SrcObj);
            const void* DstPtr = Prop->ContainerPtrToValuePtr<void>(DstObj);
            if (IsSceneSpecificValue(Prop, SrcPtr))
            {
                Report += FString::Printf(TEXT("[SKIP-SCENE-REF] %s.%s\n"), *Prefix, *Prop->GetName());
                continue;
            }

            FString OldText, NewText;
            Prop->ExportTextItem_Direct(OldText, DstPtr, nullptr, DstObj, PPF_None);
            Prop->ExportTextItem_Direct(NewText, SrcPtr, nullptr, SrcObj, PPF_None);
            if (OldText.Len() > 160) OldText = OldText.Left(160) + TEXT("...");
            if (NewText.Len() > 160) NewText = NewText.Left(160) + TEXT("...");

            Report += FString::Printf(TEXT("[%s] %s.%s: %s -> %s\n"),
                bApplyChanges ? TEXT("SYNCED") : TEXT("DIFF"),
                *Prefix, *Prop->GetName(), *OldText, *NewText);

            if (bApplyChanges)
            {
                DstObj->Modify();
                Prop->CopyCompleteValue_InContainer(DstObj, SrcObj);
            }
        }
    };

    if (bApplyChanges)
    {
        BP->Modify();
        CDO->Modify();
    }

    SyncObjectProps(InstanceActor, CDO, BP->GetName(), IgnoredActorProps, Cls, true);

    if (BP->SimpleConstructionScript)
    {
        TArray<UActorComponent*> InstComps;
        InstanceActor->GetComponents(InstComps);
        for (USCS_Node* Node : BP->SimpleConstructionScript->GetAllNodes())
        {
            if (!Node || !Node->ComponentTemplate) continue;
            const FName VarName = Node->GetVariableName();
            UActorComponent* MatchedInstComp = nullptr;
            for (UActorComponent* IC : InstComps)
            {
                if (IC && (IC->GetFName() == VarName || IC->GetName() == VarName.ToString()))
                {
                    MatchedInstComp = IC;
                    break;
                }
            }
            if (!MatchedInstComp || MatchedInstComp->GetClass() != Node->ComponentTemplate->GetClass())
            {
                continue;
            }
            const FString CompPrefix = FString::Printf(TEXT("%s.%s"), *BP->GetName(), *VarName.ToString());
            SyncObjectProps(MatchedInstComp, Node->ComponentTemplate, CompPrefix, IgnoredCompProps, Node->ComponentTemplate->GetClass(), true);
        }
    }

    if (bApplyChanges)
    {
        CDO->MarkPackageDirty();
        BP->MarkPackageDirty();
    }

    return Report;
}





