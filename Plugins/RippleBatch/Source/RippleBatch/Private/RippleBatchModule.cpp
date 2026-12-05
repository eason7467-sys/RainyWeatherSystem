#include "Modules/ModuleManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"
class FRippleBatchModule : public IModuleInterface
{
public:
    virtual void StartupModule() override
    {
        AddShaderSourceDirectoryMapping(TEXT("/Plugin/RippleBatch"),FPaths::Combine(IPluginManager::Get().FindPlugin(TEXT("RippleBatch"))->GetBaseDir(),TEXT("Shaders")));
    }
};
IMPLEMENT_MODULE(FRippleBatchModule,RippleBatch)
