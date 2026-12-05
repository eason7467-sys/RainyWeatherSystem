#pragma once
#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "SurfaceMaterialSettings.generated.h"

UCLASS()
class SURFACEMATERIALTOOLS_API USurfaceMaterialBlueprintLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString PreflightCurrentLevel();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString ConvertCurrentLevel();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString RestoreLastConversion(const FString& RecordFile = TEXT(""));

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString DeployRainyWeatherToCurrentLevel();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString ConvertAndDeployCurrentLevel();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString PatchRippleManagerForLargeScenes();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString PatchRippleManagerSlopeThreshold(float MinNormalZ = 0.60f);

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString EnsureDepthCapturePowerVariable();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static FString PatchWeatherControllerForRuntimeSky();

    UFUNCTION(BlueprintCallable, Category="SurfaceMaterialTools")
    static void FinishAllAssetAndShaderCompilation();
};

UCLASS(config=EditorPerProjectUserSettings, meta=(DisplayName="RWS 材质批量接入"))
class SURFACEMATERIALTOOLS_API USurfaceMaterialSettings : public UDeveloperSettings
{
    GENERATED_BODY()
public:
    USurfaceMaterialSettings();
    UPROPERTY(config, EditAnywhere, Category="目标母材质") FSoftObjectPath ParentMaterial;
    UPROPERTY(config, EditAnywhere, Category="输出") FString OutputFolder = TEXT("/Game/RainyWeather/Materials/Instances");
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName BaseColor = TEXT("BaseColorTexture");
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName Normal = TEXT("NormalTexture");
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName Roughness = TEXT("RoughnessTexture");
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName Metallic = TEXT("MetallicTexture");
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName AO = TEXT("AOTexture");
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName Height = TEXT("HeightTexture");
    // Empty means separate scalar textures. If set, the destination contract is R=AO,G=roughness,B=metallic.
    UPROPERTY(config, EditAnywhere, Category="贴图参数映射") FName PackedORM;
    UPROPERTY(config, EditAnywhere, Category="自动化", meta=(DisplayName="缺失高度图时自动从法线生成", ToolTip="当可转换材质存在切线空间法线贴图但缺少高度图时，在转换时自动使用无旋场AutoDetect积分生成相对高度图并绑定。"))
    bool bAutoGenerateMissingHeight = true;
    UPROPERTY(config, EditAnywhere, Category="自动化", meta=(DisplayName="自动生成高度图最大尺寸", ClampMin="64", ClampMax="4096", EditCondition="bAutoGenerateMissingHeight", ToolTip="自动从法线生成高度图时的最长边分辨率（默认1024，兼顾全场景批量速度与积水精度）。"))
    int32 AutoHeightMaxDimension = 1024;
    UPROPERTY(config, EditAnywhere, Category="自动化", meta=(DisplayName="未选择时自动扫描当前整个场景", ToolTip="当未在内容浏览器或关卡中选中对象时，预检将自动扫描当前打开关卡中的所有静态网格组件。"))
    bool bScanEntireLevelWhenNoSelection = true;
    virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
};
