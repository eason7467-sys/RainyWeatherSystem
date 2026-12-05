using UnrealBuildTool;

public class MaterialShaderMapping : ModuleRules
{
    public MaterialShaderMapping(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new string[] { "Core", "RenderCore" });
    }
}
