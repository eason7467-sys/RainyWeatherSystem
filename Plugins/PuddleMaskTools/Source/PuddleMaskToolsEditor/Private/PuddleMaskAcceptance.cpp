#include "PuddleMaskEditorLibrary.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PlayInEditorDataTypes.h"

bool UPuddleMaskEditorLibrary::CapturePainter(const FString& Filename)
{
    auto Tab=FGlobalTabmanager::Get()->FindExistingLiveTab(FName(TEXT("TA_PuddleMask")));if(!Tab)return false;
    TArray<FColor> Pixels;FIntVector Size;
    if(!FSlateApplication::Get().TakeScreenshot(Tab.ToSharedRef(),Pixels,Size))return false;
    TArray<uint8> PNG;FImageUtils::CompressImageArray(Size.X,Size.Y,Pixels,PNG);return FFileHelper::SaveArrayToFile(PNG,*Filename);
}
void UPuddleMaskEditorLibrary::StartPIECheck(){if(GEditor && !GEditor->PlayWorld){FRequestPlaySessionParams Params;Params.bAllowOnlineSubsystem=false;GEditor->RequestPlaySession(Params);}}
void UPuddleMaskEditorLibrary::StopPIECheck(){if(GEditor && GEditor->PlayWorld)GEditor->RequestEndPlayMap();}
FString UPuddleMaskEditorLibrary::InspectTrace()
{
    auto* World=GEditor->GetEditorWorldContext().World();FString R;FVector Start(0,-1800,2200),End(0,0,-200);FCollisionQueryParams Params(SCENE_QUERY_STAT(PuddleTraceTest),true);FHitResult Hit;
    R+=FString::Printf(TEXT("scene=%d worldHit=%d\n"),World->GetPhysicsScene()!=nullptr,World->LineTraceSingleByChannel(Hit,Start,End,ECC_Visibility,Params));
    for(TActorIterator<AStaticMeshActor> A(World);A;++A)
    {
        auto* C=A->GetStaticMeshComponent();
        R+=FString::Printf(TEXT("%s physics=%d body=%d visible=%d query=%d visibility=%d componentHit=%d\n"),*A->GetActorLabel(),C->IsPhysicsStateCreated(),C->GetBodyInstance()->IsValidBodyInstance(),C->IsVisible(),C->IsQueryCollisionEnabled(),int32(C->GetCollisionResponseToChannel(ECC_Visibility)),C->LineTraceComponent(Hit,Start,End,Params));
    }
    return R;
}
