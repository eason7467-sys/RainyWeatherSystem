using UnrealBuildTool;
public class RainDepthCaptureTools : ModuleRules {
 public RainDepthCaptureTools(ReadOnlyTargetRules Target) : base(Target) {
  PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
  PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine" });
  PrivateDependencyModuleNames.AddRange(new string[] { "RenderCore", "RHI", "Renderer", "Projects" });
 }
}
