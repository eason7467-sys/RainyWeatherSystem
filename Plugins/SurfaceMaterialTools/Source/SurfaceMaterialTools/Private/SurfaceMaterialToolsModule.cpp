#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"
#include "SurfaceMaterialSettings.h"
#include "SurfaceMaterialEngine.h"
#include "PropertyEditorModule.h"
#include "IDetailsView.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Text/STextBlock.h"
#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "Misc/Paths.h"
#define LOCTEXT_NAMESPACE "SurfaceMaterialTools"

namespace SMB
{
static const FName TabName(TEXT("TASurfaceMaterialTools"));
class SPanel : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SPanel){}SLATE_END_ARGS()
    void Construct(const FArguments&)
    {
        auto&properties=FModuleManager::LoadModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor"));
        FDetailsViewArgs args;args.bAllowSearch=false;args.bHideSelectionTip=true;
        Details=properties.CreateDetailView(args);Details->SetObject(GetMutableDefault<USurfaceMaterialSettings>());
        ChildSlot[SNew(SVerticalBox)
          +SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).AutoWrapText(true).Text(LOCTEXT("Intro","只迁移贴图；数值和静态开关继承目标默认。先选内容文件夹/网格或关卡Actor，再预检。选择网格/文件夹会影响该资产所有使用处；只选Actor时只改组件覆盖。"))]
          +SVerticalBox::Slot().FillHeight(0.55f)[Details.ToSharedRef()]
          +SVerticalBox::Slot().AutoHeight()[SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Detect","识别目标参数")) .OnClicked_Lambda([this](){FString text;DetectParameters(text);Details->ForceRefresh();Report=text;Current=Plan();return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Inspect","只读预检(所选/自动)")) .OnClicked_Lambda([this](){GetMutableDefault<USurfaceMaterialSettings>()->SaveConfig();Current=Preflight(false);Report=Current.Report;return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("InspectAll","预检当前整个场景")) .OnClicked_Lambda([this](){GetMutableDefault<USurfaceMaterialSettings>()->SaveConfig();Current=Preflight(true);Report=Current.Report;return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Apply","执行预检中的转换")) .IsEnabled_Lambda([this](){return Current.EligibleCount>0;}).OnClicked_Lambda([this](){Report+=TEXT("\n执行结果\n")+Apply(Current);return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("OneClickAll","一键全场景：生成高度图 + 转换材质")) .OnClicked_Lambda([this](){GetMutableDefault<USurfaceMaterialSettings>()->SaveConfig();Current=Preflight(true);Report=Current.Report;if(Current.EligibleCount>0){Report+=TEXT("\n执行结果\n")+Apply(Current);}else{Report+=TEXT("\n当前场景没有可转换的材质槽。\n");}return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Restore","恢复最近记录")) .OnClicked_Lambda([this](){Report+=TEXT("\n")+RestoreLast();Current=Plan();return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("ChooseRestore","选择历史记录恢复")) .OnClicked_Lambda([this](){TArray<FString>files;auto*desktop=FDesktopPlatformModule::Get();if(desktop&&desktop->OpenFileDialog(nullptr,TEXT("选择本项目的RWS材质恢复记录"),FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("TA_Tools/MaterialBridge/History")),TEXT(""),TEXT("JSON (*.json)|*.json"),0,files)&&files.Num()==1){Report+=TEXT("\n")+RestoreLast(files[0]);Current=Plan();}return FReply::Handled();})]]
          +SVerticalBox::Slot().AutoHeight().Padding(0.0f,4.0f,0.0f,4.0f)[SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("DeployRain","一键部署：雨天蓝图 + 体积云天空")) .ToolTipText(LOCTEXT("DeployRainTip","在当前选中物体或视口相机前方自动部署 BP_WeatherController、BP_RainSystem、BP_RippleManager、BP_RainDepthCapture 以及 VolumetricCloud，并自动连好所有引用与积水范围。")).OnClicked_Lambda([this](){Report+=DeployRainyWeather();return FReply::Handled();})]
            +SHorizontalBox::Slot().AutoWidth().Padding(6.0f,0.0f,0.0f,0.0f)[SNew(SButton).Text(LOCTEXT("FullOneClick","全流程一键完成：生成高度图 + 转换全场景材质 + 部署雨天与天空")) .ToolTipText(LOCTEXT("FullOneClickTip","一键执行：全场景缺失高度图自动生成 + 全场景材质替换为 M_Opaque 实例 + 自动部署雨天蓝图套件与体积云天空。")).OnClicked_Lambda([this](){GetMutableDefault<USurfaceMaterialSettings>()->SaveConfig();Current=Preflight(true);Report=Current.Report;if(Current.EligibleCount>0){Report+=TEXT("\n执行结果\n")+Apply(Current);}else{Report+=TEXT("\n当前场景没有需要新转换的材质槽（或已全部转换）。\n");}Report+=DeployRainyWeather();return FReply::Handled();})]]
          +SVerticalBox::Slot().FillHeight(0.45f)[SNew(SMultiLineEditableTextBox).IsReadOnly(true).Text_Lambda([this](){return FText::FromString(Report);})]];
    }
private:
    TSharedPtr<IDetailsView>Details;
    Plan Current;
    FString Report=TEXT("未执行。原材质、纹理和医院插件不会被修改。\n源材质含多层或无法识别的函数时会跳过；无需高度时不会自动调用高度生成。\n普通贴图未找到目标映射则不写入该参数，请先检查映射。\n");
};
}
class FSurfaceMaterialToolsModule : public IModuleInterface
{
public:
    virtual void StartupModule()override
    {
        FGlobalTabmanager::Get()->RegisterNomadTabSpawner(SMB::TabName,FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&){return SNew(SDockTab).TabRole(ETabRole::NomadTab)[SNew(SMB::SPanel)];})).SetDisplayName(LOCTEXT("Tab","RWS 材质批量接入")).SetMenuType(ETabSpawnerMenuType::Hidden);
        UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this,&FSurfaceMaterialToolsModule::Menus));
    }
    virtual void ShutdownModule()override
    {
        UToolMenus::UnRegisterStartupCallback(this);UToolMenus::UnregisterOwner(this);FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(SMB::TabName);
    }
    void Menus()
    {
        FToolMenuOwnerScoped owner(this);
        UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"))->FindOrAddSection(TEXT("TATools")).AddMenuEntry(TEXT("TASurfaceMaterialBridge"),LOCTEXT("Menu","RWS 材质批量接入"),LOCTEXT("Tooltip","预检并生成只覆盖纹理的材质实例"),FSlateIcon(),FUIAction(FExecuteAction::CreateLambda([](){FGlobalTabmanager::Get()->TryInvokeTab(SMB::TabName);})));
    }
};
IMPLEMENT_MODULE(FSurfaceMaterialToolsModule,SurfaceMaterialTools)
#undef LOCTEXT_NAMESPACE
