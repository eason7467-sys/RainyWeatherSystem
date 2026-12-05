using UnrealBuildTool;
public class PuddleMaskToolsEditor : ModuleRules
{
    public PuddleMaskToolsEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "PuddleMaskTools", "UnrealEd", "LevelEditor",
            "Slate", "SlateCore", "InputCore", "ToolMenus", "EditorFramework", "AssetRegistry",
            "AssetTools", "ContentBrowser", "DesktopPlatform", "ImageWrapper", "ImageCore",
            "MaterialEditor", "RenderCore", "RHI", "Projects", "Json", "JsonUtilities", "PropertyEditor", "MainFrame",
            "MeshDescription", "StaticMeshDescription", "ApplicationCore"
        });
    }
}
