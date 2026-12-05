#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"
#include "NormalHeightSettings.h"
#include "NormalHeightCore.h"
#include "NormalHeightNaming.h"
#include "TextureSourceIO.h"
#include "Async/Async.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "PropertyEditorModule.h"
#include "IDetailsView.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "ObjectTools.h"
#include <atomic>
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

#define LOCTEXT_NAMESPACE "NormalHeightTools"
namespace NH
{
static const FName TabName(TEXT("TANormalHeightTools"));
struct Job
{
    std::atomic<bool> Cancel{false};std::atomic<float> Progress{0};
    bool Preview=false;
    TANormalHeight::Options Options;
    int MaxDimension=2048;
    bool ExportPNG=true;
    bool UseSourceFolder=true;
    ENormalHeightConvention Convention=ENormalHeightConvention::AutoDetect;
    FString Folder;
    TArray<FString> Sources;
};

static void UpdateRegistry(UTexture2D*normal,UTexture2D*height,const FString&recipe)
{
    const FString file=FPaths::ProjectSavedDir()/TEXT("TA_Tools/NormalHeight/Registry.json");
    TSharedPtr<FJsonObject>root=MakeShared<FJsonObject>();FString old;
    if(FFileHelper::LoadFileToString(old,*file)){
        auto reader=TJsonReaderFactory<>::Create(old);TSharedPtr<FJsonObject>parsed;
        if(FJsonSerializer::Deserialize(reader,parsed)&&parsed)root=parsed;
    }
    auto entry=MakeShared<FJsonObject>();entry->SetStringField(TEXT("height"),height->GetPathName());
    entry->SetStringField(TEXT("source_id"),TATextureIO::SourceId(normal));entry->SetStringField(TEXT("recipe"),recipe);
    root->SetObjectField(normal->GetPathName(),entry);
    FString json;auto writer=TJsonWriterFactory<>::Create(&json);FJsonSerializer::Serialize(root.ToSharedRef(),writer);
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(file),true);
    FFileHelper::SaveStringToFile(json,*(file+TEXT(".tmp")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    IFileManager::Get().Move(*file,*(file+TEXT(".tmp")),true,true);
}

class SPanel : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SPanel){} SLATE_END_ARGS()
    void Construct(const FArguments&)
    {
        auto&properties=FModuleManager::LoadModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor"));
        FDetailsViewArgs args;args.bAllowSearch=false;args.bHideSelectionTip=true;
        Details=properties.CreateDetailView(args);Details->SetObject(GetMutableDefault<UNormalHeightSettings>());
        Brush.ImageSize=FVector2D(512,512);
        ChildSlot[SNew(SScrollBox)
          +SScrollBox::Slot()[SNew(STextBlock).AutoWrapText(true).Text(LOCTEXT("Intro","选择切线空间法线纹理后预览或批量生成。相对高度近似，不能恢复真实厘米或全场低洼。不会启动渲染测试或修改原法线。"))]
          +SScrollBox::Slot()[Details.ToSharedRef()]
          +SScrollBox::Slot()[SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Preview","预览所选首张 (512)")) .OnClicked_Lambda([this](){Start(true);return FReply::Handled();}).IsEnabled_Lambda([this](){return !Busy;})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Generate","生成并保存高度图")) .OnClicked_Lambda([this](){Start(false);return FReply::Handled();}).IsEnabled_Lambda([this](){return !Busy;})]
            +SHorizontalBox::Slot().AutoWidth()[SNew(SButton).Text(LOCTEXT("Cancel","取消")) .OnClicked_Lambda([this](){if(Current)Current->Cancel=true;return FReply::Handled();})]]
          +SScrollBox::Slot()[SNew(SProgressBar).Percent_Lambda([this]()->TOptional<float>{return Current?Current->Progress.load():0.0f;})]
          +SScrollBox::Slot()[SNew(STextBlock).AutoWrapText(true).Text_Lambda([this](){return FText::FromString(Status);})]
          +SScrollBox::Slot()[SNew(SBox).WidthOverride(512).HeightOverride(512)[SNew(SImage).Image(&Brush)]]];
    }
    ~SPanel(){if(Current)Current->Cancel=true;if(Future.IsValid())Future.Wait();}
