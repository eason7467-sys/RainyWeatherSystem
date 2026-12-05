#pragma once
#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "NormalHeightSettings.generated.h"

UENUM()
enum class ENormalHeightConvention : uint8
{
    AutoDetect UMETA(DisplayName="自动检测 (无旋场推荐)"),
    TextureSettings UMETA(DisplayName="跟随纹理 FlipGreen"),
    DirectX UMETA(DisplayName="强制 DirectX (+G向下)"),
    OpenGL UMETA(DisplayName="强制 OpenGL (+G向上)")
};

UCLASS(config=EditorPerProjectUserSettings, meta=(DisplayName="RWS 法线生成高度"))
class NORMALHEIGHTTOOLS_API UNormalHeightSettings : public UDeveloperSettings
{
    GENERATED_BODY()
public:
    UPROPERTY(config, EditAnywhere, Category="输入", meta=(ToolTip="像素本身无法可靠区分所有世界/切线空间法线。请确认来源；不支持世界空间、对象空间或包含多个独立UV岛的图集。")) bool bConfirmTangentSpaceInput = false;
    UPROPERTY(config, EditAnywhere, Category="输入", meta=(ToolTip="默认使用无旋场旋度检验自动识别 DirectX/OpenGL 绿通道方向，防止Y轴积反；也可手动强制指定。")) ENormalHeightConvention Convention = ENormalHeightConvention::AutoDetect;
    UPROPERTY(config, EditAnywhere, Category="转换") bool bTileable = true;
    UPROPERTY(config, EditAnywhere, Category="转换", meta=(ClampMin="0",ClampMax="8")) float Strength = 1.0f;
    UPROPERTY(config, EditAnywhere, Category="转换") bool bInvert = false;
    UPROPERTY(config, EditAnywhere, Category="输出", meta=(ClampMin="64",ClampMax="4096",ToolTip="最长边；不放大原图，保持长宽比。")) int32 MaxDimension = 2048;
    UPROPERTY(config, EditAnywhere, Category="输出", meta=(DisplayName="与法线贴图同目录", ToolTip="每张高度图默认保存在源法线的项目内容目录。名称中的nor改为disp。"))
    bool bUseSourceFolder = true;
    UPROPERTY(config, EditAnywhere, Category="输出", meta=(DisplayName="自定义项目目录", EditCondition="!bUseSourceFolder", EditConditionHides, ToolTip="项目内容路径，例如/Game/Textures，对应本工程Content/Textures。"))
    FString OutputFolder = TEXT("/Game/RainyWeather/Textures");
    UPROPERTY(config, EditAnywhere, Category="输出") bool bExportPNG = true;
    virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
};
