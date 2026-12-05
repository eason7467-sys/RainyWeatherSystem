#include "Modules/ModuleManager.h"
#include "RainDepthTilingComponent.h"
#include "TickableEditorObject.h"
#include "UObject/UObjectIterator.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
class FRainDepthEditorTicker : public FTickableEditorObject {
public:
 virtual void Tick(float DeltaTime) override {
  for (TObjectIterator<URainDepthTilingComponent> It; It; ++It) {
   auto* Component=*It;
   if (IsValid(Component) && !Component->IsTemplate() && !Component->HasAnyFlags(RF_BeginDestroyed|RF_FinishDestroyed)
    && Component->GetWorld() && Component->GetWorld()->WorldType==EWorldType::Editor
    && Component->GetOwner() && !Component->GetOwner()->IsTemplate())
    Component->TickComponent(DeltaTime,LEVELTICK_ViewportsOnly,nullptr);
  }
 }
 virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FRainDepthEditorTicker,STATGROUP_Tickables); }
};
class FRainDepthCaptureToolsEditorModule : public IModuleInterface {
 TUniquePtr<FRainDepthEditorTicker> Ticker;
public:
 virtual void StartupModule() override { Ticker=MakeUnique<FRainDepthEditorTicker>(); }
 virtual void ShutdownModule() override { Ticker.Reset(); }
};
IMPLEMENT_MODULE(FRainDepthCaptureToolsEditorModule,RainDepthCaptureToolsEditor)
extern "C" RAINDEPTHCAPTURETOOLSEDITOR_API bool LoadRainDepthCaptureToolsEditorFromFile(const wchar_t* ModuleFile) {
 if (!IsInGameThread()) return false;
 auto& Modules=FModuleManager::Get();
 if (Modules.IsModuleLoaded(TEXT("RainDepthCaptureToolsEditor"))) return true;
 Modules.AddModule(TEXT("RainDepthCaptureToolsEditor"));
 Modules.SetModuleFilename(TEXT("RainDepthCaptureToolsEditor"),FString(ModuleFile));
 return Modules.LoadModule(TEXT("RainDepthCaptureToolsEditor"))!=nullptr;
}

