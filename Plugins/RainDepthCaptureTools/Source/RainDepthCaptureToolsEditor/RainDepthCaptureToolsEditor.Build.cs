using UnrealBuildTool;
public class RainDepthCaptureToolsEditor : ModuleRules {
 public RainDepthCaptureToolsEditor(ReadOnlyTargetRules Target) : base(Target) {
  PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
  PrivateDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "UnrealEd", "RenderCore", "RainDepthCaptureTools" });
 }
}

