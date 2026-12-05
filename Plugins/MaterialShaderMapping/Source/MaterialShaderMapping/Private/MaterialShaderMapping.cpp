#include "Modules/ModuleManager.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "ShaderCore.h"

DEFINE_LOG_CATEGORY_STATIC(LogMaterialShaderMapping, Log, All);

class FMaterialShaderMappingModule final : public IModuleInterface
{
public:
    virtual void StartupModule() override
    {
        FString ShaderDirectory = FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::ProjectDir(), TEXT("Shaders")));
        FPaths::NormalizeDirectoryName(ShaderDirectory);
        if (!IFileManager::Get().DirectoryExists(*ShaderDirectory))
        {
            UE_LOG(LogMaterialShaderMapping, Display,
                TEXT("Project Shaders directory not present (%s); skipping /Project mapping."), *ShaderDirectory);
            return;
        }

        const FString VirtualDirectory(TEXT("/Project"));
        if (const FString* Existing = AllShaderSourceDirectoryMappings().Find(VirtualDirectory))
        {
            FString ExistingDirectory = FPaths::ConvertRelativePathToFull(*Existing);
            FPaths::NormalizeDirectoryName(ExistingDirectory);
            if (!FPaths::IsSamePath(ExistingDirectory, ShaderDirectory))
            {
                UE_LOG(LogMaterialShaderMapping, Error,
                    TEXT("/Project is already mapped to %s; expected %s"),
                    **Existing, *ShaderDirectory);
                return;
            }
        }
        else
        {
            AddShaderSourceDirectoryMapping(VirtualDirectory, ShaderDirectory);
        }
        UE_LOG(LogMaterialShaderMapping, Display,
            TEXT("Shader mapping ready: /Project -> %s"), *ShaderDirectory);
    }
};

IMPLEMENT_MODULE(FMaterialShaderMappingModule, MaterialShaderMapping)
