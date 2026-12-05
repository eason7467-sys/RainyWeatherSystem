using UnrealBuildTool;
public class NormalHeightTools : ModuleRules
{
    public NormalHeightTools(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "UnrealEd", "AssetRegistry", "ContentBrowser", "Slate", "SlateCore", "ToolMenus", "PropertyEditor", "DeveloperSettings", "Json", "ImageCore", "ImageWrapper", "Projects" });
    }
}
