#include "Modules/ModuleManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
class FRainDepthCaptureToolsModule : public IModuleInterface {};
IMPLEMENT_MODULE(FRainDepthCaptureToolsModule, RainDepthCaptureTools)
// One-time editor bootstrap for a new module; called on the game thread.
extern "C" RAINDEPTHCAPTURETOOLS_API bool LoadRainDepthCaptureToolsFromFile(const wchar_t* ModuleFile) {
 if (!IsInGameThread()) return false;
 auto& Modules = FModuleManager::Get();
 if (Modules.IsModuleLoaded(TEXT("RainDepthCaptureTools"))) return true;
 IPluginManager::Get().AddToPluginsList(FPaths::Combine(FPaths::ProjectPluginsDir(), TEXT("RainDepthCaptureTools/RainDepthCaptureTools.uplugin")));
 Modules.AddModule(TEXT("RainDepthCaptureTools"));
 Modules.SetModuleFilename(TEXT("RainDepthCaptureTools"), FString(ModuleFile));
 return Modules.LoadModule(TEXT("RainDepthCaptureTools")) != nullptr;
}

