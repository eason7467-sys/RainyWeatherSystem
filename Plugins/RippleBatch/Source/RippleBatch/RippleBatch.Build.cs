using UnrealBuildTool;
public class RippleBatch : ModuleRules
{
    public RippleBatch(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[]{"Core","CoreUObject","Engine","Niagara"});
        PrivateDependencyModuleNames.AddRange(new[]{"Projects","RenderCore","RHI","Renderer","Slate","SlateCore","ApplicationCore"});
    }
}
