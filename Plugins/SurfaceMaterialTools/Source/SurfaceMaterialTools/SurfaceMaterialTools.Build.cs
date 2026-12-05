using UnrealBuildTool;
public class SurfaceMaterialTools : ModuleRules
{
    public SurfaceMaterialTools(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "UnrealEd", "BlueprintGraph", "AssetRegistry", "AssetTools", "ContentBrowser", "Slate", "SlateCore", "ToolMenus", "PropertyEditor", "DeveloperSettings", "Json", "JsonUtilities", "ImageCore", "ImageWrapper", "Projects", "MaterialEditor", "DesktopPlatform" });
    }
}
