#include "PuddleUVSurface.h"
#include "PuddleMaskEditorLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant2Vector.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionClamp.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "TextureResource.h"
#include "MaterialShared.h"
#include "RenderingThread.h"
#include "Editor.h"
#include "UObject/StrongObjectPtr.h"
#include "MaterialEditingLibrary.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture2D.h"
#include "Misc/PackageName.h"

static const TCHAR* SelectUV=TEXT("float2 p=Channel<0.5?UV0:Channel<1.5?UV1:Channel<2.5?UV2:Channel<3.5?UV3:Channel<4.5?UV4:Channel<5.5?UV5:Channel<6.5?UV6:UV7;float2 uv=(p-Bounds.xy)/max(Bounds.zw,float2(0.00001,0.00001));if(any(uv<0)||any(uv>=1))return 0;return saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);");
static UMaterialExpression* AddExpression(UMaterial* Material,UClass* Class,int X,int Y,UMaterialExpression* Graph=nullptr)
{auto* E=UMaterialEditingLibrary::CreateMaterialExpression(Material,Class,X,Y);E->SubgraphExpression=Graph;return E;}
static void AddUVInputs(UMaterial* Material,UMaterialExpressionCustom* Custom,bool Overlay)
{
    auto Add=[&](UClass* C,int Y){return AddExpression(Material,C,Custom->MaterialExpressionEditorX-500,Y,Custom->SubgraphExpression);};
    int Y=Custom->MaterialExpressionEditorY;
    auto Connect=[Custom](const TCHAR* Name,UMaterialExpression* E){FCustomInput I;I.InputName=Name;I.Input.Expression=E;Custom->Inputs.Add(I);};
    for(int C=0;C<8;++C){auto* UV=CastChecked<UMaterialExpressionTextureCoordinate>(Add(UMaterialExpressionTextureCoordinate::StaticClass(),Y+C*70));UV->CoordinateIndex=C;Connect(*FString::Printf(TEXT("UV%d"),C),UV);}
    auto* Channel=CastChecked<UMaterialExpressionScalarParameter>(Add(UMaterialExpressionScalarParameter::StaticClass(),Y+600));Channel->ParameterName=TEXT("PuddleUVChannel");Channel->DefaultValue=0;Channel->ExpressionGUID=FGuid::NewGuid();Connect(TEXT("Channel"),Channel);
    auto* Bounds=CastChecked<UMaterialExpressionVectorParameter>(Add(UMaterialExpressionVectorParameter::StaticClass(),Y+700));Bounds->ParameterName=TEXT("PuddleUVBounds");Bounds->DefaultValue=FLinearColor(0,0,1,1);Bounds->ExpressionGUID=FGuid::NewGuid();Connect(TEXT("Bounds"),Bounds);
    Custom->Inputs.Last().Input.OutputIndex=5;Custom->Inputs.Last().Input.Mask=1;Custom->Inputs.Last().Input.MaskR=Custom->Inputs.Last().Input.MaskG=Custom->Inputs.Last().Input.MaskB=Custom->Inputs.Last().Input.MaskA=1;
    auto* Enabled=CastChecked<UMaterialExpressionScalarParameter>(Add(UMaterialExpressionScalarParameter::StaticClass(),Y+800));Enabled->ParameterName=Overlay?TEXT("PuddlePreviewStrength"):TEXT("PuddleUVEnabled");Enabled->DefaultValue=Overlay?.35f:0;Enabled->ExpressionGUID=FGuid::NewGuid();Connect(Overlay?TEXT("Strength"):TEXT("UVEnabled"),Enabled);
}
bool PuddleUV::InstallMaterial(FString& Result)
{
    auto* M=LoadObject<UMaterial>(nullptr,TEXT("/Game/RainyWeather/Materials/Master/M_Opaque.M_Opaque"));if(!M){Result=TEXT("未找到庭院母材质。");return false;}
    TArray<UMaterialExpressionCustom*> Sources;
    for(UMaterialExpression* E:M->GetExpressions())if(auto* C=Cast<UMaterialExpressionCustom>(E))if(C->Description==TEXT("TA.PuddleMask.SpatialRegion.v1"))Sources.Add(C);
    if(Sources.IsEmpty()){Result=UPuddleMaskEditorLibrary::InstallMaterialInterface();if(Result.StartsWith(TEXT("ERROR")))return false;for(UMaterialExpression* E:M->GetExpressions())if(auto* C=Cast<UMaterialExpressionCustom>(E))if(C->Description==TEXT("TA.PuddleMask.SpatialRegion.v1"))Sources.Add(C);}
    const FString RegionMarker=TEXT("// TA.PuddleMask.UVDepthRegion.v2\n");
    const FString AmountMarker=TEXT("// TA.PuddleMask.UVDepthAmount.v2\n");
    TArray<UMaterialExpressionClamp*> AmountClamps;
    for(UMaterialExpression* E:M->GetExpressions())if(auto* Clamp=Cast<UMaterialExpressionClamp>(E))
        if(auto* Limit=Cast<UMaterialExpressionScalarParameter>(Clamp->Max.Expression))if(Limit->ParameterName==TEXT("PuddleAmountMax"))AmountClamps.Add(Clamp);
    if(Sources.IsEmpty() || AmountClamps.IsEmpty()){Result=TEXT("ERROR: 未找到完整的Region或PuddleAmountMax水位分支，未执行深度迁移。");return false;}
    bool Needed=false;
    for(auto* C:Sources)
    {
        Needed|=!C->Code.StartsWith(RegionMarker);
        if(C->Inputs.ContainsByPredicate([](const FCustomInput& I){return I.InputName==TEXT("UVEnabled");}) && !C->Code.StartsWith(RegionMarker) && !C->Code.StartsWith(TEXT("if(UVEnabled>0.5){")))
        {Result=TEXT("ERROR: Region已有自定义改动，无法安全迁移；未修改母材质。");return false;}
        if(!C->Code.StartsWith(RegionMarker) && C->Inputs.ContainsByPredicate([](const FCustomInput& I){return I.InputName==TEXT("UVEnabled");}) && C->Code.Find(TEXT("}\n"))==INDEX_NONE)
        {Result=TEXT("ERROR: UV分支格式错误，未修改母材质。");return false;}
    }
    for(auto* Clamp:AmountClamps)
    {
        if(!Clamp->Input.Expression){Result=TEXT("ERROR: 水位输入缺失，未执行迁移。");return false;}
        auto* C=Cast<UMaterialExpressionCustom>(Clamp->Input.Expression);Needed|=!C || !C->Code.StartsWith(AmountMarker);
    }
    if(!Needed){Result=FString::Printf(TEXT("UV水深接口已就绪：%d个水位分支在上限限制前乘绘制值。"),AmountClamps.Num());return true;}
    FString BackupPath=TEXT("/Game/RainyWeather/PuddleMasks/_Backup/M_Opaque_beforeUVDepth_")+FDateTime::UtcNow().ToString(TEXT("%Y%m%d_%H%M%S"));auto* Backup=DuplicateObject<UMaterial>(M,CreatePackage(*BackupPath),*FPackageName::GetLongPackageAssetName(BackupPath));Backup->SetFlags(RF_Public|RF_Standalone);FAssetRegistryModule::AssetCreated(Backup);if(!Save(Backup)){Result=TEXT("母材质备份失败。");return false;}
    M->Modify();
    for(auto* C:Sources)
    {
        if(C->Code.StartsWith(RegionMarker))continue;
        FString Legacy=C->Code;C->Modify();
        if(C->Inputs.ContainsByPredicate([](const FCustomInput& I){return I.InputName==TEXT("UVEnabled");}))
        {
            // The v1 UV branch precedes the unchanged legacy world-region code.
            // Remove just that branch; legacy world Mask semantics stay unchanged.
            const int End=Legacy.Find(TEXT("}\n"));if(End==INDEX_NONE){Result=TEXT("ERROR: UV分支格式错误。");return false;}Legacy=Legacy.Mid(End+2);
        }
        else AddUVInputs(M,C,false);
        const FString Gate=FString(SelectUV).Replace(TEXT("return saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);"),TEXT("return Texture2DSampleLevel(Mask,MaskSampler,uv,0).r>0?1:0;"));
        C->Code=RegionMarker+TEXT("if(UVEnabled>0.5){")+Gate+TEXT("}\n")+Legacy;
    }
    for(auto* Clamp:AmountClamps)
    {
        auto* Existing=Cast<UMaterialExpressionCustom>(Clamp->Input.Expression);if(Existing && Existing->Code.StartsWith(AmountMarker))continue;
        Clamp->Modify();auto* C=CastChecked<UMaterialExpressionCustom>(AddExpression(M,UMaterialExpressionCustom::StaticClass(),Clamp->MaterialExpressionEditorX-400,Clamp->MaterialExpressionEditorY,Clamp->SubgraphExpression));
        C->Description=TEXT("TA.PuddleMask.UVDepthAmount.v2");C->OutputType=CMOT_Float1;AddUVInputs(M,C,false);
        FCustomInput Original;Original.InputName=TEXT("LegacyAmount");Original.Input=Clamp->Input;C->Inputs.Add(Original);
        auto* Texture=CastChecked<UMaterialExpressionTextureObjectParameter>(AddExpression(M,UMaterialExpressionTextureObjectParameter::StaticClass(),C->MaterialExpressionEditorX-500,C->MaterialExpressionEditorY-100,C->SubgraphExpression));
        Texture->ParameterName=TEXT("PuddleRegionMask");Texture->Texture=LoadObject<UTexture2D>(nullptr,TEXT("/Game/RainyWeather/Textures/Masks/T_PuddleMask_Black.T_PuddleMask_Black"));Texture->SamplerType=SAMPLERTYPE_LinearGrayscale;Texture->ExpressionGUID=FGuid::NewGuid();
        FCustomInput Input;Input.InputName=TEXT("Mask");Input.Input.Expression=Texture;C->Inputs.Add(Input);
        C->Code=AmountMarker+TEXT("if(UVEnabled<0.5)return LegacyAmount;\n")+FString(SelectUV).Replace(TEXT("return saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);"),TEXT("return saturate(LegacyAmount)*saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);"));
        Clamp->Input.Connect(0,C);
    }
    M->PostEditChange();UMaterialEditingLibrary::RecompileMaterial(M);if(!Save(M)){Result=TEXT("UV材质接口保存失败。");return false;}
    Result=FString::Printf(TEXT("已迁移%d个Region与%d个水位分支：绘制值控制当地水位，PuddleAmountMax只在相乘后限制上限；旧世界Mask保留兼容。"),Sources.Num(),AmountClamps.Num());return true;
}
FString UPuddleMaskEditorLibrary::RunUVDepthAcceptanceChecks()
{
    if(!GEditor || GEditor->PlayWorld)return TEXT("FAIL requires idle editor");FString Log;if(!PuddleUV::InstallMaterial(Log))return TEXT("FAIL ")+Log;
    auto* Parent=LoadObject<UMaterial>(nullptr,TEXT("/Game/RainyWeather/Materials/Master/M_Opaque.M_Opaque"));int Checks=0,Failures=0;Log+=TEXT("\n");
    auto Check=[&](bool Pass,const FString& Name){++Checks;if(!Pass)++Failures;Log+=(Pass?TEXT("PASS "):TEXT("FAIL "))+Name+TEXT("\n");};
    UMaterialExpressionCustom* AmountSource=nullptr;int Clamps=0,Regions=0;
    for(UMaterialExpression* E:Parent->GetExpressions())
    {
        if(auto* C=Cast<UMaterialExpressionCustom>(E))if(C->Description==TEXT("TA.PuddleMask.SpatialRegion.v1")){++Regions;Check(C->Code.StartsWith(TEXT("// TA.PuddleMask.UVDepthRegion.v2\n")) && C->Code.Contains(TEXT(".r>0?1:0;")),TEXT("painted Region gates only; gray never attenuated twice"));}
        if(auto* Clamp=Cast<UMaterialExpressionClamp>(E))if(auto* Max=Cast<UMaterialExpressionScalarParameter>(Clamp->Max.Expression))if(Max->ParameterName==TEXT("PuddleAmountMax"))
        {++Clamps;auto* Amount=Cast<UMaterialExpressionCustom>(Clamp->Input.Expression);Check(Amount && Amount->Description==TEXT("TA.PuddleMask.UVDepthAmount.v2"),TEXT("painted amount connected before upper clamp"));if(Amount)AmountSource=Amount;}
    }
    Check(Regions>0 && Clamps>0 && AmountSource,TEXT("all relevant branch groups found"));if(!AmountSource)return Log+TEXT("FAIL no GPU fixture source\n");
    // Execute the installed Amount code and MF_PuddleVirtualSurface on the GPU.
    // Pixel R=coverage, G=normalized virtual depth, B=local Amount.
    auto* Fixture=NewObject<UMaterial>(GetTransientPackage(),NAME_None,RF_Transient);TStrongObjectPtr<UMaterial> KeepFixture(Fixture);Fixture->SetShadingModel(MSM_Unlit);
    auto* Amount=CastChecked<UMaterialExpressionCustom>(AddExpression(Fixture,UMaterialExpressionCustom::StaticClass(),0,0));Amount->OutputType=CMOT_Float1;Amount->Code=AmountSource->Code;AddUVInputs(Fixture,Amount,false);
    auto Scalar=[&](const TCHAR* Name,float Value){auto* S=CastChecked<UMaterialExpressionScalarParameter>(AddExpression(Fixture,UMaterialExpressionScalarParameter::StaticClass(),-1000,0));S->ParameterName=Name;S->DefaultValue=Value;S->ExpressionGUID=FGuid::NewGuid();return S;};
    auto Texture=[&](const TCHAR* Name){auto* T=CastChecked<UMaterialExpressionTextureObjectParameter>(AddExpression(Fixture,UMaterialExpressionTextureObjectParameter::StaticClass(),-1000,-100));T->ParameterName=Name;T->Texture=LoadObject<UTexture2D>(nullptr,TEXT("/Game/RainyWeather/Textures/Masks/T_PuddleMask_Black.T_PuddleMask_Black"));T->SamplerType=SAMPLERTYPE_LinearGrayscale;T->ExpressionGUID=FGuid::NewGuid();return T;};
    auto Input=[](UMaterialExpressionCustom* C,const TCHAR* Name,UMaterialExpression* E){FCustomInput I;I.InputName=Name;I.Input.Expression=E;C->Inputs.Add(I);};
    Input(Amount,TEXT("LegacyAmount"),Scalar(TEXT("FixtureGlobal"),1));Input(Amount,TEXT("Mask"),Texture(TEXT("PuddleRegionMask")));
    auto* Clamp=CastChecked<UMaterialExpressionClamp>(AddExpression(Fixture,UMaterialExpressionClamp::StaticClass(),200,0));Clamp->Input.Connect(0,Amount);Clamp->MinDefault=0;Clamp->Max.Connect(0,Scalar(TEXT("FixtureCap"),1));
    auto* PuddleMF=LoadObject<UMaterialFunction>(nullptr,TEXT("/Game/RainyWeather/Materials/Functions/MF_PuddleVirtualSurface.MF_PuddleVirtualSurface"));
    Check(PuddleMF!=nullptr,TEXT("MF_PuddleVirtualSurface loads cleanly"));if(!PuddleMF)return Log+TEXT("FAIL missing MF_PuddleVirtualSurface\n");
    auto* Call=CastChecked<UMaterialExpressionMaterialFunctionCall>(AddExpression(Fixture,UMaterialExpressionMaterialFunctionCall::StaticClass(),300,0));
    Call->SetMaterialFunction(PuddleMF);Call->UpdateFromFunctionResource(false);
    auto Const1=[&](float V){auto* C=CastChecked<UMaterialExpressionConstant>(AddExpression(Fixture,UMaterialExpressionConstant::StaticClass(),100,150));C->R=V;return C;};
    auto* ConstUV=CastChecked<UMaterialExpressionConstant2Vector>(AddExpression(Fixture,UMaterialExpressionConstant2Vector::StaticClass(),100,220));ConstUV->R=.5f;ConstUV->G=.5f;
    auto* ConstView=CastChecked<UMaterialExpressionConstant3Vector>(AddExpression(Fixture,UMaterialExpressionConstant3Vector::StaticClass(),100,300));ConstView->Constant=FLinearColor(0,0,1,0);
    auto SetCallInput=[&](const TCHAR* Name,UMaterialExpression* E){for(auto& FI:Call->FunctionInputs)if(FI.ExpressionInput&&FI.ExpressionInput->InputName==Name){FI.Input.Expression=E;break;}};
    SetCallInput(TEXT("HeightTex"),Texture(TEXT("FixtureHeight")));SetCallInput(TEXT("UV"),ConstUV);SetCallInput(TEXT("ViewTS"),ConstView);
    SetCallInput(TEXT("Amount"),Clamp);SetCallInput(TEXT("HeightRatio"),Const1(0.f));SetCallInput(TEXT("Region"),Const1(1.f));SetCallInput(TEXT("EdgeDepthNormalized"),Const1(.055f));
    auto* Water=CastChecked<UMaterialExpressionCustom>(AddExpression(Fixture,UMaterialExpressionCustom::StaticClass(),550,0));Water->OutputType=CMOT_Float3;
    Water->Code=TEXT("return float3(Surface.b,Surface.a,Amount);");
    Input(Water,TEXT("Surface"),Call);Input(Water,TEXT("Amount"),Clamp);UMaterialEditingLibrary::ConnectMaterialProperty(Water,TEXT(""),MP_EmissiveColor);
    Fixture->PostEditChange();if(auto* Resource=Fixture->GetMaterialResource(GMaxRHIShaderPlatform)){Resource->FinishCompilation();Check(Resource->GetCompileErrors().IsEmpty(),TEXT("GPU fixture compiles actual project shader"));for(const auto& Error:Resource->GetCompileErrors())Log+=Error+TEXT("\n");}else Check(false,TEXT("GPU fixture material resource exists"));FlushRenderingCommands();
    auto* MID=UMaterialInstanceDynamic::Create(Fixture,GetTransientPackage());TStrongObjectPtr<UMaterialInstanceDynamic> KeepMID(MID);MID->SetScalarParameterValue(TEXT("PuddleUVEnabled"),1);
    auto* RT=NewObject<UTextureRenderTarget2D>();TStrongObjectPtr<UTextureRenderTarget2D> KeepRT(RT);RT->RenderTargetFormat=RTF_RGBA16f;RT->ClearColor=FLinearColor::Black;RT->InitAutoFormat(1,1);RT->UpdateResourceImmediate(true);
    struct FCase{float Global,Cap;uint8 Mask,Height;bool UV;};
    const FCase Cases[]={{1,1,51,77,true},{1,1,255,77,true},{1,1,51,26,true},{1,.1f,51,26,true},{1,.8f,51,26,true},{.5f,1,51,0,true},{1,1,0,26,true},{1,1,51,77,false}};
    for(const auto& Case:Cases)
    {
        auto MakeTexture=[](uint8 Value){TArray<uint8> Pixels;Pixels.Init(Value,4);auto* T=UTexture2D::CreateTransient(2,2,PF_G8,NAME_None,MakeArrayView(Pixels));T->SRGB=false;T->NeverStream=true;T->AddressX=T->AddressY=TA_Clamp;T->UpdateResource();return T;};
        MID->SetTextureParameterValue(TEXT("PuddleRegionMask"),MakeTexture(Case.Mask));MID->SetTextureParameterValue(TEXT("FixtureHeight"),MakeTexture(Case.Height));MID->SetScalarParameterValue(TEXT("FixtureGlobal"),Case.Global);MID->SetScalarParameterValue(TEXT("FixtureCap"),Case.Cap);MID->SetScalarParameterValue(TEXT("PuddleUVEnabled"),Case.UV?1:0);
        UKismetRenderingLibrary::DrawMaterialToRenderTarget(GEditor->GetEditorWorldContext().World(),RT,MID);FlushRenderingCommands();TArray<FLinearColor> Pixels;FReadSurfaceDataFlags Flags(RCM_MinMax);Flags.SetLinearToGamma(false);bool Read=RT->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(Pixels,Flags);
        const float Local=FMath::Clamp(Case.Global*(Case.UV?Case.Mask/255.f:1.f),0.f,Case.Cap),Depth=FMath::Max(Local-Case.Height/255.f,0.f),T=FMath::Clamp(Depth/.055f,0.f,1.f),Coverage=T*T*(3-2*T);
        const FLinearColor Actual=Read && !Pixels.IsEmpty()?Pixels[0]:FLinearColor(-1,-1,-1);
        Check(Read && FMath::Abs(Actual.B-Local)<.006 && FMath::Abs(Actual.G-Depth)<.006 && FMath::Abs(Actual.R-Coverage)<.02,FString::Printf(TEXT("GPU mask=%.3f global=%.2f cap=%.2f height=%.3f uv=%d -> amount=%.4f depth=%.4f coverage=%.4f"),Case.Mask/255.f,Case.Global,Case.Cap,Case.Height/255.f,Case.UV,Actual.B,Actual.G,Actual.R));
    }
    return Log+FString::Printf(TEXT("%s UV depth %d checks failures=%d\n"),Failures?TEXT("FAIL"):TEXT("PASS"),Checks,Failures);
}
UMaterial* PuddleUV::OverlayMaterial()
{
    const TCHAR* Path=TEXT("/Game/RainyWeather/PuddleMasks/Editor/M_PuddleUVOverlay.M_PuddleUVOverlay");auto* M=LoadObject<UMaterial>(nullptr,Path);if(M)return M;
    M=NewObject<UMaterial>(CreatePackage(TEXT("/Game/RainyWeather/PuddleMasks/Editor/M_PuddleUVOverlay")),TEXT("M_PuddleUVOverlay"),RF_Public|RF_Standalone);
    M->BlendMode=BLEND_Translucent;M->SetShadingModel(MSM_Unlit);M->TwoSided=true;
    auto* C=CastChecked<UMaterialExpressionCustom>(AddExpression(M,UMaterialExpressionCustom::StaticClass(),0,0));C->Inputs.Reset();C->OutputType=CMOT_Float1;AddUVInputs(M,C,true);
    auto* Texture=CastChecked<UMaterialExpressionTextureObjectParameter>(AddExpression(M,UMaterialExpressionTextureObjectParameter::StaticClass(),-500,-100));Texture->ParameterName=TEXT("PuddleRegionMask");Texture->Texture=LoadObject<UTexture2D>(nullptr,TEXT("/Game/RainyWeather/Textures/Masks/T_PuddleMask_Black.T_PuddleMask_Black"));Texture->SamplerType=SAMPLERTYPE_LinearGrayscale;Texture->ExpressionGUID=FGuid::NewGuid();FCustomInput Input;Input.InputName=TEXT("Mask");Input.Input.Expression=Texture;C->Inputs.Add(Input);
    C->Code=TEXT("float v=0;{")+FString(SelectUV).Replace(TEXT("return 0;"),TEXT("return 0;")).Replace(TEXT("return saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);"),TEXT("v=saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);"))+TEXT("}return v*saturate(Strength);");
    auto* Black=CastChecked<UMaterialExpressionConstant3Vector>(AddExpression(M,UMaterialExpressionConstant3Vector::StaticClass(),0,-100));Black->Constant=FLinearColor::Black;
    UMaterialEditingLibrary::ConnectMaterialProperty(C,TEXT(""),MP_Opacity);UMaterialEditingLibrary::ConnectMaterialProperty(Black,TEXT(""),MP_EmissiveColor);
    M->PostEditChange();UMaterialEditingLibrary::RecompileMaterial(M);FAssetRegistryModule::AssetCreated(M);return Save(M)?M:nullptr;
}