private:
#if WITH_DEV_AUTOMATION_TESTS
    friend class FNormalHeightSaveTest;
#endif
    TSharedPtr<IDetailsView>Details;
    TSharedPtr<Job,ESPMode::ThreadSafe>Current;
    TFuture<void>Future;
    TStrongObjectPtr<UTexture2D>Preview;
    FSlateBrush Brush;
    FString Status=TEXT("就绪。平铺为默认；UV图集与多岛法线不适合直接做全图积分。");
    bool Busy=false;
    void Start(bool preview)
    {
        auto*settings=GetMutableDefault<UNormalHeightSettings>();settings->SaveConfig();
        if(!settings->bConfirmTangentSpaceInput){Status=TEXT("请先确认输入是切线空间法线。世界/对象空间和独立UV岛图集不能直接全图积分。");return;}
        TArray<FAssetData>assets;
        FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser")).Get().GetSelectedAssets(assets);
        Current=MakeShared<Job,ESPMode::ThreadSafe>();Current->Preview=preview;
        Current->Options.tileable=settings->bTileable;Current->Options.strength=settings->Strength;Current->Options.invert=settings->bInvert;
        Current->MaxDimension=preview?512:FMath::Clamp(settings->MaxDimension,64,4096);
        Current->ExportPNG=settings->bExportPNG;Current->Convention=settings->Convention;Current->Folder=settings->OutputFolder;
        Current->UseSourceFolder=settings->bUseSourceFolder;
        for(const auto&a:assets)if(Cast<UTexture2D>(a.GetAsset()))Current->Sources.Add(a.GetSoftObjectPath().ToString());
        if(Current->Sources.IsEmpty()){Status=TEXT("请先在内容浏览器选中普通Texture2D法线图。");return;}
        if(preview)Current->Sources.SetNum(1);
        if(!preview && !Current->UseSourceFolder && Current->Folder != TEXT("/Game") && (!Current->Folder.StartsWith(TEXT("/Game/"))||!FPackageName::IsValidLongPackageName(Current->Folder))){
            Status=TEXT("请填写项目内容路径，例如/Game/Textures，对应当前工程Content/Textures。");return;
        }
        Busy=true;Status=TEXT("开始CPU转换；源纹理不会更改。\n");Next(0);
    }
    void Next(int index)
    {
        auto job=Current;
        if(!job||job->Cancel||index>=job->Sources.Num()){Busy=false;Status+=job&&job->Cancel?TEXT("\n已取消，当前未完成项不创建资产。"):TEXT("\n处理结束。");return;}
        UTexture2D*normal=LoadObject<UTexture2D>(nullptr,*job->Sources[index]);FImage image;FString error;
        if(!normal||normal->CompressionSettings!=TC_Normalmap||normal->SRGB||normal->GetName().Contains(TEXT("world"),ESearchCase::IgnoreCase)||normal->GetName().EndsWith(TEXT("_WS"))||TATextureIO::Meta(normal,TEXT("NormalSpace"))==TEXT("World")){
            Status+=job->Sources[index]+TEXT("：跳过，要求sRGB关闭的切线空间Normalmap，世界空间法线不支持。\n");Next(index+1);return;
        }
        if(!TATextureIO::Read(normal,image,error)){Status+=error+TEXT("\n");Next(index+1);return;}
        if(image.SizeX<2||image.SizeY<2){Status+=TEXT("图像两边都必须至少2像素，未放大输入。\n");Next(index+1);return;}
        const int max=FMath::Max(image.SizeX,image.SizeY);
        float scale=FMath::Min(1.0f,float(job->MaxDimension)/max);
        int w=FMath::Max(2,FMath::RoundToInt(image.SizeX*scale)),h=FMath::Max(2,FMath::RoundToInt(image.SizeY*scale));
        FImage resized;image.ResizeTo(resized,w,h,ERawImageFormat::RGBA32F,EGammaSpace::Linear);
        std::vector<TANormalHeight::Normal>normals(size_t(w)*h);
        auto pixels=resized.AsRGBA32F();
        bool flip=false;
        if(job->Convention==ENormalHeightConvention::AutoDetect){
            for(int64 i=0;i<pixels.Num();++i){
                const auto&c=pixels[i];normals[size_t(i)]=TANormalHeight::Decode(c.R,c.G,c.B,false);
            }
            const auto check=TANormalHeight::DetectGreenConvention(w,h,normals,job->Options.tileable);
            if(check.confident){
                flip=check.detectedOpenGL;
                if(flip){for(auto&n:normals)n.y=-n.y;}
                Status+=FString::Printf(TEXT("%s：自动检测为 %s（旋度 DX=%.4g / GL=%.4g）"),*normal->GetName(),flip?TEXT("OpenGL"):TEXT("DirectX"),check.curlDX,check.curlGL);
                if(flip!=normal->bFlipGreenChannel){
                    Status+=FString::Printf(TEXT(" [提示：当前纹理 FlipGreenChannel=%d 与检测结果不一致，建议检查该法线图！]"),int(normal->bFlipGreenChannel));
                }
                Status+=TEXT("\n");
            }else{
                flip=normal->bFlipGreenChannel;
                if(flip){for(auto&n:normals)n.y=-n.y;}
                Status+=FString::Printf(TEXT("%s：旋度无明显差异（可能为纯一维条纹），回退使用纹理设置 FlipGreen=%d。\n"),*normal->GetName(),int(flip));
            }
        }else{
            flip=job->Convention==ENormalHeightConvention::TextureSettings?normal->bFlipGreenChannel:job->Convention==ENormalHeightConvention::OpenGL;
            for(int64 i=0;i<pixels.Num();++i){
                const auto&c=pixels[i];normals[size_t(i)]=TANormalHeight::Decode(c.R,c.G,c.B,flip);
            }
        }
        const FString sourcePath=normal->GetPathName(),sourceId=TATextureIO::SourceId(normal);
        const FString recipe=FString::Printf(TEXT("v3-dx-curl-auto|%s|%s|%d|%d|%d|%.9g|%d|flip=%d"),*sourcePath,*sourceId,w,h,int(job->Options.tileable),double(job->Options.strength),int(job->Options.invert),int(flip));
        auto weak=TWeakPtr<SPanel>(SharedThis(this));
        Future=Async(EAsyncExecution::ThreadPool,[weak,job,index,w,h,sourcePath,sourceId,recipe,normals=MoveTemp(normals)]() mutable {
            auto result=TANormalHeight::Integrate(w,h,normals,job->Options,[job](){return job->Cancel.load();},[job,index](float p){job->Progress=(index+p)/job->Sources.Num();});
            AsyncTask(ENamedThreads::GameThread,[weak,job,index,sourcePath,sourceId,recipe,result=MoveTemp(result)]()mutable{
                auto self=weak.Pin();if(!self||self->Current!=job)return;
                if(job->Cancel||result.cancelled){self->Busy=false;self->Status+=TEXT("已取消，未保存当前项。\n");return;}
                if(!result.error.empty()){self->Status+=sourcePath+TEXT("：")+UTF8_TO_TCHAR(result.error.c_str())+TEXT("\n");self->Next(index+1);return;}
                if(!result.converged){self->Status+=sourcePath+TEXT("：求解未收敛，未发布高度图。请检查边界模式/输入法线。\n");self->Next(index+1);return;}
                auto*source=LoadObject<UTexture2D>(nullptr,*sourcePath);
                if(!source||TATextureIO::SourceId(source)!=sourceId){self->Status+=TEXT("源图在计算时改变，已跳过。\n");self->Next(index+1);return;}
                self->SetPreview(result);
                if(!job->Preview)self->SaveResult(source,recipe,result);
                self->Status+=FString::Printf(TEXT("%s：%dx%d，%d次V循环，残差%.5g；相对高度近似。\n"),*sourcePath,result.width,result.height,result.cycles,result.relativeResidual);
                job->Progress=float(index+1)/job->Sources.Num();self->Next(index+1);
            });
        });
    }
    void SetPreview(const TANormalHeight::Result&r)
    {
        auto*texture=UTexture2D::CreateTransient(r.width,r.height,PF_B8G8R8A8);
        if(!texture)return;
        auto&bulk=texture->GetPlatformData()->Mips[0].BulkData;
        auto*dst=reinterpret_cast<FColor*>(bulk.Lock(LOCK_READ_WRITE));
        for(size_t i=0;i<r.pixels.size();++i){uint8 v=uint8(r.pixels[i]>>8);dst[i]=FColor(v,v,v,255);}bulk.Unlock();
        texture->SRGB=false;texture->UpdateResource();Preview.Reset(texture);Brush.SetResourceObject(texture);
    }
    void SaveResult(UTexture2D*normal,const FString&recipe,const TANormalHeight::Result&r)
    {
        FString error;
        const FString folder = Current->UseSourceFolder
            ? FPackageName::GetLongPackagePath(normal->GetOutermost()->GetName())
            : Current->Folder;
        if (folder != TEXT("/Game") && (!folder.StartsWith(TEXT("/Game/")) || !FPackageName::IsValidLongPackageName(folder)))
        {
            Status += normal->GetPathName() + TEXT("：源目录不在本工程Content中，请选择自定义项目目录。\n");
            return;
        }

        const std::string sourceName = TCHAR_TO_UTF8(*normal->GetName());
        FString name = ObjectTools::SanitizeObjectName(UTF8_TO_TCHAR(TANormalHeight::HeightAssetName(sourceName).c_str()));
        FString package = folder / name;
        FString objectPath = package + TEXT(".") + name;
        UObject* existing = FindObject<UObject>(nullptr, *objectPath);
        if (!existing && FPackageName::DoesPackageExist(package))
        {
            existing = LoadObject<UObject>(nullptr, *objectPath, nullptr, LOAD_NoWarn);
        }
        UTexture2D* height = Cast<UTexture2D>(existing);
        if (existing)
        {
            const bool ownUntouchedOutput = height
                && TATextureIO::Meta(height, TEXT("TA.NormalHeight.SourceNormal")) == normal->GetPathName()
                && TATextureIO::Meta(height, TEXT("TA.NormalHeight.OutputSourceId")) == height->Source.GetId().ToString();
            if (!ownUntouchedOutput)
            {
                Status += TEXT("同名资产已存在或生成图已被修改，已跳过：") + objectPath + TEXT("\n");
                return;
            }
            if (TATextureIO::Meta(height, TEXT("TA.NormalHeight.Recipe")) != recipe)
            {
                // Keep prior settings available while making the common output name readable.
                name += TEXT("_") + FMD5::HashAnsiString(*recipe).Left(12);
                package = folder / name;
                objectPath = package + TEXT(".") + name;
                existing = FindObject<UObject>(nullptr, *objectPath);
                if (!existing && FPackageName::DoesPackageExist(package))
                {
                    existing = LoadObject<UObject>(nullptr, *objectPath, nullptr, LOAD_NoWarn);
                }
                height = Cast<UTexture2D>(existing);
                if (existing && (!height
                    || TATextureIO::Meta(height, TEXT("TA.NormalHeight.SourceNormal")) != normal->GetPathName()
                    || TATextureIO::Meta(height, TEXT("TA.NormalHeight.Recipe")) != recipe
                    || TATextureIO::Meta(height, TEXT("TA.NormalHeight.OutputSourceId")) != height->Source.GetId().ToString()))
                {
                    Status += TEXT("参数变体同名资产存在冲突，已跳过：") + objectPath + TEXT("\n");
                    return;
                }
            }
        }
        if(!height){
            height=TATextureIO::NewG16(package,r.width,r.height,r.pixels.data(),Current->Options.tileable,error);
            if(!height){Status+=error+TEXT("\n");return;}
            TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.SourceNormal"),normal->GetPathName());
            TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.SourceId"),TATextureIO::SourceId(normal));
            TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.Recipe"),recipe);
            TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.Kind"),TEXT("RelativeApproximation"));
            TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.OutputSourceId"),height->Source.GetId().ToString());
            if(!TATextureIO::SaveAsset(height,error)){
                Status+=error+TEXT("\n");FAssetRegistryModule::AssetDeleted(height);
                height->ClearFlags(RF_Public|RF_Standalone);height->Rename(nullptr,GetTransientPackage(),REN_DontCreateRedirectors|REN_NonTransactional);height->MarkAsGarbage();return;
            }
        }
        else if (height->CompressionSettings == TC_Displacementmap)
        {
            // Repair plugin-owned legacy G16 outputs whose build used alpha as height.
            height->CompressionSettings = TC_Grayscale;
            height->SRGB = false;
            height->CompressionNone = true;
            height->PostEditChange();
            height->MarkPackageDirty();
            if (!TATextureIO::SaveAsset(height, error))
            {
                Status += error + TEXT("\n");
                return;
            }
        }
        UpdateRegistry(normal,height,recipe);
        Status+=TEXT("已保存：")+height->GetPathName()+TEXT("\n");
        if(Current->ExportPNG){
            const FString relativeFolder = folder == TEXT("/Game") ? FString() : folder.Mid(6);
            const FString filename=FPaths::ProjectSavedDir()/TEXT("TA_Tools/NormalHeight/PNG")/relativeFolder/(name+TEXT(".png"));
            IFileManager::Get().MakeDirectory(*FPaths::GetPath(filename),true);
            FImage image(r.width,r.height,ERawImageFormat::G16,EGammaSpace::Linear);
            FMemory::Memcpy(image.RawData.GetData(),r.pixels.data(),r.pixels.size()*sizeof(uint16));
            if(!FImageUtils::SaveImageByExtension(*filename,image)){Status+=TEXT("PNG导出失败；高度资产已完整保存。\n");}
        }
    }
};
#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNormalHeightSaveTest, "TA.NormalHeight.SameFolderSave",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FNormalHeightSaveTest::RunTest(const FString& Parameters)
{
    const FString root = TEXT("/Game/NormalHeightSaveTests_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString sourceFolder = root / TEXT("Textures");
    const FString normalPackageName = sourceFolder / TEXT("brick_nor");
    UPackage* normalPackage = CreatePackage(*normalPackageName);
    UTexture2D* normal = NewObject<UTexture2D>(normalPackage, TEXT("brick_nor"), RF_Public | RF_Standalone);
    const TArray<FColor> normalPixels = {FColor(128,128,255),FColor(128,128,255),FColor(128,128,255),FColor(128,128,255)};
    normal->Source.Init(2, 2, 1, 1, TSF_BGRA8, reinterpret_cast<const uint8*>(normalPixels.GetData()));
    auto panel = MakeShared<SPanel>();
    panel->Current = MakeShared<Job, ESPMode::ThreadSafe>();
    panel->Current->UseSourceFolder = true;
    panel->Current->ExportPNG = true;
    TANormalHeight::Result result;
    result.width = result.height = 2;
    result.pixels.assign(4, 32768);

    panel->SaveResult(normal, TEXT("save-test-v1"), result);
    const FString outputPackage = sourceFolder / TEXT("brick_disp");
    const FString outputFilename = FPackageName::LongPackageNameToFilename(outputPackage, FPackageName::GetAssetPackageExtension());
    if (!TestTrue(TEXT("New height saves alongside source normal"), IFileManager::Get().FileExists(*outputFilename)))
    {
        AddError(panel->Status);
        return false;
    }
    const FString outputPath = outputPackage + TEXT(".brick_disp");
    UTexture2D* height = LoadObject<UTexture2D>(nullptr, *outputPath);
    if (!TestNotNull(TEXT("Saved height loads as Texture2D"), height))
    {
        return false;
    }
    TestEqual(TEXT("Generated name replaces nor"), height->GetName(), FString(TEXT("brick_disp")));
    TestFalse(TEXT("Height remains linear"), height->SRGB);
    TestTrue(TEXT("G16 height builds from red, preserving height data"), height->CompressionSettings == TC_Grayscale);
    TestTrue(TEXT("Height source remains 16 bit"), height->Source.GetFormat() == TSF_G16);
    TestEqual(TEXT("Normal matching registry points to generated asset"), TATextureIO::Meta(height, TEXT("TA.NormalHeight.SourceNormal")), normal->GetPathName());
    panel->SaveResult(normal, TEXT("save-test-v1"), result);
    TestEqual(TEXT("Same recipe reuses existing output"), LoadObject<UTexture2D>(nullptr, *outputPath), height);

    // A previous failed load or browser operation may leave an empty UPackage in memory.
    const FString emptyPackage = sourceFolder / TEXT("empty_disp");
    CreatePackage(*emptyPackage);
    FString error;
    UTexture2D* fromEmpty = TATextureIO::NewG16(emptyPackage, 2, 2, result.pixels.data(), true, error);
    TestNotNull(TEXT("Empty package permits creating a new height asset"), fromEmpty);
    if (!fromEmpty)
    {
        AddError(error);
    }

    const FString pngFile = FPaths::ProjectSavedDir() / TEXT("TA_Tools/NormalHeight/PNG") / sourceFolder.Mid(6) / TEXT("brick_disp.png");
    TestTrue(TEXT("PNG export follows project content subdirectory"), IFileManager::Get().FileExists(*pngFile));
    AddInfo(TEXT("Saved package: ") + outputFilename);
    return !HasAnyErrors();
}
#endif
}
class FNormalHeightToolsModule : public IModuleInterface
{
public:
    virtual bool SupportsDynamicReloading() override{return false;}
    virtual void StartupModule() override
    {
        FGlobalTabmanager::Get()->RegisterNomadTabSpawner(NH::TabName,FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&){return SNew(SDockTab).TabRole(ETabRole::NomadTab)[SNew(NH::SPanel)];})).SetDisplayName(LOCTEXT("Tab","RWS 法线生成相对高度")).SetMenuType(ETabSpawnerMenuType::Hidden);
        UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this,&FNormalHeightToolsModule::Menus));
    }
    virtual void ShutdownModule() override
    {
        UToolMenus::UnRegisterStartupCallback(this);UToolMenus::UnregisterOwner(this);
        FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(NH::TabName);
    }
    void Menus()
    {
        FToolMenuOwnerScoped owner(this);
        UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"))->FindOrAddSection(TEXT("TATools")).AddMenuEntry(TEXT("TANormalHeight"),LOCTEXT("Menu","RWS 法线生成相对高度"),LOCTEXT("Tip","CPU转换切线空间法线，不修改原纹理"),FSlateIcon(),FUIAction(FExecuteAction::CreateLambda([](){FGlobalTabmanager::Get()->TryInvokeTab(NH::TabName);})));
    }
};
IMPLEMENT_MODULE(FNormalHeightToolsModule,NormalHeightTools)
#undef LOCTEXT_NAMESPACE
