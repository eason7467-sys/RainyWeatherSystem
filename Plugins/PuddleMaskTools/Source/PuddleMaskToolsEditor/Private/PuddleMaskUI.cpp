#include "Modules/ModuleManager.h"
#include "PuddleUVSession.h"

class FPuddleMaskEditorModule final : public IModuleInterface
{
public:
    void StartupModule() override
    {
        if (!IsRunningCommandlet())
        {
            StartupPuddleUVEditor();
        }
    }

    void ShutdownModule() override
    {
        if (!IsRunningCommandlet())
        {
            ShutdownPuddleUVEditor();
        }
    }
};

IMPLEMENT_MODULE(FPuddleMaskEditorModule, PuddleMaskToolsEditor)
