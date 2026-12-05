// Adapted workflow: HospitalMaterialTools 1.2.1 selection, source tracking and scoped transactions.
// Deliberate changes: never copy numeric/static parameters; no source-instance protection blanket;
// explicit preflight, channel contracts, generated-asset ownership and persistent restore.
#include "SurfaceMaterialEngine.h"
#include "MaterialBridgeCore.h"
#include "SurfaceMaterialSettings.h"
#include "TextureSourceIO.h"
#include "NormalHeightCore.h"
#include "NormalHeightNaming.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Engine/LevelStreaming.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "AssetCompilingManager.h"
#include "ShaderCompiler.h"
#include "RenderingThread.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Components/VolumetricCloudComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Self.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "UObject/SavePackage.h"
#include "LevelEditorViewport.h"
#include "UObject/UnrealType.h"
#include "MaterialDomain.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionOneMinus.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionTextureObject.h"
#include "Materials/MaterialFunction.h"
#include "Misc/EngineVersionComparison.h"
#include "Materials/MaterialExpressionStaticSwitchParameter.h"
#include "ScopedTransaction.h"
#include "Misc/ScopedSlowTask.h"
#include "Misc/SecureHash.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/FileManager.h"
#include "ObjectTools.h"

USurfaceMaterialSettings::USurfaceMaterialSettings()
{
    ParentMaterial=FSoftObjectPath(TEXT("/Game/RainyWeather/Materials/Master/M_Opaque.M_Opaque"));
}

namespace SMB
{
static constexpr int RoleCount=int(Role::Count);
static const TCHAR*Names[]={TEXT("底色"),TEXT("法线"),TEXT("粗糙度"),TEXT("金属度"),TEXT("AO"),TEXT("高度")};
static FString Normalize(FString s){s.ToLowerInline();s.ReplaceInline(TEXT(" "),TEXT(""));s.ReplaceInline(TEXT("_"),TEXT(""));s.ReplaceInline(TEXT("-"),TEXT(""));return s;}
static FString Meta(UObject*o,const TCHAR*key){return TATextureIO::Meta(o,key);}
static bool Owned(UObject*o){return Meta(o,TEXT("TA.MaterialBridge.Generated"))==TEXT("1");}
static bool IsDerivedFromMaterial(UMaterialInterface*candidate,UMaterialInterface*parent)
{
    // Same exact-parent-chain rule as the hospital converter, without flattening sibling templates.
    for(int depth=0;candidate&&depth<64;++depth){if(candidate==parent)return true;auto*i=Cast<UMaterialInstance>(candidate);candidate=i?i->Parent.Get():nullptr;}return false;
}
static FName Mapping(int role)
{
    const auto*s=GetDefault<USurfaceMaterialSettings>();
    const FName names[]={s->BaseColor,s->Normal,s->Roughness,s->Metallic,s->AO,s->Height};return names[role];
}
static FString JsonText(const TSharedRef<FJsonObject>&object){FString json;auto w=TJsonWriterFactory<>::Create(&json);FJsonSerializer::Serialize(object,w);return json;}
static bool WriteJson(const FString&file,const TSharedRef<FJsonObject>&object)
{
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(file),true);
    if(!FFileHelper::SaveStringToFile(JsonText(object),*(file+TEXT(".tmp")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))return false;
    return IFileManager::Get().Move(*file,*(file+TEXT(".tmp")),true,true);
}
static TSharedPtr<FJsonObject>ReadJson(const FString&file)
{
    FString text;TSharedPtr<FJsonObject>json;if(!FFileHelper::LoadFileToString(text,*file))return nullptr;
    auto r=TJsonReaderFactory<>::Create(text);if(!FJsonSerializer::Deserialize(r,json))return nullptr;return json;
}
FString TextureInput::Key()const
{
    auto*t=Texture.Get();return t?FString::Printf(TEXT("%s|%s|%d|%d|srgb=%d|compression=%d|decode=%d"),*t->GetPathName(),*TATextureIO::SourceId(t),Channel,int(Invert),int(t->SRGB),int(t->CompressionSettings),int(DecodeSRGB)):TEXT("default");
}
static FString TextureSignature(const Row&row){FString result;for(int r=0;r<RoleCount;++r)result+=row.Inputs[r].Key()+TEXT("|");return FMD5::HashAnsiString(*result);}
FString Configuration()
{
    const auto*s=GetDefault<USurfaceMaterialSettings>();FString key=s->ParentMaterial.ToString()+TEXT("|")+s->OutputFolder+TEXT("|")+s->PackedORM.ToString();
    for(int i=0;i<RoleCount;++i)key+=TEXT("|")+Mapping(i).ToString();return key;
}
static FString SourceSignature(UMaterialInterface*source)
{
    FString key=source->GetPathName();
    if(auto*i=Cast<UMaterialInstanceConstant>(source))key+=i->ParameterStateId.ToString();
    if(auto*m=source->GetMaterial())key+=m->StateId.ToString();
    TArray<FMaterialParameterInfo>infos;TArray<FGuid>ids;source->GetAllTextureParameterInfo(infos,ids);
    for(const auto&info:infos){UTexture*t=nullptr;if(source->GetTextureParameterValue(info,t)&&t){key+=info.Name.ToString()+t->GetPathName();if(auto*t2=Cast<UTexture2D>(t))key+=TATextureIO::SourceId(t2);}}
    return FMD5::HashAnsiString(*key);
}
static TArray<FString>Aliases(int role)
{
    switch(Role(role)){
    case Role::Color:return {TEXT("BaseColorTexture"),TEXT("AlbedoTexture"),TEXT("BaseColorTex"),TEXT("基础颜色贴图"),TEXT("颜色贴图"),TEXT("底色贴图"),TEXT("BaseColor"),TEXT("Albedo")};
    case Role::Normal:return {TEXT("NormalTexture"),TEXT("NormalTex"),TEXT("法线贴图"),TEXT("Normal")};
    case Role::Roughness:return {TEXT("RoughnessTexture"),TEXT("RoughnessTex"),TEXT("粗糙度贴图"),TEXT("Roughness")};
    case Role::Metallic:return {TEXT("MetallicTexture"),TEXT("MetalnessTexture"),TEXT("金属度贴图"),TEXT("Metallic")};
    case Role::AO:return {TEXT("AOTexture"),TEXT("AmbientOcclusionTexture"),TEXT("AO贴图"),TEXT("AO")};
    case Role::Height:return {TEXT("Height"),TEXT("HeightTex"),TEXT("HeightTexture"),TEXT("HeightMap"),TEXT("HeightMapTexture"),TEXT("Disp"),TEXT("DispTex"),TEXT("DispTexture"),TEXT("DispMap"),TEXT("Displace"),TEXT("DisplaceTex"),TEXT("DisplaceTexture"),TEXT("DisplaceMap"),TEXT("Displacement"),TEXT("DisplacementTex"),TEXT("DisplacementTexture"),TEXT("DisplacementMap"),TEXT("高度贴图"),TEXT("高度图")};
    default:return {};
    }
}
void DetectParameters(FString&report)
{
    auto*s=GetMutableDefault<USurfaceMaterialSettings>();auto*parent=Cast<UMaterialInterface>(s->ParentMaterial.TryLoad());
    if(!parent){report=TEXT("没有有效目标母材质。");return;}
    TArray<FMaterialParameterInfo>infos;TArray<FGuid>ids;parent->GetAllTextureParameterInfo(infos,ids);
    FName*fields[]={&s->BaseColor,&s->Normal,&s->Roughness,&s->Metallic,&s->AO,&s->Height};
    report=TEXT("目标纹理参数：\n");for(const auto&info:infos)report+=info.Name.ToString()+TEXT("\n");
    for(int role=0;role<RoleCount;++role){
        TSet<FName>matches;
        for(const auto&info:infos)if(info.Association==GlobalParameter){
            for(const auto&alias:Aliases(role))if(Normalize(info.Name.ToString())==Normalize(alias))matches.Add(info.Name);
        }
        if(matches.Num()==1)*fields[role]=*matches.CreateConstIterator();
        else{bool found=false;for(const auto&info:infos)if(info.Name==*fields[role]&&info.Association==GlobalParameter)found=true;if(!found)*fields[role]=NAME_None;}
    }
    s->SaveConfig();report+=TEXT("\n已识别唯一映射；空白项未猜测，可在面板填写实际参数名。\n");
}

using FunctionStack = TArray<UMaterialExpressionMaterialFunctionCall*>;

static bool ResolveFunctionInput(UMaterialExpressionFunctionInput* input, const FunctionStack& stack,
    FExpressionInput& binding, FunctionStack& ownerStack, FString& why)
{
    if (stack.IsEmpty())
    {
        why = TEXT("函数输入缺少调用上下文");
        return false;
    }
    const auto* connection = stack.Last()->FunctionInputs.FindByPredicate([input](const FFunctionExpressionInput& entry)
    {
        return entry.ExpressionInput == input || entry.ExpressionInputId == input->Id;
    });
    if (connection && connection->Input.Expression)
    {
        binding = connection->Input;
        ownerStack = stack;
        ownerStack.Pop();
        return true;
    }
    if (input->bUsePreviewValueAsDefault)
    {
        binding = input->Preview;
        ownerStack = stack;
        return true;
    }
    why = TEXT("函数必填输入未连接：") + input->InputName.ToString();
    return false;
}

static bool IsValueNode(UMaterialExpression* expression, const FunctionStack& stack, int depth = 0)
{
    if (depth > 64)
    {
        return false;
    }
    if (!expression || Cast<UMaterialExpressionConstant>(expression) || Cast<UMaterialExpressionConstant3Vector>(expression)
        || Cast<UMaterialExpressionScalarParameter>(expression) || Cast<UMaterialExpressionVectorParameter>(expression)
        || Cast<UMaterialExpressionCollectionParameter>(expression))
    {
        return true;
    }
    if (auto* input = Cast<UMaterialExpressionFunctionInput>(expression))
    {
        FExpressionInput binding;
        FunctionStack ownerStack;
        FString error;
        return ResolveFunctionInput(input, stack, binding, ownerStack, error)
            && IsValueNode(binding.GetTracedInput().Expression, ownerStack, depth + 1);
    }
    if (auto* multiply = Cast<UMaterialExpressionMultiply>(expression))
    {
        return IsValueNode(multiply->A.GetTracedInput().Expression, stack, depth + 1)
            && IsValueNode(multiply->B.GetTracedInput().Expression, stack, depth + 1);
    }
    if (auto* inverse = Cast<UMaterialExpressionOneMinus>(expression))
    {
        return IsValueNode(inverse->Input.GetTracedInput().Expression, stack, depth + 1);
    }
    return false;
}

static bool TraceTexture(UMaterialInterface*source,FExpressionInput input,TextureInput&out,FString&why,int depth=0,
    const FunctionStack& stack = {})
{
    if(depth>64){why=TEXT("表达式链过深");return false;}
    input=input.GetTracedInput();auto*e=input.Expression;
    if(!e)return true;
    if (input.Mask && int(input.MaskR) + int(input.MaskG) + int(input.MaskB) + int(input.MaskA) == 1 && out.Channel < 0)
    {
        out.Channel = input.MaskR ? 0 : input.MaskG ? 1 : input.MaskB ? 2 : 3;
    }
    if (auto* call = Cast<UMaterialExpressionMaterialFunctionCall>(e))
    {
        if (!Cast<UMaterialFunction>(call->MaterialFunction) || !call->FunctionOutputs.IsValidIndex(input.OutputIndex)
            || !call->FunctionOutputs[input.OutputIndex].ExpressionOutput)
        {
            why = TEXT("函数输出或参数实例不能唯一解析");
            return false;
        }
        FunctionStack nested = stack;
        nested.Add(call);
        return TraceTexture(source, call->FunctionOutputs[input.OutputIndex].ExpressionOutput->A, out, why, depth + 1, nested);
    }
    if (auto* functionInput = Cast<UMaterialExpressionFunctionInput>(e))
    {
        FExpressionInput binding;
        FunctionStack ownerStack;
        if (!ResolveFunctionInput(functionInput, stack, binding, ownerStack, why))
        {
            return false;
        }
        return TraceTexture(source, binding, out, why, depth + 1, ownerStack);
    }
    if (auto* blend = Cast<UMaterialExpressionLinearInterpolate>(e))
    {
        TextureInput first = out;
        TextureInput second = out;
        if (!TraceTexture(source, blend->A, first, why, depth + 1, stack)
            || !TraceTexture(source, blend->B, second, why, depth + 1, stack))
        {
            return false;
        }
        if (first.Texture.IsValid() && second.Texture.IsValid()
            && (first.Texture != second.Texture || first.Channel != second.Channel || first.Invert != second.Invert || first.DecodeSRGB != second.DecodeSRGB))
        {
            why = TEXT("混合分支含不同贴图或通道，不能唯一接入");
            return false;
        }
        out = first.Texture.IsValid() ? first : second;
        return true;
    }
    if(auto*mask=Cast<UMaterialExpressionComponentMask>(e)){
        int channels=int(mask->R)+int(mask->G)+int(mask->B)+int(mask->A);
        if(channels!=1){why=TEXT("多通道Mask无法按单标量唯一解释");return false;}
        out.Channel=mask->R?0:mask->G?1:mask->B?2:3;
        return TraceTexture(source,mask->Input,out,why,depth+1,stack);
    }
    if(auto*one=Cast<UMaterialExpressionOneMinus>(e)){out.Invert=!out.Invert;return TraceTexture(source,one->Input,out,why,depth+1,stack);}
    if(auto*mul=Cast<UMaterialExpressionMultiply>(e)){
        if(IsValueNode(mul->A.GetTracedInput().Expression,stack))return TraceTexture(source,mul->B,out,why,depth+1,stack);
        if(IsValueNode(mul->B.GetTracedInput().Expression,stack))return TraceTexture(source,mul->A,out,why,depth+1,stack);
        why=TEXT("纹理与纹理相乘，不能只传一张图保持语义");return false;
    }
    if(auto*sw=Cast<UMaterialExpressionStaticSwitchParameter>(e)){
        bool value=sw->DefaultValue;FGuid id;source->GetStaticSwitchParameterValue(FMaterialParameterInfo(sw->ParameterName),value,id);
        return TraceTexture(source,value?sw->A:sw->B,out,why,depth+1,stack);
    }
    if(auto*sample=Cast<UMaterialExpressionTextureSample>(e)){
        UTexture*texture=sample->Texture;
        if(auto*parameter=Cast<UMaterialExpressionTextureSampleParameter>(sample))source->GetTextureParameterValue(FMaterialParameterInfo(parameter->ParameterName),texture);
        if(sample->TextureObject.Expression){
            TextureInput object;FString error;if(!TraceTexture(source,sample->TextureObject,object,error,depth+1,stack)){why=error;return false;}texture=object.Texture.Get();
        }
        out.Texture=Cast<UTexture2D>(texture);
        out.DecodeSRGB=texture && texture->SRGB && sample->SamplerType==SAMPLERTYPE_Color;
        if(texture&&!out.Texture.IsValid()){why=TEXT("非普通Texture2D");return false;}
        if(out.Channel<0){
            int count=int(input.MaskR)+int(input.MaskG)+int(input.MaskB)+int(input.MaskA);
            if(input.Mask&&count==1)out.Channel=input.MaskR?0:input.MaskG?1:input.MaskB?2:3;
            else if(input.OutputIndex>=1&&input.OutputIndex<=4)out.Channel=input.OutputIndex-1;
        }
        return true;
    }
    if (auto* object = Cast<UMaterialExpressionTextureObject>(e))
    {
        out.Texture = Cast<UTexture2D>(object->Texture);
        if (object->Texture && !out.Texture.IsValid())
        {
            why = TEXT("非普通Texture2D");
            return false;
        }
        return true;
    }
    if(IsValueNode(e,stack))return true;
    why=TEXT("包含未支持的函数、混合或节点：")+e->GetClass()->GetName();return false;
}
static UTexture2D*GeneratedHeight(UTexture2D*normal,FString&note)
{
    auto registry=ReadJson(FPaths::ProjectSavedDir()/TEXT("TA_Tools/NormalHeight/Registry.json"));
    if(!registry)return nullptr;
    const TSharedPtr<FJsonObject>*entry=nullptr;
    if(!registry->TryGetObjectField(normal->GetPathName(),entry)||!entry||!entry->IsValid())return nullptr;
    FString id,path;(*entry)->TryGetStringField(TEXT("source_id"),id);(*entry)->TryGetStringField(TEXT("height"),path);
    if(id!=TATextureIO::SourceId(normal)){note+=TEXT("生成高度来源已变化，未采用；");return nullptr;}
    auto*height=LoadObject<UTexture2D>(nullptr,*path);
    if(height&&Meta(height,TEXT("TA.NormalHeight.SourceNormal"))==normal->GetPathName()&&Meta(height,TEXT("TA.NormalHeight.SourceId"))==id&&Meta(height,TEXT("TA.NormalHeight.OutputSourceId"))==height->Source.GetId().ToString()){
        note+=TEXT("精确匹配法线生成的相对高度；");return height;
    }return nullptr;
}
static void RegisterGeneratedHeight(UTexture2D*normal,UTexture2D*height,const FString&recipe)
{
    const FString file=FPaths::ProjectSavedDir()/TEXT("TA_Tools/NormalHeight/Registry.json");
    TSharedPtr<FJsonObject>root=ReadJson(file);
    if(!root)root=MakeShared<FJsonObject>();
    auto entry=MakeShared<FJsonObject>();
    entry->SetStringField(TEXT("height"),height->GetPathName());
    entry->SetStringField(TEXT("source_id"),TATextureIO::SourceId(normal));
    entry->SetStringField(TEXT("recipe"),recipe);
    root->SetObjectField(normal->GetPathName(),entry);
    WriteJson(file,root.ToSharedRef());
}
static UTexture2D*AutoGenerateHeightFromNormal(UTexture2D*normal,TMap<UTexture2D*,UTexture2D*>&cache,int&newGeneratedCount,FString&error)
{
    if(!normal)return nullptr;
    if(UTexture2D**cached=cache.Find(normal))return *cached;
    FString dummyNote;
    if(UTexture2D*existingReg=GeneratedHeight(normal,dummyNote)){
        cache.Add(normal,existingReg);
        return existingReg;
    }
    if(normal->CompressionSettings!=TC_Normalmap||normal->SRGB||normal->GetName().Contains(TEXT("world"),ESearchCase::IgnoreCase)||normal->GetName().EndsWith(TEXT("_WS"))||Meta(normal,TEXT("NormalSpace"))==TEXT("World")){
        error=TEXT("法线贴图不是切线空间Normalmap，无法自动生成高度图");
        return nullptr;
    }
    const auto*s=GetDefault<USurfaceMaterialSettings>();
    FString folder=FPackageName::GetLongPackagePath(normal->GetOutermost()->GetName());
    if(!folder.StartsWith(TEXT("/Game/"))&&folder!=TEXT("/Game")){
        folder=s->OutputFolder/TEXT("GeneratedHeights");
    }
    const std::string sourceName=TCHAR_TO_UTF8(*normal->GetName());
    FString name=ObjectTools::SanitizeObjectName(UTF8_TO_TCHAR(TANormalHeight::HeightAssetName(sourceName).c_str()));
    FString package=folder/name;
    FString objectPath=package+TEXT(".")+name;
    const FString sourceId=TATextureIO::SourceId(normal);
    if(UTexture2D*existing=LoadObject<UTexture2D>(nullptr,*objectPath,nullptr,LOAD_NoWarn)){
        if(Meta(existing,TEXT("TA.NormalHeight.SourceNormal"))==normal->GetPathName()&&Meta(existing,TEXT("TA.NormalHeight.SourceId"))==sourceId){
            RegisterGeneratedHeight(normal,existing,Meta(existing,TEXT("TA.NormalHeight.Recipe")));
            cache.Add(normal,existing);
            return existing;
        }
        // Avoid overwriting unrelated user asset with same name
        name+=TEXT("_AutoDisp_")+FMD5::HashAnsiString(*(normal->GetPathName()+sourceId)).Left(8);
        package=folder/name;
        objectPath=package+TEXT(".")+name;
        if(UTexture2D*existingAuto=LoadObject<UTexture2D>(nullptr,*objectPath,nullptr,LOAD_NoWarn)){
            if(Meta(existingAuto,TEXT("TA.NormalHeight.SourceNormal"))==normal->GetPathName()&&Meta(existingAuto,TEXT("TA.NormalHeight.SourceId"))==sourceId){
                RegisterGeneratedHeight(normal,existingAuto,Meta(existingAuto,TEXT("TA.NormalHeight.Recipe")));
                cache.Add(normal,existingAuto);
                return existingAuto;
            }
        }
    }
    FImage image;
    if(!TATextureIO::Read(normal,image,error))return nullptr;
    if(image.SizeX<2||image.SizeY<2){error=TEXT("法线贴图尺寸小于2x2");return nullptr;}
    const int maxDim=FMath::Clamp(s->AutoHeightMaxDimension,64,512);
    const int maxSide=FMath::Max(image.SizeX,image.SizeY);
    const float scale=FMath::Min(1.0f,float(maxDim)/float(maxSide));
    const int w=FMath::Max(2,FMath::RoundToInt(image.SizeX*scale));
    const int h=FMath::Max(2,FMath::RoundToInt(image.SizeY*scale));
    FImage resized;
    image.ResizeTo(resized,w,h,ERawImageFormat::RGBA32F,EGammaSpace::Linear);
    std::vector<TANormalHeight::Normal>normals(size_t(w)*h);
    auto pixels=resized.AsRGBA32F();
    for(int64 i=0;i<pixels.Num();++i){
        const auto&c=pixels[i];
        normals[size_t(i)]=TANormalHeight::Decode(c.R,c.G,c.B,false);
    }
    TANormalHeight::Options opts;
    opts.tileable=true;
    opts.strength=1.0f;
    opts.invert=false;
    const auto check=TANormalHeight::DetectGreenConvention(w,h,normals,opts.tileable);
    const bool flip=check.confident?check.detectedOpenGL:bool(normal->bFlipGreenChannel);
    if(flip){for(auto&n:normals)n.y=-n.y;}
    const auto res=TANormalHeight::Integrate(w,h,normals,opts);
    if(!res.error.empty()||!res.converged){
        error=FString(TEXT("法线积分高度未收敛："))+UTF8_TO_TCHAR(res.error.c_str());
        return nullptr;
    }
    const FString recipe=FString::Printf(TEXT("v3-dx-curl-auto|%s|%s|%d|%d|1|1|0|flip=%d"),*normal->GetPathName(),*sourceId,w,h,int(flip));
    UTexture2D*height=TATextureIO::NewG16(package,res.width,res.height,res.pixels.data(),true,error);
    if(!height)return nullptr;
    TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.SourceNormal"),normal->GetPathName());
    TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.SourceId"),sourceId);
    TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.Recipe"),recipe);
    TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.Kind"),TEXT("RelativeApproximation"));
    TATextureIO::SetMeta(height,TEXT("TA.NormalHeight.OutputSourceId"),height->Source.GetId().ToString());
    if(!TATextureIO::SaveAsset(height,error))return nullptr;
    RegisterGeneratedHeight(normal,height,recipe);
    cache.Add(normal,height);
    ++newGeneratedCount;
    return height;
}
static bool IsConstantScalarEndpoint(UTexture2D* texture, int channel)
{
    FImage image;
    FString error;
    if (!TATextureIO::Read(texture, image, error))
    {
        return false;
    }
    const auto pixels = image.AsRGBA32F();
    if (pixels.IsEmpty())
    {
        return false;
    }
    const auto component = [channel](const FLinearColor& color)
    {
        return channel == 1 ? color.G : channel == 2 ? color.B : channel == 3 ? color.A : color.R;
    };
    const float value = component(pixels[0]);
    if (value != 0.0f && value != 1.0f)
    {
        return false;
    }
    for (const FLinearColor& pixel : pixels)
    {
        if (component(pixel) != value)
        {
            return false;
        }
    }
    return true;
}

static bool HasHeightTextureToken(const FString& name)
{
    FString normalized = name.ToLower();
    normalized.ReplaceInline(TEXT("-"), TEXT("_"));
    TArray<FString> tokens;
    normalized.ParseIntoArray(tokens, TEXT("_"), true);
    for (const FString& token : tokens)
    {
        if (token == TEXT("height") || token == TEXT("heightmap") || token == TEXT("disp")
            || token == TEXT("displace") || token == TEXT("displacement"))
        {
            return true;
        }
    }
    return false;
}

static void FindSiblingHeights(const Row& row, TSet<UTexture2D*>& heights)
{
    TMap<FName, TSet<FName>> candidatesByFolder;
    for (Role role : {Role::Normal, Role::Color})
    {
        const UTexture2D* anchor = row.Inputs[int(role)].Texture.Get();
        if (!anchor)
        {
            continue;
        }
        const FName folder(*FPackageName::GetLongPackagePath(anchor->GetOutermost()->GetName()));
        const std::string sourceName = TCHAR_TO_UTF8(*anchor->GetName());
        for (const auto& candidate : TAMaterialBridge::HeightSiblingCandidates(sourceName))
        {
            candidatesByFolder.FindOrAdd(folder).Add(FName(UTF8_TO_TCHAR(candidate.c_str())));
        }
    }
    auto& registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    for (const auto& entry : candidatesByFolder)
    {
        FARFilter filter;
        filter.PackagePaths.Add(entry.Key);
        filter.ClassPaths.Add(UTexture2D::StaticClass()->GetClassPathName());
        filter.bRecursivePaths = false;
        TArray<FAssetData> assets;
        registry.GetAssets(filter, assets);
        for (const FAssetData& asset : assets)
        {
            if (entry.Value.Contains(asset.AssetName))
            {
                if (auto* texture = Cast<UTexture2D>(asset.GetAsset()))
                {
                    heights.Add(texture);
                }
            }
        }
    }
}

static bool IsLikelyMetallicSource(UMaterialInterface*source)
{
    if(!source)return false;
    const FString sName=source->GetName().ToLower();
    static const TCHAR*kMetalWords[]={TEXT("metal"),TEXT("iron"),TEXT("steel"),TEXT("gold"),TEXT("copper"),TEXT("bronze"),TEXT("brass"),TEXT("sword"),TEXT("katana"),TEXT("armor"),TEXT("coin"),TEXT("lock"),TEXT("chain"),TEXT("blade"),TEXT("weapon"),TEXT("bell")};
    for(const TCHAR*w:kMetalWords){
        if(sName.Contains(w))return true;
    }
    TArray<FMaterialParameterInfo>sInfos;TArray<FGuid>sIds;
    source->GetAllScalarParameterInfo(sInfos,sIds);
    for(const auto&info:sInfos){
        const FString pName=Normalize(info.Name.ToString());
        if(pName==TEXT("metallic")||pName==TEXT("metalness")||pName==TEXT("metallicintensity")){
            float val=0.0f;
            if(source->GetScalarParameterValue(info,val,true)&&val>0.05f){
                return true;
            }
        }
    }
    return false;
}

static bool ExtractFromParametersFallback(UMaterialInterface*source,Row&row)
{
    TArray<FMaterialParameterInfo>infos;TArray<FGuid>ids;
    source->GetAllTextureParameterInfo(infos,ids);
    const bool bAllowOrmMetallic=IsLikelyMetallicSource(source);
    auto assignIfEmpty=[&](Role r,UTexture2D*tex,int ch){
        int idx=int(r);
        if(!row.Inputs[idx].Texture.IsValid()&&tex){
            row.Inputs[idx].Texture=tex;
            row.Inputs[idx].Channel=ch;
            row.Inputs[idx].Invert=false;
            row.Inputs[idx].DecodeSRGB=(idx>=2&&tex->SRGB);
        }
    };
    // Pass 1: Explicit instance overrides first, then fallback to parent default textures
    for(int pass=0;pass<2;++pass){
        const bool bOnlyOverrides=(pass==0&&source->IsA<UMaterialInstance>());
        for(const auto&info:infos){
            if(info.Association!=GlobalParameter)continue;
            UTexture*rawTex=nullptr;
            if(!source->GetTextureParameterValue(info,rawTex,bOnlyOverrides)||!rawTex)continue;
            UTexture2D*tex=Cast<UTexture2D>(rawTex);
            if(!tex)continue;
            const FString pName=Normalize(info.Name.ToString());
            const FString tName=tex->GetName().ToLower();
            // Skip macro/grunge/rainleak/tint utility masks from overriding primary surface textures
            if(pName.Contains(TEXT("grunge"))||pName.Contains(TEXT("macro"))||pName.Contains(TEXT("rain"))||pName.Contains(TEXT("tint"))||pName.Contains(TEXT("detail"))||pName.Contains(TEXT("variation"))||pName.Contains(TEXT("splatter")))continue;
            if(tName.Contains(TEXT("grunge"))||tName.Contains(TEXT("rainleak"))||tName.Contains(TEXT("tintmask"))||tName.Contains(TEXT("splatter"))||tName.Contains(TEXT("windnoise")))continue;

            if(tex->CompressionSettings==TC_Normalmap&&(pName.Contains(TEXT("normal"))||pName==TEXT("nor")||tName.EndsWith(TEXT("_normal"))||tName.EndsWith(TEXT("_nor"))||tName.Contains(TEXT("_nor_")))){
                assignIfEmpty(Role::Normal,tex,-1);
            }else if(pName.Contains(TEXT("orm"))||tName.EndsWith(TEXT("_orm"))||tName.Contains(TEXT("_orm_"))||pName.Contains(TEXT("arm"))||tName.EndsWith(TEXT("_arm"))){
                assignIfEmpty(Role::AO,tex,0);
                assignIfEmpty(Role::Roughness,tex,1);
                if(bAllowOrmMetallic){
                    assignIfEmpty(Role::Metallic,tex,2);
                }
            }else if(pName.Contains(TEXT("basecolor"))||pName.Contains(TEXT("albedo"))||pName.Contains(TEXT("diffuse"))||pName==TEXT("color")||pName==TEXT("base")||tName.EndsWith(TEXT("_basecolor"))||tName.EndsWith(TEXT("_albedo"))||tName.EndsWith(TEXT("_diff"))||tName.EndsWith(TEXT("_bc"))){
                if(tex->CompressionSettings!=TC_Normalmap){
                    assignIfEmpty(Role::Color,tex,-1);
                }
            }else if(pName.Contains(TEXT("roughness"))||pName==TEXT("rough")||tName.EndsWith(TEXT("_roughness"))||tName.EndsWith(TEXT("_rough"))){
                assignIfEmpty(Role::Roughness,tex,0);
            }else if(pName.Contains(TEXT("metallic"))||pName.Contains(TEXT("metalness"))||tName.EndsWith(TEXT("_metallic"))||tName.EndsWith(TEXT("_metal"))){
                if(bAllowOrmMetallic){
                    assignIfEmpty(Role::Metallic,tex,0);
                }
            }
        }
        if(row.Inputs[int(Role::Color)].Texture.IsValid()&&row.Inputs[int(Role::Normal)].Texture.IsValid()&&row.Inputs[int(Role::Roughness)].Texture.IsValid())break;
    }
    return row.Inputs[int(Role::Color)].Texture.IsValid()||row.Inputs[int(Role::Normal)].Texture.IsValid();
}

static bool IsFoliageLeafOrNonSolidSurface(UMaterialInterface*source)
{
    if(!source)return true;
    const FString name=source->GetName().ToLower();
    const FString path=source->GetPathName().ToLower();
    // Keep tree trunks (_tr_, trunk, bark) eligible, but skip leaf cards, pine needle cards, clouds, birds, water, decals
    if(name.Contains(TEXT("_tr_"))||name.Contains(TEXT("trunk"))||name.Contains(TEXT("bark")))return false;
    static const TCHAR*kSkipTokens[]={TEXT("_fo_"),TEXT("leaf"),TEXT("leaves"),TEXT("pine_01"),TEXT("bush_fo"),TEXT("cloud"),TEXT("bird"),TEXT("rapids"),TEXT("ocean"),TEXT("water"),TEXT("glass"),TEXT("decal")};
    for(const TCHAR*tok:kSkipTokens){
        if(name.Contains(tok)||path.Contains(tok))return true;
    }
    return false;
}

static bool Extract(Row&row)
{
    auto*source=row.Source.Get();auto*material=source->GetMaterial();
    const bool bSolidBlend=source&&(source->GetBlendMode()==BLEND_Opaque||source->GetBlendMode()==BLEND_Masked);
    const FMaterialShadingModelField sm=source?source->GetShadingModels():FMaterialShadingModelField();
    const bool bSupportedShading=sm.HasShadingModel(MSM_DefaultLit)||sm.HasShadingModel(MSM_Subsurface)||sm.HasShadingModel(MSM_TwoSidedFoliage);
    if(!material||material->MaterialDomain!=MD_Surface||!bSolidBlend||!bSupportedShading||IsFoliageLeafOrNonSolidSurface(source)){row.Reason=TEXT("跳过：非普通不透明Default Lit表面（或为树叶/水体/云层）");return false;}
    const EMaterialProperty properties[]={MP_BaseColor,MP_Normal,MP_Roughness,MP_Metallic,MP_AmbientOcclusion};
    bool bTracedCleanly=!material->bUseMaterialAttributes;
    if(bTracedCleanly){
        for(int r=0;r<5;++r){
            auto*input=material->GetExpressionInputForProperty(properties[r]);FString error;
            if(input&&!TraceTexture(source,*input,row.Inputs[r],error)){
                bTracedCleanly=false;
                break;
            }
            if(r>=2&&row.Inputs[r].Texture.IsValid()&&row.Inputs[r].Channel<0)row.Inputs[r].Channel=0;
            if(r<2&&(row.Inputs[r].Channel>=0||row.Inputs[r].Invert)){
                bTracedCleanly=false;
                break;
            }
        }
    }
    if(!bTracedCleanly){
        for(int r=0;r<5;++r)row.Inputs[r]=TextureInput();
        if(!ExtractFromParametersFallback(source,row)){
            row.Reason=TEXT("跳过：含复杂节点或MaterialAttributes，且未能从实例参数匹配到主贴图");
            return false;
        }
        row.Reason+=TEXT("按材质实例参数与ORM通道提取；");
    }
    // Instance overrides are explicit. Shared base-material defaults are fallback only.
    TArray<FMaterialParameterInfo> infos;
    TArray<FGuid> ids;
    source->GetAllTextureParameterInfo(infos, ids);
    TSet<UTexture2D*> heights;
    TSet<UTexture2D*> inheritedHeights;
    for (const auto& info : infos)
    {
        if (info.Association != GlobalParameter)
        {
            continue;
        }
        bool match = false;
        for (const auto& alias : Aliases(int(Role::Height)))
        {
            match |= Normalize(info.Name.ToString()) == Normalize(alias);
        }
        if (!match)
        {
            continue;
        }
        UTexture* texture = nullptr;
        if (source->GetTextureParameterValue(info, texture, source->IsA<UMaterialInstance>()))
        {
            if (auto* height = Cast<UTexture2D>(texture))
            {
                heights.Add(height);
            }
        }
        else if (source->GetTextureParameterValue(info, texture))
        {
            if (auto* height = Cast<UTexture2D>(texture))
            {
                inheritedHeights.Add(height);
            }
        }
    }
    if (heights.IsEmpty())
    {
        if (auto* normal = row.Inputs[int(Role::Normal)].Texture.Get())
        {
            if (auto* generated = GeneratedHeight(normal, row.Reason))
            {
                heights.Add(generated);
                row.Reason += TEXT("按源法线的高度生成记录匹配；");
            }
        }
    }
    if (heights.IsEmpty())
    {
        FindSiblingHeights(row, heights);
        if (heights.Num() == 1)
        {
            row.Reason += TEXT("按源贴图同目录及完整资源名匹配高度图；");
        }
    }
    if (heights.IsEmpty())
    {
        heights = inheritedHeights;
    }
    if (heights.IsEmpty())
    {
        TArray<UTexture*> usedTextures;
#if UE_VERSION_NEWER_THAN(5, 7, 0)
        source->GetUsedTextures(usedTextures);
#else
        source->GetUsedTextures(usedTextures, EMaterialQualityLevel::High, true, ERHIFeatureLevel::SM5, true);
#endif
        for (UTexture* texture : usedTextures)
        {
            if (auto* texture2D = Cast<UTexture2D>(texture))
            {
                if (HasHeightTextureToken(texture2D->GetName()))
                {
                    heights.Add(texture2D);
                }
            }
        }
    }
    if (heights.Num() > 1)
    {
        row.Reason = TEXT("多个高度候选，请明确源材质的高度参数：");
        for (const UTexture2D* height : heights)
        {
            row.Reason += height->GetPathName() + TEXT("；");
        }
        return false;
    }
    if (heights.Num() == 1)
    {
        row.Inputs[int(Role::Height)].Texture = *heights.CreateConstIterator();
    }
    if(auto*normal=row.Inputs[int(Role::Normal)].Texture.Get()){
        if(normal->SRGB||normal->CompressionSettings!=TC_Normalmap){row.Reason=TEXT("法线输入并非sRGB关闭的Normalmap，未改变源纹理导入设置");return false;}
        if(!row.Inputs[int(Role::Height)].Texture.IsValid()&&GetDefault<USurfaceMaterialSettings>()->bAutoGenerateMissingHeight&&!Mapping(int(Role::Height)).IsNone()&&!normal->GetName().Contains(TEXT("world"),ESearchCase::IgnoreCase)&&!normal->GetName().EndsWith(TEXT("_WS"))&&Meta(normal,TEXT("NormalSpace"))!=TEXT("World")){
            row.bNeedsAutoHeight=true;
            row.Reason+=TEXT("缺少现成高度图，执行转换时将自动从法线生成高度图；");
        }
    }
    for(int r=2;r<RoleCount;++r){
        auto*t=row.Inputs[r].Texture.Get();
        if(t&&t->SRGB){
            if (row.Inputs[r].DecodeSRGB || row.Inputs[r].Channel == 3)
            {
                row.Reason += FString(Names[r]) + TEXT("按源Color采样语义生成线性数据副本；");
            }
            else if (IsConstantScalarEndpoint(t, row.Inputs[r].Channel))
            {
                row.Reason += FString(Names[r]) + TEXT("采用恒定黑白端点，按线性数据提取；");
            }
            else
            {
                row.Reason += FString(Names[r])+TEXT("数据图开启sRGB且源采样器语义不匹配，请检查纹理sRGB和源采样器设置；");return false;
            }
        }
        if(t&&row.Inputs[r].Channel<0)row.Inputs[r].Channel=0;
    }
    bool any=false;for(int r=0;r<RoleCount;++r)any|=row.Inputs[r].Texture.IsValid();
    if(!any)row.Reason+=TEXT("全部贴图缺少，将创建继承母材质默认纹理的实例，外观可能改变；");
    row.Reason+=TEXT("仅迁移贴图；源颜色倍率/数值、UV变换和特殊效果不复制。缺图项继承目标默认。");
    return true;
}
static UMaterialInterface*Original(UMaterialInterface*source)
{
    while(auto*mid=Cast<UMaterialInstanceDynamic>(source)){
        if(!mid->Parent)break;
        source=mid->Parent;
    }
    if(Owned(source))return LoadObject<UMaterialInterface>(nullptr,*Meta(source,TEXT("TA.MaterialBridge.Source")));
    return source;
}
static void AddRow(Plan&plan,UStaticMesh*mesh,UStaticMeshComponent*component,int slot,TMap<UMaterialInterface*,Row>*sourceCache=nullptr)
{
    Row row;row.Mesh=mesh;row.Component=component;row.Slot=slot;
    if(!component&&!mesh->GetPathName().StartsWith(TEXT("/Game/"))){row.Reason=TEXT("资产不在/Game下；不修改引擎或插件网格，若要覆盖请只选关卡Actor。");plan.Rows.Add(row);return;}
    row.SlotName=mesh->GetStaticMaterials().IsValidIndex(slot)?mesh->GetStaticMaterials()[slot].MaterialSlotName.ToString():FString::FromInt(slot);
    row.HadOverride=component&&component->OverrideMaterials.IsValidIndex(slot)&&component->OverrideMaterials[slot]!=nullptr;
    row.Before=component?component->GetMaterial(slot):mesh->GetMaterial(slot);
    row.Source=Original(row.Before.Get());
    if(!row.Source.IsValid()){row.Reason=TEXT("源材质为空或原始来源丢失");plan.Rows.Add(row);return;}
    if(IsDerivedFromMaterial(row.Source.Get(),plan.Parent.Get())){
        // A user-created instance of the target parent already satisfies parent assignment. Leave manual parameters alone.
        if(!Owned(row.Before.Get())){row.Reason=TEXT("已使用目标母材质体系，保留人工实例与参数");plan.Rows.Add(row);return;}
    }
    if(sourceCache){
        if(const Row*cached=sourceCache->Find(row.Source.Get())){
            row.SourceSignature=cached->SourceSignature;
            row.Eligible=cached->Eligible;
            row.bNeedsAutoHeight=cached->bNeedsAutoHeight;
            row.Reason=cached->Reason;
            for(int r=0;r<RoleCount;++r)row.Inputs[r]=cached->Inputs[r];
            row.TextureSignature=cached->TextureSignature;
            if(row.Eligible)++plan.EligibleCount;
            plan.Rows.Add(row);
            return;
        }
    }
    row.SourceSignature=SourceSignature(row.Source.Get());row.Eligible=Extract(row);row.TextureSignature=TextureSignature(row);
    if(sourceCache)sourceCache->Add(row.Source.Get(),row);
    if(row.Eligible)++plan.EligibleCount;plan.Rows.Add(row);
}

Plan Preflight(bool bForceEntireLevel)
{
    Plan plan;auto*s=GetDefault<USurfaceMaterialSettings>();plan.Configuration=Configuration();plan.Parent=Cast<UMaterialInterface>(s->ParentMaterial.TryLoad());
    if(!plan.Parent.IsValid()){plan.Report=TEXT("请选择有效目标母材质。");return plan;}
    if(!s->OutputFolder.StartsWith(TEXT("/Game/"))||!FPackageName::IsValidLongPackageName(s->OutputFolder)){plan.Report=TEXT("输出必须是/Game下的有效目录。");return plan;}
    if(plan.Parent->GetBlendMode()!=BLEND_Opaque||!plan.Parent->GetShadingModels().HasOnlyShadingModel(MSM_DefaultLit)){plan.Report=TEXT("本版目标要求普通不透明Default Lit母材质。");return plan;}
    TArray<FMaterialParameterInfo>infos;TArray<FGuid>ids;plan.Parent->GetAllTextureParameterInfo(infos,ids);
    TSet<FName>names;for(const auto&info:infos)if(info.Association==GlobalParameter)names.Add(info.Name);
    bool bNeedsAutoDetect=false;
    for(int r=0;r<RoleCount;++r){auto name=Mapping(r);if(!name.IsNone()&&!names.Contains(name)){bNeedsAutoDetect=true;break;}}
    if(bNeedsAutoDetect){
        FString detectNote;
        DetectParameters(detectNote);
        plan.Configuration=Configuration();
    }
    int mapped=0;TSet<FName>used;
    for(int r=0;r<RoleCount;++r){auto name=Mapping(r);if(name.IsNone())continue;
        if(!names.Contains(name)||used.Contains(name)){plan.Report=TEXT("参数不存在或重复映射：")+name.ToString();return plan;}used.Add(name);++mapped;
    }
    if(!s->PackedORM.IsNone()){
        if(!names.Contains(s->PackedORM)||used.Contains(s->PackedORM)||!s->Roughness.IsNone()||!s->Metallic.IsNone()||!s->AO.IsNone()){plan.Report=TEXT("PackedORM必须是独立有效参数；使用打包输出时将独立Roughness/Metallic/AO映射留空。");return plan;}++mapped;
    }
    if(mapped==0){plan.Report=TEXT("没有任何纹理参数映射；请先识别或手动设置。");return plan;}
    plan.Report=TEXT("只读预检；尚未改材质槽。\n目标：")+plan.Parent->GetPathName()+TEXT("\n");
    TArray<FMaterialParameterInfo>switches;plan.Parent->GetAllStaticSwitchParameterInfo(switches,ids);
    for(const auto&info:switches){bool value=false;FGuid guid;if(plan.Parent->GetStaticSwitchParameterValue(info,value,guid))plan.Report+=FString::Printf(TEXT("继承静态开关 %s=%d%s\n"),*info.Name.ToString(),int(value),value?TEXT(""):TEXT("（请确认未屏蔽贴图，插件不改开关）"));}
    TSet<UStaticMesh*>meshes;
    TMap<UMaterialInterface*,Row>sourceExtractCache;
    if(!bForceEntireLevel){
        auto&browser=FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser")).Get();TArray<FAssetData>assets;browser.GetSelectedAssets(assets);
        for(const auto&a:assets)if(auto*mesh=Cast<UStaticMesh>(a.GetAsset()))meshes.Add(mesh);
        TArray<FString>folders;browser.GetSelectedFolders(folders);TArray<FString>pathFolders;browser.GetSelectedPathViewFolders(pathFolders);folders.Append(pathFolders);
        auto&registry=FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
        for(const auto&folder:folders){
            if(!folder.StartsWith(TEXT("/Game/"))&&folder!=TEXT("/Game"))continue;
            FARFilter filter;filter.PackagePaths.Add(FName(folder));filter.ClassPaths.Add(UStaticMesh::StaticClass()->GetClassPathName());filter.bRecursivePaths=true;
            TArray<FAssetData>found;registry.GetAssets(filter,found);for(const auto&a:found)if(auto*mesh=Cast<UStaticMesh>(a.GetAsset()))meshes.Add(mesh);
        }
        for(auto*mesh:meshes)for(int slot=0;slot<mesh->GetStaticMaterials().Num();++slot)AddRow(plan,mesh,nullptr,slot,&sourceExtractCache);
    }
    if(GEditor){
        TSet<UStaticMeshComponent*>components;
        if(!bForceEntireLevel){
            for(FSelectionIterator it(*GEditor->GetSelectedActors());it;++it)if(auto*actor=Cast<AActor>(*it)){
                TInlineComponentArray<UStaticMeshComponent*>found;actor->GetComponents(found);
                for(auto*component:found)if(component->GetStaticMesh()&&!meshes.Contains(component->GetStaticMesh()))components.Add(component);
            }
        }
        if(bForceEntireLevel||(meshes.IsEmpty()&&components.IsEmpty()&&s->bScanEntireLevelWhenNoSelection)){
            if(UWorld*world=GEditor->GetEditorWorldContext().World()){
                for(ULevelStreaming*streamingLevel:world->GetStreamingLevels()){
                    if(streamingLevel){
                        streamingLevel->SetShouldBeLoaded(true);
                        streamingLevel->SetShouldBeVisible(true);
                    }
                }
                world->FlushLevelStreaming();
                for(TActorIterator<AActor>it(world);it;++it){
                    AActor*actor=*it;
                    if(!IsValid(actor)||actor->IsTemplate())continue;
                    TInlineComponentArray<UStaticMeshComponent*>found;actor->GetComponents(found);
                    for(auto*component:found){
                        if(IsValid(component)&&!component->IsVisualizationComponent()&&component->GetStaticMesh()&&!meshes.Contains(component->GetStaticMesh())){
                            components.Add(component);
                        }
                    }
                }
                plan.Report+=FString::Printf(TEXT("扫描范围：当前打开关卡全场景（收集到 %d 个静态网格组件，共 %d 个唯一源材质）\n"),components.Num(),sourceExtractCache.Num());
            }
        }
        for(auto*component:components)for(int slot=0;slot<component->GetNumMaterials();++slot)AddRow(plan,component->GetStaticMesh(),component,slot,&sourceExtractCache);
    }
    int autoHeightNeededCount=0;
    TSet<UMaterialInterface*>printedSources;
    for(const auto&row:plan.Rows){
        if(row.Eligible&&row.bNeedsAutoHeight)++autoHeightNeededCount;
        if(row.Source.IsValid()){
            if(printedSources.Contains(row.Source.Get()))continue;
            printedSources.Add(row.Source.Get());
        }
        FString label=row.Source.IsValid()?row.Source->GetPathName():(row.Component.IsValid()?row.Component->GetPathName():GetPathNameSafe(row.Mesh.Get()));
        plan.Report+=FString::Printf(TEXT("\n[%s] 源材质 %s (示例槽:%s)\n%s\n"),row.Eligible?TEXT("可转换"):TEXT("跳过"),*label,*row.SlotName,*row.Reason);
        for(int r=0;r<RoleCount;++r){
            const auto&t=row.Inputs[r];
            FString statusText=t.Texture.IsValid()?*t.Key():(r==int(Role::Height)&&row.bNeedsAutoHeight?TEXT("将从法线自动生成"):TEXT("缺少，保留默认"));
            plan.Report+=FString::Printf(TEXT("  %s → %s%s\n"),Names[r],*statusText,Mapping(r).IsNone()?TEXT("（目标未映射；不写入）"):TEXT(""));
        }
    }
    plan.Report+=FString::Printf(TEXT("\n共 %d 个唯一源材质，%d/%d 槽可转换（其中 %d 槽将在执行时自动从法线生成高度图）。\n"),printedSources.Num(),plan.EligibleCount,plan.Rows.Num(),autoHeightNeededCount);
    const FString report=FPaths::ProjectSavedDir()/TEXT("TA_Tools/MaterialBridge/Preflight.txt");IFileManager::Get().MakeDirectory(*FPaths::GetPath(report),true);
    FFileHelper::SaveStringToFile(plan.Report,*report,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);return plan;
}

static UTexture2D* MakeDataTexture(const FString&folder,const FString&key,const TArray<TextureInput>&inputs,UTexture2D*fallback,FString&error)
{
    const bool packed=inputs.Num()==3;
    const FString name=(packed?TEXT("T_ORM_"):TEXT("T_Channel_"))+FMD5::HashAnsiString(*key).Left(16);
    const FString package=folder/TEXT("Data")/name,objectPath=package+TEXT(".")+name;
    if(auto*existing=LoadObject<UTexture2D>(nullptr,*objectPath)){
        if(Meta(existing,TEXT("TA.MaterialBridge.DataRecipe"))==key)return existing;
        error=TEXT("输出同名数据纹理不归本配方所有");return nullptr;
    }
    TArray<FImage>images;images.SetNum(inputs.Num());FImage defaultImage;
    int w=0,h=0;
    for(int r=0;r<inputs.Num();++r)if(auto*t=inputs[r].Texture.Get()){
        if(!TATextureIO::Read(t,images[r],error))return nullptr;
        if (inputs[r].DecodeSRGB)
        {
            for (FLinearColor& pixel : images[r].AsRGBA32F())
            {
                pixel.R = TAMaterialBridge::DecodeDataSRGB(pixel.R, 0, true);
                pixel.G = TAMaterialBridge::DecodeDataSRGB(pixel.G, 1, true);
                pixel.B = TAMaterialBridge::DecodeDataSRGB(pixel.B, 2, true);
            }
        }
        if(w&&!TAMaterialBridge::SameAspect(w,h,images[r].SizeX,images[r].SizeY)){error=TEXT("通道纹理长宽比不一致，未自动拉伸");return nullptr;}
        if(images[r].SizeX>w){w=images[r].SizeX;h=images[r].SizeY;}
    }
    if(w<1||h<1||w>4096||h>4096){error=TEXT("数据纹理必须为1到4096像素范围");return nullptr;}
    bool needsFallback=false;for(const auto&i:inputs)if(!i.Texture.IsValid())needsFallback=true;
    if(needsFallback&&(!fallback||!TATextureIO::Read(fallback,defaultImage,error))){error=TEXT("部分ORM通道缺少，目标默认ORM也不可读取；未以任意常数代替");return nullptr;}
    for(auto&image:images)if(image.SizeX){FImage resized;image.ResizeTo(resized,w,h,ERawImageFormat::RGBA32F,EGammaSpace::Linear);image=MoveTemp(resized);}
    if(needsFallback){FImage resized;defaultImage.ResizeTo(resized,w,h,ERawImageFormat::RGBA32F,EGammaSpace::Linear);defaultImage=MoveTemp(resized);}
    auto value=[&](int r,int index){
        float v=0;
        if(inputs[r].Texture.IsValid()){const auto&c=images[r].AsRGBA32F()[index];int channel=FMath::Max(inputs[r].Channel,0);v=channel==0?c.R:channel==1?c.G:channel==2?c.B:c.A;}
        else{const auto&c=defaultImage.AsRGBA32F()[index];v=r==0?c.R:r==1?c.G:c.B;}
        return TAMaterialBridge::Scalar(v,v,v,v,0,inputs[r].Invert);
    };
    UTexture2D*output=nullptr;
    if(!packed){TArray<uint16>data;data.SetNumUninitialized(w*h);for(int i=0;i<data.Num();++i)data[i]=uint16(FMath::RoundToInt(value(0,i)*65535));output=TATextureIO::NewG16(package,w,h,data.GetData(),true,error);}
    else{
        if(FPackageName::DoesPackageExist(package)){error=TEXT("同名输出已存在");return nullptr;}
        auto*p=CreatePackage(*package);output=NewObject<UTexture2D>(p,*name,RF_Public|RF_Standalone|RF_Transactional);
        TArray<FColor>data;data.SetNumUninitialized(w*h);for(int i=0;i<data.Num();++i)data[i]=FColor(uint8(FMath::RoundToInt(value(0,i)*255)),uint8(FMath::RoundToInt(value(1,i)*255)),uint8(FMath::RoundToInt(value(2,i)*255)),255);
        output->Source.Init(w,h,1,1,TSF_BGRA8,reinterpret_cast<const uint8*>(data.GetData()));output->SRGB=false;output->CompressionSettings=TC_Masks;output->PostEditChange();output->MarkPackageDirty();FAssetRegistryModule::AssetCreated(output);
    }
    if(output){TATextureIO::SetMeta(output,TEXT("TA.MaterialBridge.DataRecipe"),key);if(!TATextureIO::SaveAsset(output,error))return nullptr;}return output;
}
static FString InstanceKey(const Row&row,UMaterialInterface*parent)
{
    FString key=TEXT("texture_only_v1|")+row.Source->GetPathName()+TEXT("|")+parent->GetPathName()+TEXT("|")+Configuration();
    for(int r=0;r<RoleCount;++r)key+=TEXT("|")+row.Inputs[r].Key();return key;
}
static UMaterialInstanceConstant*Convert(const Row&row,UMaterialInterface*parent,FString&error)
{
    auto*s=GetDefault<USurfaceMaterialSettings>();const FString key=InstanceKey(row,parent);
    // Stable per source + parent + mapping, independent of changing texture contents.
    FString identity=row.Source->GetPathName()+parent->GetPathName()+Configuration();
    const FString name=TEXT("MI_")+ObjectTools::SanitizeObjectName(row.Source->GetName())+TEXT("_")+FMD5::HashAnsiString(*identity).Left(12);
    const FString package=s->OutputFolder/name,objectPath=package+TEXT(".")+name;
    auto*instance=LoadObject<UMaterialInstanceConstant>(nullptr,*objectPath);
    if(instance&&!Owned(instance)){error=TEXT("同名输出是人工资产，未覆盖");return nullptr;}
    if(instance&&Meta(instance,TEXT("TA.MaterialBridge.Recipe"))==key&&Meta(instance,TEXT("TA.MaterialBridge.State"))==instance->ParameterStateId.ToString())return instance;
    TMap<FName,UTexture*>writes;
    for(int r=0;r<RoleCount;++r){auto input=row.Inputs[r];auto*t=input.Texture.Get();FName param=Mapping(r);if(!t||param.IsNone())continue;
        const bool bTargetGrayscale=(r==int(Role::Metallic));
        const TextureCompressionSettings expectedComp=bTargetGrayscale?TC_Grayscale:TC_Default;
        if(r>=2&&(input.DecodeSRGB||input.Channel>0||input.Invert||(input.Channel==0&&t->CompressionSettings!=expectedComp))){
            FString roleKey=input.Key()+FString::Printf(TEXT("|targetComp=%d"),int(expectedComp));
            auto*data=MakeDataTexture(s->OutputFolder,roleKey,{input},nullptr,error);if(!data)return nullptr;
            if(data->CompressionSettings!=expectedComp){
                data->CompressionSettings=expectedComp;
                data->SRGB=false;
                data->PostEditChange();
                TATextureIO::SaveAsset(data,error);
            }
            writes.Add(param,data);
        }else writes.Add(param,t);
    }
    if(!s->PackedORM.IsNone()){
        TArray<TextureInput>orm={row.Inputs[int(Role::AO)],row.Inputs[int(Role::Roughness)],row.Inputs[int(Role::Metallic)]};
        bool any=false;FString recipe=TEXT("ORM:");for(const auto&i:orm){any|=i.Texture.IsValid();recipe+=i.Key()+TEXT("|");}
        if(any){UTexture*defaultTexture=nullptr;parent->GetTextureParameterValue(FMaterialParameterInfo(s->PackedORM),defaultTexture);
            auto*fallback=Cast<UTexture2D>(defaultTexture);recipe+=fallback?fallback->GetPathName()+TATextureIO::SourceId(fallback):TEXT("no_default");
            auto*data=MakeDataTexture(s->OutputFolder,recipe,orm,fallback,error);if(!data)return nullptr;writes.Add(s->PackedORM,data);
        }
    }
    // An all-missing texture set deliberately produces a default-inheriting instance, as disclosed in preflight.
    if(!instance){
        if(FPackageName::DoesPackageExist(package)){error=TEXT("同名非实例资产已存在");return nullptr;}
        auto*p=CreatePackage(*package);instance=NewObject<UMaterialInstanceConstant>(p,*name,RF_Public|RF_Standalone|RF_Transactional);FAssetRegistryModule::AssetCreated(instance);
    }
    instance->Modify();instance->ClearParameterValuesEditorOnly();instance->SetParentEditorOnly(parent);
    for(const auto&pair:writes)instance->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(pair.Key),pair.Value);
    // Intentionally no scalar, vector or static-switch setter exists in this conversion path.
    instance->PostEditChange();instance->MarkPackageDirty();
    TATextureIO::SetMeta(instance,TEXT("TA.MaterialBridge.Generated"),TEXT("1"));
    TATextureIO::SetMeta(instance,TEXT("TA.MaterialBridge.Source"),row.Source->GetPathName());
    TATextureIO::SetMeta(instance,TEXT("TA.MaterialBridge.Recipe"),key);
    TATextureIO::SetMeta(instance,TEXT("TA.MaterialBridge.State"),instance->ParameterStateId.ToString());
    if(!TATextureIO::SaveAsset(instance,error))return nullptr;return instance;
}

FString Apply(Plan&plan)
{
    if(plan.Configuration!=Configuration()||!plan.Parent.IsValid())return TEXT("目标或配置已变更，请重新预检。");
    if(plan.EligibleCount==0)return TEXT("预检没有可转换项。");
    const FScopedTransaction transaction(NSLOCTEXT("SurfaceMaterialTools","Convert","RWS 仅贴图材质实例替换"));
    FScopedSlowTask progress(plan.Rows.Num(),NSLOCTEXT("SurfaceMaterialTools","Working","自动补齐高度图并转换材质；可取消，已完成项保留恢复记录"));progress.MakeDialog(true);
    TArray<TSharedPtr<FJsonValue>>changes;FString report;int done=0,autoGeneratedHeights=0;
    TMap<UTexture2D*,UTexture2D*>heightCache;
    TMap<UMaterialInterface*,UMaterialInstanceConstant*>convertedCache;
    TSet<TPair<UStaticMesh*,int32>>updatedMeshSlots;
    const FString runId=FDateTime::UtcNow().ToString(TEXT("%Y%m%d_%H%M%S"))+TEXT("_")+FGuid::NewGuid().ToString(EGuidFormats::Digits).Left(8);
    for(auto&row:plan.Rows){
        progress.EnterProgressFrame(1);if(progress.ShouldCancel()){report+=TEXT("用户取消，已完成槽位保留，可恢复。\n");break;}
        if(!row.Eligible)continue;
        auto*mesh=row.Mesh.Get();auto*component=row.Component.Get();
        if(!mesh||(!component&&row.Component.IsStale())){report+=TEXT("目标对象已失效，跳过。\n");continue;}
        auto*current=component?component->GetMaterial(row.Slot):mesh->GetMaterial(row.Slot);
        if((component&&component->GetStaticMesh()!=mesh)||current!=row.Before.Get()||!row.Source.IsValid()){report+=TEXT("源材质或槽位在预检后变化，跳过；请重新预检。\n");continue;}
        UMaterialInstanceConstant*converted=nullptr;
        if(UMaterialInstanceConstant**cachedConv=convertedCache.Find(row.Source.Get())){
            converted=*cachedConv;
        }else{
            if(!row.Inputs[int(Role::Height)].Texture.IsValid()&&row.bNeedsAutoHeight){
                if(UTexture2D*normal=row.Inputs[int(Role::Normal)].Texture.Get()){
                    FString heightErr;
                    if(UTexture2D*autoHeight=AutoGenerateHeightFromNormal(normal,heightCache,autoGeneratedHeights,heightErr)){
                        row.Inputs[int(Role::Height)].Texture=autoHeight;
                        row.Inputs[int(Role::Height)].Channel=0;
                    }else{
                        report+=FString::Printf(TEXT("提示：%s 自动生成高度图未成功（%s），该槽使用母材质默认高度。\n"),*normal->GetName(),*heightErr);
                    }
                }
            }
            FString error;
            converted=Convert(row,plan.Parent.Get(),error);
            if(!converted){report+=TEXT("跳过：")+error+TEXT("\n");continue;}
            convertedCache.Add(row.Source.Get(),converted);
        }
        if(current==converted){continue;}
        const bool bIsBlueprintManagedComp = component && (
            component->CreationMethod == EComponentCreationMethod::UserConstructionScript ||
            component->CreationMethod == EComponentCreationMethod::SimpleConstructionScript ||
            (component->GetOwner() && component->GetOwner()->GetClass()->ClassGeneratedBy != nullptr));

        if(bIsBlueprintManagedComp && mesh && mesh->GetPathName().StartsWith(TEXT("/Game/")) && row.Slot < mesh->GetStaticMaterials().Num()){
            // Blueprint / ConstructionScript components lose level-instance SetMaterial overrides on reload/PIE.
            // Bind directly on the StaticMesh asset slot (deduplicated) and record as 'mesh' for clean restore.
            const TPair<UStaticMesh*,int32> meshSlotKey(mesh,row.Slot);
            if(!updatedMeshSlots.Contains(meshSlotKey)){
                updatedMeshSlots.Add(meshSlotKey);
                UMaterialInterface* meshCurrent = mesh->GetMaterial(row.Slot);
                if(meshCurrent != converted){
                    auto meshChange=MakeShared<FJsonObject>();
                    meshChange->SetStringField(TEXT("target"),mesh->GetPathName());
                    meshChange->SetStringField(TEXT("kind"),TEXT("mesh"));
                    meshChange->SetNumberField(TEXT("slot"),row.Slot);meshChange->SetStringField(TEXT("slot_name"),row.SlotName);
                    meshChange->SetBoolField(TEXT("had_override"),false);
                    const FString meshBefore=(meshCurrent&&Owned(meshCurrent)&&row.Source.IsValid())?GetPathNameSafe(row.Source.Get()):GetPathNameSafe(meshCurrent);
                    meshChange->SetStringField(TEXT("before"),meshBefore);meshChange->SetStringField(TEXT("after"),converted->GetPathName());
                    meshChange->SetStringField(TEXT("after_state"),converted->ParameterStateId.ToString());
                    changes.Add(MakeShared<FJsonValueObject>(meshChange));
                    mesh->Modify();mesh->SetMaterial(row.Slot,converted);mesh->MarkPackageDirty();
                    ++done;
                }
            }
            if(component->GetMaterial(row.Slot)!=converted){
                component->Modify();component->SetMaterial(row.Slot,converted);
            }
            continue;
        }

        auto change=MakeShared<FJsonObject>();
        change->SetStringField(TEXT("target"),component?component->GetPathName():mesh->GetPathName());
        change->SetStringField(TEXT("kind"),component?TEXT("component"):TEXT("mesh"));
        change->SetNumberField(TEXT("slot"),row.Slot);change->SetStringField(TEXT("slot_name"),row.SlotName);
        change->SetBoolField(TEXT("had_override"),row.HadOverride);
        const FString originalBefore=(current&&Owned(current)&&row.Source.IsValid())?GetPathNameSafe(row.Source.Get()):GetPathNameSafe(current);
        change->SetStringField(TEXT("before"),originalBefore);change->SetStringField(TEXT("after"),converted->GetPathName());
        change->SetStringField(TEXT("after_state"),converted->ParameterStateId.ToString());
        changes.Add(MakeShared<FJsonValueObject>(change));
        if(component){component->Modify();component->SetMaterial(row.Slot,converted);component->MarkPackageDirty();}
        else{mesh->Modify();mesh->SetMaterial(row.Slot,converted);mesh->MarkPackageDirty();}
        ++done;
    }
    if(!changes.IsEmpty()){
        const FString folder=FPaths::ProjectSavedDir()/TEXT("TA_Tools/MaterialBridge");
        auto historyJournal=MakeShared<FJsonObject>();historyJournal->SetArrayField(TEXT("changes"),changes);
        historyJournal->SetStringField(TEXT("created_at"),FDateTime::UtcNow().ToIso8601());
        WriteJson(folder/TEXT("History")/(TEXT("Restore_")+runId+TEXT(".json")),historyJournal);

        // Merge with existing RestoreLatest.json so repeated conversions never lose the original 'before' material of previously converted slots.
        TArray<TSharedPtr<FJsonValue>>mergedChanges;
        TMap<FString,int32>keyToIndex;
        if(TSharedPtr<FJsonObject>prevRoot=ReadJson(folder/TEXT("RestoreLatest.json"))){
            const TArray<TSharedPtr<FJsonValue>>*prevArr=nullptr;
            if(prevRoot->TryGetArrayField(TEXT("changes"),prevArr)&&prevArr){
                for(const auto&val:*prevArr){
                    if(auto obj=val->AsObject()){
                        FString t;double s=0;
                        obj->TryGetStringField(TEXT("target"),t);obj->TryGetNumberField(TEXT("slot"),s);
                        FString k=t+TEXT("#")+FString::FromInt(int(s));
                        keyToIndex.Add(k,mergedChanges.Add(val));
                    }
                }
            }
        }
        for(const auto&val:changes){
            if(auto obj=val->AsObject()){
                FString t;double s=0;
                obj->TryGetStringField(TEXT("target"),t);obj->TryGetNumberField(TEXT("slot"),s);
                FString k=t+TEXT("#")+FString::FromInt(int(s));
                if(int32*existingIdx=keyToIndex.Find(k)){
                    auto prevObj=mergedChanges[*existingIdx]->AsObject();
                    FString prevBefore;bool prevHad=false;
                    if(prevObj){
                        prevObj->TryGetStringField(TEXT("before"),prevBefore);
                        prevObj->TryGetBoolField(TEXT("had_override"),prevHad);
                        if(!prevBefore.IsEmpty()&&!prevBefore.StartsWith(GetDefault<USurfaceMaterialSettings>()->OutputFolder)){
                            obj->SetStringField(TEXT("before"),prevBefore);
                            obj->SetBoolField(TEXT("had_override"),prevHad);
                        }
                    }
                    mergedChanges[*existingIdx]=MakeShared<FJsonValueObject>(obj);
                }else{
                    keyToIndex.Add(k,mergedChanges.Add(val));
                }
            }
        }
        auto latestJournal=MakeShared<FJsonObject>();latestJournal->SetArrayField(TEXT("changes"),mergedChanges);
        latestJournal->SetStringField(TEXT("created_at"),FDateTime::UtcNow().ToIso8601());
        WriteJson(folder/TEXT("RestoreLatest.json"),latestJournal);
    }
    plan.EligibleCount=0;
    report+=FString::Printf(TEXT("\n已替换%d槽（本次新生成高度图 %d 张，已缓存复用 %d 张法线高度图）。实例/派生纹理已保存；网格和关卡由你检查后正常保存。支持Ctrl+Z或按记录恢复。原材质未修改。\n"),done,autoGeneratedHeights,heightCache.Num());
    FString file=FPaths::ProjectSavedDir()/TEXT("TA_Tools/MaterialBridge/LastApply.txt");FFileHelper::SaveStringToFile(report,*file,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    return report;
}
FString RestoreLast(const FString&recordFile)
{
    const FString file=recordFile.IsEmpty()?FPaths::ProjectSavedDir()/TEXT("TA_Tools/MaterialBridge/RestoreLatest.json"):recordFile;auto root=ReadJson(file);
    if(!root)return TEXT("没有有效恢复记录。");
    const TArray<TSharedPtr<FJsonValue>>*changes=nullptr;if(!root->TryGetArrayField(TEXT("changes"),changes))return TEXT("恢复记录格式无效。");
    const FScopedTransaction transaction(NSLOCTEXT("SurfaceMaterialTools","Restore","恢复RWS材质替换"));int done=0,conflicts=0;
    for(int i=changes->Num()-1;i>=0;--i){
        auto row=(*changes)[i]->AsObject();if(!row)continue;
        FString target,kind,before,after,state,slotName;double slotValue=0;bool had=false;
        row->TryGetStringField(TEXT("target"),target);row->TryGetStringField(TEXT("kind"),kind);row->TryGetStringField(TEXT("before"),before);row->TryGetStringField(TEXT("after"),after);row->TryGetStringField(TEXT("after_state"),state);row->TryGetStringField(TEXT("slot_name"),slotName);row->TryGetNumberField(TEXT("slot"),slotValue);row->TryGetBoolField(TEXT("had_override"),had);
        int slot=int(slotValue);UStaticMesh*mesh=nullptr;UStaticMeshComponent*component=nullptr;
        if(kind==TEXT("mesh"))mesh=LoadObject<UStaticMesh>(nullptr,*target);
        else if(kind==TEXT("component"))component=FindObject<UStaticMeshComponent>(nullptr,*target);
        if(!mesh&&!component){++conflicts;continue;}
        auto*current=component?component->GetMaterial(slot):mesh->GetMaterial(slot);
        auto*instance=Cast<UMaterialInstanceConstant>(current);
        UStaticMesh*slotMesh=mesh;if(!slotMesh)slotMesh=component->GetStaticMesh();
        if(!slotMesh||!slotMesh->GetStaticMaterials().IsValidIndex(slot)||!instance||!Owned(instance)||(component&&(!component->OverrideMaterials.IsValidIndex(slot)||component->OverrideMaterials[slot]!=instance))||!TAMaterialBridge::RestoreMatches(TCHAR_TO_UTF8(*instance->GetPathName()),TCHAR_TO_UTF8(*after),TCHAR_TO_UTF8(*state),TCHAR_TO_UTF8(*state),TCHAR_TO_UTF8(*slotMesh->GetStaticMaterials()[slot].MaterialSlotName.ToString()),TCHAR_TO_UTF8(*slotName))){++conflicts;continue;}
        auto*original=before==TEXT("None")?nullptr:LoadObject<UMaterialInterface>(nullptr,*before);
        if(!original&&before!=TEXT("None")){++conflicts;continue;}
        if(component){component->Modify();component->SetMaterial(slot,had?original:nullptr);component->MarkPackageDirty();}
        else{mesh->Modify();mesh->SetMaterial(slot,original);mesh->MarkPackageDirty();}++done;
    }
    return FString::Printf(TEXT("恢复%d槽，%d项冲突/对象未加载，未强行覆盖。请检查后保存网格/关卡。生成资产保留。"),done,conflicts);
}

static void SetReflObject(UObject*Obj,FName Name,UObject*Val)
{
    if(!Obj)return;
    if(auto*P=FindFProperty<FObjectPropertyBase>(Obj->GetClass(),Name)){
        P->SetObjectPropertyValue_InContainer(Obj,Val);
    }
}
static void SetReflBool(UObject*Obj,FName Name,bool Val)
{
    if(!Obj)return;
    if(auto*P=FindFProperty<FBoolProperty>(Obj->GetClass(),Name)){
        P->SetPropertyValue_InContainer(Obj,Val);
    }
}
static void SetReflNumber(UObject*Obj,FName Name,double Val)
{
    if(!Obj)return;
    if(auto*PF=FindFProperty<FFloatProperty>(Obj->GetClass(),Name)){
        PF->SetPropertyValue_InContainer(Obj,float(Val));
    }else if(auto*PD=FindFProperty<FDoubleProperty>(Obj->GetClass(),Name)){
        PD->SetPropertyValue_InContainer(Obj,Val);
    }else if(auto*PInt=FindFProperty<FIntProperty>(Obj->GetClass(),Name)){
        PInt->SetPropertyValue_InContainer(Obj,int32(FMath::RoundToInt(Val)));
    }
}
static void SetReflVector2D(UObject*Obj,FName Name,const FVector2D&Val)
{
    if(!Obj)return;
    if(auto*PS=FindFProperty<FStructProperty>(Obj->GetClass(),Name)){
        if(PS->Struct==TBaseStructure<FVector2D>::Get()){
            *PS->ContainerPtrToValuePtr<FVector2D>(Obj)=Val;
        }
    }
}
static void SetReflObjectArray(UObject*Obj,FName Name,const TArray<UObject*>&Items)
{
    if(!Obj)return;
    if(auto*PA=FindFProperty<FArrayProperty>(Obj->GetClass(),Name)){
        if(auto*Inner=CastField<FObjectPropertyBase>(PA->Inner)){
            FScriptArrayHelper Helper(PA,PA->ContainerPtrToValuePtr<void>(Obj));
            Helper.EmptyAndAddValues(Items.Num());
            for(int32 i=0;i<Items.Num();++i){
                Inner->SetObjectPropertyValue(Helper.GetRawPtr(i),Items[i]);
            }
        }
    }
}

FString DeployRainyWeather()
{
    if(!GEditor)return TEXT("编辑器上下文不可用。");
    UWorld*World=GEditor->GetEditorWorldContext().World();
    if(!World)return TEXT("未找到当前打开的关卡世界。");

    for(ULevelStreaming*Streaming:World->GetStreamingLevels()){
        if(Streaming){
            Streaming->SetShouldBeLoaded(true);
            Streaming->SetShouldBeVisible(true);
        }
    }
    World->FlushLevelStreaming();

    const FScopedTransaction Transaction(NSLOCTEXT("SurfaceMaterialTools","DeployRainyWeather","一键部署雨天蓝图与天空系统"));
    FString Report=TEXT("\n=== 一键部署雨天蓝图与天空系统 ===\n");

    // 1. Determine deployment center (Selected Actor -> Active Viewport Camera Ground Hit -> CineCamera/PlayerStart -> Origin)
    FVector Center=FVector::ZeroVector;
    bool bFoundCenter=false;
    if(USelection*Sel=GEditor->GetSelectedActors()){
        FVector Sum=FVector::ZeroVector;int32 Count=0;
        for(FSelectionIterator It(*Sel);It;++It){
            if(AActor*A=Cast<AActor>(*It)){
                if(!A->GetClass()->GetName().StartsWith(TEXT("BP_Rain"))&&!A->GetClass()->GetName().StartsWith(TEXT("BP_Weather"))&&!A->GetClass()->GetName().StartsWith(TEXT("BP_Ripple"))){
                    Sum+=A->GetActorLocation();++Count;
                }
            }
        }
        if(Count>0){Center=Sum/float(Count);bFoundCenter=true;Report+=FString::Printf(TEXT("定位中心：使用当前选中Actor位置 (%.1f, %.1f, %.1f)\n"),Center.X,Center.Y,Center.Z);}
    }
    if(!bFoundCenter){
        FLevelEditorViewportClient*VP=GCurrentLevelEditingViewportClient;
        if(!VP||!VP->IsPerspective()){
            for(FLevelEditorViewportClient*Client:GEditor->GetLevelViewportClients()){
                if(Client&&Client->IsPerspective()){VP=Client;break;}
            }
        }
        if(VP&&VP->IsPerspective()&&!VP->GetViewLocation().IsNearlyZero()){
            const FVector CamLoc=VP->GetViewLocation();
            const FVector Fwd=VP->GetViewRotation().Vector();
            FVector Probe=CamLoc+FVector(Fwd.X,Fwd.Y,0.0f).GetSafeNormal()*350.0f;
            FHitResult Hit;
            FCollisionQueryParams Params(SCENE_QUERY_STAT(RainDeployTrace),false);
            if(World->LineTraceSingleByChannel(Hit,Probe+FVector(0,0,400.0f),Probe-FVector(0,0,2500.0f),ECC_Visibility,Params)){
                Center=Hit.ImpactPoint;
            }else{
                Center=FVector(Probe.X,Probe.Y,CamLoc.Z-140.0f);
            }
            bFoundCenter=true;
            Report+=FString::Printf(TEXT("定位中心：根据当前视口相机前方地面定位 (%.1f, %.1f, %.1f)\n"),Center.X,Center.Y,Center.Z);
        }
    }
    if(!bFoundCenter){
        for(TActorIterator<AActor>It(World);It;++It){
            AActor*A=*It;if(!IsValid(A))continue;
            const FString CName=A->GetClass()->GetName();
            if(CName==TEXT("CineCameraActor")||CName==TEXT("PlayerStart")){
                const FVector Loc=A->GetActorLocation();
                const FVector Fwd=A->GetActorRotation().Vector();
                Center=Loc+FVector(Fwd.X,Fwd.Y,0.0f).GetSafeNormal()*350.0f-FVector(0,0,120.0f);
                bFoundCenter=true;
                Report+=FString::Printf(TEXT("定位中心：根据场景 %s 前方定位 (%.1f, %.1f, %.1f)\n"),*A->GetActorLabel(),Center.X,Center.Y,Center.Z);
                break;
            }
        }
    }

    // 2. Inspect existing Sky & Weather actors in World
    UVolumetricCloudComponent*CloudComp=nullptr;
    ADirectionalLight*DirLight=nullptr;
    ASkyLight*SkyLight=nullptr;
    ASkyAtmosphere*SkyAtmo=nullptr;
    AExponentialHeightFog*HeightFog=nullptr;
    AActor*DepthActor=nullptr,*RippleActor=nullptr,*RainActor=nullptr,*WeatherActor=nullptr;

    UClass*ClsDepth=LoadClass<AActor>(nullptr,TEXT("/Game/RainyWeather/Blueprints/BP_RainDepthCapture.BP_RainDepthCapture_C"));
    UClass*ClsRipple=LoadClass<AActor>(nullptr,TEXT("/Game/RainyWeather/Blueprints/BP_RippleManager.BP_RippleManager_C"));
    UClass*ClsRain=LoadClass<AActor>(nullptr,TEXT("/Game/RainyWeather/Blueprints/BP_RainSystem.BP_RainSystem_C"));
    UClass*ClsWeather=LoadClass<AActor>(nullptr,TEXT("/Game/RainyWeather/Blueprints/BP_WeatherController.BP_WeatherController_C"));
    if(!ClsDepth||!ClsRipple||!ClsRain||!ClsWeather){
        return TEXT("错误：未能加载 /Game/RainyWeather/Blueprints/ 下的 4 个核心雨天蓝图类，请检查资产路径。");
    }

    UMaterialInterface*CloudMat=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/RainyWeather/Materials/Instances/MI_Weather_VolumetricCloud.MI_Weather_VolumetricCloud"));
    UMaterialInterface*ParentOpaque=Cast<UMaterialInterface>(GetDefault<USurfaceMaterialSettings>()->ParentMaterial.TryLoad());
    TSet<UMaterialInterface*>SceneOpaqueMaterials;

    for(TActorIterator<AActor>It(World);It;++It){
        AActor*A=*It;if(!IsValid(A)||A->IsTemplate())continue;
        if(!CloudComp)CloudComp=A->FindComponentByClass<UVolumetricCloudComponent>();
        if(!DirLight)DirLight=Cast<ADirectionalLight>(A);
        if(!SkyLight)SkyLight=Cast<ASkyLight>(A);
        if(!SkyAtmo)SkyAtmo=Cast<ASkyAtmosphere>(A);
        if(!HeightFog)HeightFog=Cast<AExponentialHeightFog>(A);
        if(A->IsA(ClsDepth)&&!DepthActor)DepthActor=A;
        if(A->IsA(ClsRipple)&&!RippleActor)RippleActor=A;
        if(A->IsA(ClsRain)&&!RainActor)RainActor=A;
        if(A->IsA(ClsWeather)&&!WeatherActor)WeatherActor=A;

        // Hide fake static cloud mesh actors (e.g. BP_Fake_Cloud) so they don't block VolumetricCloud
        if(A->GetClass()->GetName().Contains(TEXT("Fake_Cloud"))){
            A->Modify();
            A->SetIsTemporarilyHiddenInEditor(true);
            A->SetActorHiddenInGame(true);
        }

        if(ParentOpaque&&SceneOpaqueMaterials.Num()<48){
            TInlineComponentArray<UStaticMeshComponent*>SMCs;A->GetComponents(SMCs);
            for(UStaticMeshComponent*SMC:SMCs){
                if(!SMC)continue;
                for(int32 s=0;s<SMC->GetNumMaterials();++s){
                    UMaterialInterface*M=SMC->GetMaterial(s);
                    if(M&&M!=ParentOpaque&&IsDerivedFromMaterial(M,ParentOpaque)){
                        SceneOpaqueMaterials.Add(M);
                        if(SceneOpaqueMaterials.Num()>=48)break;
                    }
                }
            }
        }
    }

    // 3. Sky & VolumetricCloud Deployment (Preserve existing lighting if present; spawn missing sky components)
    FActorSpawnParameters SpawnParams;
    SpawnParams.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    if(!DirLight){
        DirLight=World->SpawnActor<ADirectionalLight>(FVector(0,0,800),FRotator(-24.0f,-110.0f,0.0f),SpawnParams);
        if(DirLight){
            DirLight->SetActorLabel(TEXT("SunLight"));
            if(auto*DLC=DirLight->GetComponent()){
                DLC->SetMobility(EComponentMobility::Movable);
                DLC->SetIntensity(8.5f);
                DLC->bAtmosphereSunLight=true;
            }
            Report+=TEXT("天空光照：当前关卡无太阳光，已自动生成 SunLight。\n");
        }
    }else{
        Report+=FString::Printf(TEXT("天空光照：保留原场景太阳光 (%s)。\n"),*DirLight->GetActorLabel());
    }
    if(DirLight){
        if(auto*DLC=Cast<UDirectionalLightComponent>(DirLight->GetComponent())){
            if(DLC->CloudShadowStrength>0.45f){
                DLC->Modify();
                DLC->CloudShadowStrength=0.45f;
                DLC->MarkRenderStateDirty();
                Report+=TEXT("太阳云阴影保护：已将主方向光 CloudShadowStrength 调整为 0.45，避免暴雨云层遮死主光阴影。\n");
            }
        }
    }
    if(!SkyAtmo){
        SkyAtmo=World->SpawnActor<ASkyAtmosphere>(FVector::ZeroVector,FRotator::ZeroRotator,SpawnParams);
        if(SkyAtmo)SkyAtmo->SetActorLabel(TEXT("SkyAtmosphere"));
    }
    if(!SkyLight){
        SkyLight=World->SpawnActor<ASkyLight>(FVector(0,0,800),FRotator::ZeroRotator,SpawnParams);
        if(SkyLight){
            SkyLight->SetActorLabel(TEXT("SkyLight"));
            if(auto*SLC=SkyLight->GetLightComponent()){
                SLC->SetMobility(EComponentMobility::Movable);
            }
        }
    }
    if(!HeightFog){
        HeightFog=World->SpawnActor<AExponentialHeightFog>(FVector(0,0,100),FRotator::ZeroRotator,SpawnParams);
        if(HeightFog)HeightFog->SetActorLabel(TEXT("ExponentialHeightFog"));
    }
    if(!CloudComp){
        if(AVolumetricCloud*CloudActor=World->SpawnActor<AVolumetricCloud>(FVector::ZeroVector,FRotator::ZeroRotator,SpawnParams)){
            CloudActor->SetActorLabel(TEXT("VolumetricCloud"));
            CloudComp=CloudActor->FindComponentByClass<UVolumetricCloudComponent>();
            Report+=TEXT("体积云天空：已自动生成 VolumetricCloud 并绑定雨天动态体积云材质 MI_Weather_VolumetricCloud。\n");
        }
    }else{
        Report+=TEXT("体积云天空：已复用场景中的 VolumetricCloud 并绑定 MI_Weather_VolumetricCloud。\n");
    }
    if(CloudComp&&CloudMat){
        CloudComp->Modify();
        CloudComp->SetMaterial(CloudMat);
    }

    // 4. Spawn or Reposition the 4 Core Rainy Weather Blueprints
    auto SpawnOrUpdate=[&](AActor*&Act,UClass*Cls,const FVector&Loc,const TCHAR*Label)->bool{
        bool bNew=false;
        if(!Act){
            Act=World->SpawnActor<AActor>(Cls,Loc,FRotator::ZeroRotator,SpawnParams);
            bNew=true;
        }else{
            Act->Modify();
            Act->SetActorLocation(Loc,false,nullptr,ETeleportType::TeleportPhysics);
        }
        if(Act){
            Act->SetActorLabel(Label);
            Act->MarkPackageDirty();
        }
        return bNew;
    };

    const bool bNewDepth=SpawnOrUpdate(DepthActor,ClsDepth,Center+FVector(0,0,2500.0f),TEXT("BP_RainDepthCapture"));
    const bool bNewRipple=SpawnOrUpdate(RippleActor,ClsRipple,Center,TEXT("BP_RippleManager"));
    const bool bNewRain=SpawnOrUpdate(RainActor,ClsRain,Center+FVector(0,0,380.0f),TEXT("BP_RainSystem"));
    const bool bNewWeather=SpawnOrUpdate(WeatherActor,ClsWeather,Center+FVector(0,-200.0f,0),TEXT("BP_WeatherController"));

    // 5. Cross-Wire References (preserve Blueprint CDO defaults for all tunable parameters)
    if(DepthActor){
        SetReflObjectArray(DepthActor,TEXT("CaptureActors"),{});
    }
    if(RippleActor){
        SetReflObject(RippleActor,TEXT("RainActorRef"),RainActor);
        SetReflObject(RippleActor,TEXT("WeatherControllerRef"),WeatherActor);
    }
    if(RainActor){
        SetReflObject(RainActor,TEXT("WeatherActor"),WeatherActor);
        SetReflObject(RainActor,TEXT("SceneRippleManagerRef"),RippleActor);
    }
    if(WeatherActor){
        SetReflObject(WeatherActor,TEXT("RainActor"),RainActor);
        // Avoid persisting cross-sublevel component/actor pointers (InitializeWeatherSkyNative resolves them automatically in any world)
        SetReflObject(WeatherActor,TEXT("WeatherCloudComponent"),(CloudComp&&CloudComp->GetOutermost()==WeatherActor->GetOutermost())?CloudComp:nullptr);
        if(HeightFog&&HeightFog->GetOutermost()==WeatherActor->GetOutermost())SetReflObject(WeatherActor,TEXT("WeatherFog"),HeightFog);
        if(CloudMat)SetReflObject(WeatherActor,TEXT("WeatherCloudMaterial"),CloudMat);

        TArray<UObject*>LimitSources;
        for(UMaterialInterface*M:SceneOpaqueMaterials)if(M)LimitSources.Add(M);
        if(LimitSources.IsEmpty()){
            if(UMaterialInterface*FallbackMI=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/RainyWeather/Materials/Instances/MI_Opaque_Cobblestone.MI_Opaque_Cobblestone"))){
                LimitSources.Add(FallbackMI);
            }
        }
        SetReflObjectArray(WeatherActor,TEXT("PuddleLimitSources"),LimitSources);
    }

    // 6. Sync MPC_Weather BasinCenter & BasinHalfExtent so the entire scene has active puddles immediately
    if(UMaterialParameterCollection*MPC=LoadObject<UMaterialParameterCollection>(nullptr,TEXT("/Game/RainyWeather/MPC/MPC_Weather.MPC_Weather"))){
        MPC->Modify();
        for(FCollectionVectorParameter&VP:MPC->VectorParameters){
            if(VP.ParameterName==TEXT("BasinCenter"))VP.DefaultValue=FLinearColor(Center.X,Center.Y,Center.Z,0.0f);
            else if(VP.ParameterName==TEXT("BasinHalfExtent"))VP.DefaultValue=FLinearColor(100000.0f,100000.0f,10000.0f,0.0f);
        }
        for(FCollectionScalarParameter&SP:MPC->ScalarParameters){
            if(SP.ParameterName==TEXT("PaintMaskEnabled"))SP.DefaultValue=0.0f;
            else if(SP.ParameterName==TEXT("GlobalWetness"))SP.DefaultValue=1.0f;
            else if(SP.ParameterName==TEXT("PuddleAmount"))SP.DefaultValue=0.62f;
            else if(SP.ParameterName==TEXT("RainIntensity"))SP.DefaultValue=0.90f;
        }
        MPC->PostEditChange();
        UKismetMaterialLibrary::SetVectorParameterValue(World,MPC,TEXT("BasinCenter"),FLinearColor(Center.X,Center.Y,Center.Z,0.0f));
        UKismetMaterialLibrary::SetVectorParameterValue(World,MPC,TEXT("BasinHalfExtent"),FLinearColor(100000.0f,100000.0f,10000.0f,0.0f));
        UKismetMaterialLibrary::SetScalarParameterValue(World,MPC,TEXT("PaintMaskEnabled"),0.0f);
        UKismetMaterialLibrary::SetScalarParameterValue(World,MPC,TEXT("GlobalWetness"),1.0f);
        UKismetMaterialLibrary::SetScalarParameterValue(World,MPC,TEXT("PuddleAmount"),0.62f);
        UKismetMaterialLibrary::SetScalarParameterValue(World,MPC,TEXT("RainIntensity"),0.90f);
    }

    // 7. Re-run Construction Scripts on all 4 actors so internal MIDs and MPC bindings initialize immediately
    if(DepthActor)DepthActor->RerunConstructionScripts();
    if(RippleActor)RippleActor->RerunConstructionScripts();
    if(WeatherActor)WeatherActor->RerunConstructionScripts();
    if(RainActor)RainActor->RerunConstructionScripts();

    if(GEditor&&WeatherActor){
        GEditor->SelectNone(false,true,false);
        GEditor->SelectActor(WeatherActor,true,true,true);
    }

    Report+=FString::Printf(TEXT("雨天蓝图套件：BP_WeatherController(%s)、BP_RainSystem(%s)、BP_RippleManager(%s)、BP_RainDepthCapture(%s) 已部署并完成双向引用绑定。\n"),
        bNewWeather?TEXT("新生成"):TEXT("已更新位置与引用"),
        bNewRain?TEXT("新生成"):TEXT("已更新位置与引用"),
        bNewRipple?TEXT("新生成"):TEXT("已更新位置与引用"),
        bNewDepth?TEXT("新生成"):TEXT("已更新位置与引用"));
    Report+=TEXT("提示：已自动为您在大纲选中 BP_WeatherController，可在细节面板拖动 ManualWeatherTime (0.0 ~ 1.0) 实时调节晴雨与积水量，或直接点击 Play 运行体验动态雨滴涟漪！\n");
    return Report;
}
}

FString USurfaceMaterialBlueprintLibrary::PreflightCurrentLevel()
{
    SMB::Plan plan = SMB::Preflight(true);
    return plan.Report;
}

FString USurfaceMaterialBlueprintLibrary::ConvertCurrentLevel()
{
    SMB::Plan plan = SMB::Preflight(true);
    if (plan.EligibleCount <= 0)
    {
        return plan.Report + TEXT("\n当前场景没有可转换的材质槽。\n");
    }
    return plan.Report + TEXT("\n执行结果\n") + SMB::Apply(plan);
}

FString USurfaceMaterialBlueprintLibrary::RestoreLastConversion(const FString& RecordFile)
{
    return SMB::RestoreLast(RecordFile);
}

FString USurfaceMaterialBlueprintLibrary::DeployRainyWeatherToCurrentLevel()
{
    return SMB::DeployRainyWeather();
}

FString USurfaceMaterialBlueprintLibrary::ConvertAndDeployCurrentLevel()
{
    FString Out = ConvertCurrentLevel();
    Out += TEXT("\n") + SMB::DeployRainyWeather();
    return Out;
}

FString USurfaceMaterialBlueprintLibrary::PatchRippleManagerForLargeScenes()
{
    UBlueprint* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/RainyWeather/Blueprints/BP_RippleManager.BP_RippleManager"));
    if (!BP) return TEXT("ERROR: Failed to load BP_RippleManager");

    UClass* LibClass = FindObject<UClass>(nullptr, TEXT("/Script/RippleBatch.RippleBatchLibrary"));
    if (!LibClass) LibClass = LoadClass<UObject>(nullptr, TEXT("/Script/RippleBatch.RippleBatchLibrary"));
    if (!LibClass) return TEXT("ERROR: Failed to find RippleBatchLibrary class");

    UFunction* FnScan = LibClass->FindFunctionByName(TEXT("BatchScanAutoReceivers"));
    UFunction* FnReg = LibClass->FindFunctionByName(TEXT("BatchRegisterSurface"));
    UFunction* FnRef = LibClass->FindFunctionByName(TEXT("BatchRefreshReceiverBindings"));
    if (!FnScan || !FnReg || !FnRef) return TEXT("ERROR: Missing Batch* UFunctions on RippleBatchLibrary");

    auto FindGraph = [&](FName Name) -> UEdGraph*
    {
        for (UEdGraph* G : BP->FunctionGraphs)
        {
            if (G && G->GetFName() == Name) return G;
        }
        return nullptr;
    };

    auto PatchVoidSelfGraph = [&](FName GraphName, UFunction* TargetFn) -> FString
    {
        UEdGraph* G = FindGraph(GraphName);
        if (!G) return FString::Printf(TEXT("Missing graph %s; "), *GraphName.ToString());

        UK2Node_FunctionEntry* Entry = nullptr;
        TArray<UEdGraphNode*> ToRemove;
        for (UEdGraphNode* N : G->Nodes)
        {
            if (auto* E = Cast<UK2Node_FunctionEntry>(N))
            {
                if (!Entry) Entry = E;
                else ToRemove.Add(N);
            }
            else if (N)
            {
                ToRemove.Add(N);
            }
        }
        if (!Entry) return FString::Printf(TEXT("No entry in %s; "), *GraphName.ToString());

        G->Modify();
        for (UEdGraphNode* N : ToRemove)
        {
            N->BreakAllNodeLinks();
            G->RemoveNode(N);
        }
        Entry->BreakAllNodeLinks();

        UK2Node_Self* SelfNode = NewObject<UK2Node_Self>(G);
        G->AddNode(SelfNode, false, false);
        SelfNode->NodePosX = 120;
        SelfNode->NodePosY = 160;
        SelfNode->AllocateDefaultPins();

        UK2Node_CallFunction* CallNode = NewObject<UK2Node_CallFunction>(G);
        CallNode->SetFromFunction(TargetFn);
        G->AddNode(CallNode, false, false);
        CallNode->NodePosX = 360;
        CallNode->NodePosY = 0;
        CallNode->AllocateDefaultPins();

        UEdGraphPin* EntryThen = Entry->FindPin(UEdGraphSchema_K2::PN_Then);
        UEdGraphPin* CallExec = CallNode->GetExecPin();
        UEdGraphPin* SelfOut = SelfNode->FindPin(UEdGraphSchema_K2::PN_Self);
        UEdGraphPin* ManagerIn = CallNode->FindPin(TEXT("Manager"));
        if (!EntryThen || !CallExec || !SelfOut || !ManagerIn)
        {
            return FString::Printf(TEXT("Pin mismatch in %s; "), *GraphName.ToString());
        }
        EntryThen->MakeLinkTo(CallExec);
        SelfOut->MakeLinkTo(ManagerIn);
        return FString::Printf(TEXT("Patched %s OK; "), *GraphName.ToString());
    };

    FString Log;
    BP->Modify();
    Log += PatchVoidSelfGraph(TEXT("ScanAutoReceivers"), FnScan);
    Log += PatchVoidSelfGraph(TEXT("RefreshReceiverBindings"), FnRef);

    // Patch RegisterSurface(Mesh, SlotIndex, ExistingMID) -> Accepted
    if (UEdGraph* G = FindGraph(TEXT("RegisterSurface")))
    {
        UK2Node_FunctionEntry* Entry = nullptr;
        UK2Node_FunctionResult* Result = nullptr;
        TArray<UEdGraphNode*> ToRemove;
        for (UEdGraphNode* N : G->Nodes)
        {
            if (auto* E = Cast<UK2Node_FunctionEntry>(N))
            {
                if (!Entry) Entry = E;
                else ToRemove.Add(N);
            }
            else if (auto* R = Cast<UK2Node_FunctionResult>(N))
            {
                if (!Result) Result = R;
                else ToRemove.Add(N);
            }
            else if (N)
            {
                ToRemove.Add(N);
            }
        }
        if (Entry && Result)
        {
            G->Modify();
            for (UEdGraphNode* N : ToRemove)
            {
                N->BreakAllNodeLinks();
                G->RemoveNode(N);
            }
            Entry->BreakAllNodeLinks();
            Result->BreakAllNodeLinks();

            UK2Node_Self* SelfNode = NewObject<UK2Node_Self>(G);
            G->AddNode(SelfNode, false, false);
            SelfNode->NodePosX = 120;
            SelfNode->NodePosY = 240;
            SelfNode->AllocateDefaultPins();

            UK2Node_CallFunction* CallNode = NewObject<UK2Node_CallFunction>(G);
            CallNode->SetFromFunction(FnReg);
            G->AddNode(CallNode, false, false);
            CallNode->NodePosX = 380;
            CallNode->NodePosY = 0;
            CallNode->AllocateDefaultPins();

            Result->NodePosX = 760;
            Result->NodePosY = 0;

            auto Link = [](UEdGraphPin* A, UEdGraphPin* B) -> bool { if (A && B) { A->MakeLinkTo(B); return true; } return false; };
            bool bAllLinked = true;
            bAllLinked &= Link(Entry->FindPin(UEdGraphSchema_K2::PN_Then), CallNode->GetExecPin());
            bAllLinked &= Link(CallNode->GetThenPin(), Result->FindPin(UEdGraphSchema_K2::PN_Execute));
            bAllLinked &= Link(SelfNode->FindPin(UEdGraphSchema_K2::PN_Self), CallNode->FindPin(TEXT("Manager")));
            bAllLinked &= Link(Entry->FindPin(TEXT("Mesh")), CallNode->FindPin(TEXT("Mesh")));
            bAllLinked &= Link(Entry->FindPin(TEXT("SlotIndex")), CallNode->FindPin(TEXT("SlotIndex")));
            bAllLinked &= Link(Entry->FindPin(TEXT("ExistingMID")), CallNode->FindPin(TEXT("ExistingMID")));
            bAllLinked &= Link(CallNode->GetReturnValuePin(), Result->FindPin(TEXT("Accepted")));
            Log += bAllLinked ? TEXT("Patched RegisterSurface OK; ") : TEXT("RegisterSurface link mismatch; ");
        }
    }

    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
    FKismetEditorUtilities::CompileBlueprint(BP);
    const bool bCompiledOk = (BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
    Log += FString::Printf(TEXT("CompileStatus=%d; "), int32(BP->Status));

    if (bCompiledOk)
    {
        UPackage* Pkg = BP->GetOutermost();
        FString Filename = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
        FSavePackageArgs SaveArgs;
        SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
        const bool bSaved = UPackage::SavePackage(Pkg, BP, *Filename, SaveArgs);
        Log += bSaved ? TEXT("Saved BP_RippleManager OK.") : TEXT("Save FAILED.");
    }
    return Log;
}

FString USurfaceMaterialBlueprintLibrary::PatchWeatherControllerForRuntimeSky()
{
    UBlueprint* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/RainyWeather/Blueprints/BP_WeatherController.BP_WeatherController"));
    if (!BP) return TEXT("Failed to load BP_WeatherController");

    UClass* LibClass = FindFirstObject<UClass>(TEXT("RippleBatchLibrary"), EFindFirstObjectOptions::ExactClass);
    if (!LibClass) LibClass = LoadClass<UObject>(nullptr, TEXT("/Script/RippleBatch.RippleBatchLibrary"));
    if (!LibClass) return TEXT("Failed to find URippleBatchLibrary");

    UFunction* FnInitSky = LibClass->FindFunctionByName(TEXT("InitializeWeatherSkyNative"));
    if (!FnInitSky) return TEXT("Failed to find InitializeWeatherSkyNative");
    UFunction* FnApplyLight = LibClass->FindFunctionByName(TEXT("ApplyWeatherSkyLightingNative"));
    if (!FnApplyLight) return TEXT("Failed to find ApplyWeatherSkyLightingNative");

    UEdGraph* G = nullptr;
    for (UEdGraph* Graph : BP->FunctionGraphs)
    {
        if (Graph && Graph->GetFName() == TEXT("InitializeWeatherSky"))
        {
            G = Graph;
            break;
        }
    }
    if (!G) return TEXT("Missing graph InitializeWeatherSky");

    UK2Node_FunctionEntry* Entry = nullptr;
    TArray<UEdGraphNode*> ToRemove;
    for (UEdGraphNode* N : G->Nodes)
    {
        if (auto* E = Cast<UK2Node_FunctionEntry>(N))
        {
            if (!Entry) Entry = E;
            else ToRemove.Add(N);
        }
        else if (N)
        {
            ToRemove.Add(N);
        }
    }
    if (!Entry) return TEXT("No FunctionEntry in InitializeWeatherSky");

    BP->Modify();
    G->Modify();
    for (UEdGraphNode* N : ToRemove)
    {
        N->BreakAllNodeLinks();
        G->RemoveNode(N);
    }
    Entry->BreakAllNodeLinks();

    UK2Node_Self* SelfNode = NewObject<UK2Node_Self>(G);
    G->AddNode(SelfNode, false, false);
    SelfNode->NodePosX = 80;
    SelfNode->NodePosY = 180;
    SelfNode->AllocateDefaultPins();

    UK2Node_CallFunction* CallInit = NewObject<UK2Node_CallFunction>(G);
    CallInit->SetFromFunction(FnInitSky);
    G->AddNode(CallInit, false, false);
    CallInit->NodePosX = 300;
    CallInit->NodePosY = 0;
    CallInit->AllocateDefaultPins();

    UK2Node_CallFunction* CallApply = NewObject<UK2Node_CallFunction>(G);
    CallApply->FunctionReference.SetSelfMember(TEXT("ApplyWeatherSky"));
    G->AddNode(CallApply, false, false);
    CallApply->NodePosX = 720;
    CallApply->NodePosY = 0;
    CallApply->AllocateDefaultPins();

    auto Link = [](UEdGraphPin* A, UEdGraphPin* B) -> bool { if (A && B) { A->MakeLinkTo(B); return true; } return false; };
    bool bAllLinked = true;
    bAllLinked &= Link(Entry->FindPin(UEdGraphSchema_K2::PN_Then), CallInit->GetExecPin());
    bAllLinked &= Link(SelfNode->FindPin(UEdGraphSchema_K2::PN_Self), CallInit->FindPin(TEXT("WeatherController")));
    bAllLinked &= Link(CallInit->GetThenPin(), CallApply->GetExecPin());

    // Also splice ApplyWeatherSkyLightingNative(Self) right after Entry in ApplyWeatherSky (idempotent)
    bool bLightingHooked = false;
    for (UEdGraph* Graph : BP->FunctionGraphs)
    {
        if (!Graph || Graph->GetFName() != TEXT("ApplyWeatherSky")) continue;
        UK2Node_FunctionEntry* ApplyEntry = nullptr;
        bool bAlreadyHas = false;
        for (UEdGraphNode* N : Graph->Nodes)
        {
            if (auto* E = Cast<UK2Node_FunctionEntry>(N)) ApplyEntry = E;
            if (auto* C = Cast<UK2Node_CallFunction>(N))
            {
                if (C->FunctionReference.GetMemberName() == TEXT("ApplyWeatherSkyLightingNative")) bAlreadyHas = true;
            }
        }
        if (bAlreadyHas) { bLightingHooked = true; break; }
        if (ApplyEntry)
        {
            UEdGraphPin* EntryThen = ApplyEntry->FindPin(UEdGraphSchema_K2::PN_Then);
            if (EntryThen && EntryThen->LinkedTo.Num() > 0)
            {
                UEdGraphPin* PrevNext = EntryThen->LinkedTo[0];
                Graph->Modify();
                EntryThen->BreakAllPinLinks();

                UK2Node_Self* SelfL = NewObject<UK2Node_Self>(Graph);
                Graph->AddNode(SelfL, false, false);
                SelfL->NodePosX = ApplyEntry->NodePosX + 40;
                SelfL->NodePosY = ApplyEntry->NodePosY + 180;
                SelfL->AllocateDefaultPins();

                UK2Node_CallFunction* CallL = NewObject<UK2Node_CallFunction>(Graph);
                CallL->SetFromFunction(FnApplyLight);
                Graph->AddNode(CallL, false, false);
                CallL->NodePosX = ApplyEntry->NodePosX + 200;
                CallL->NodePosY = ApplyEntry->NodePosY;
                CallL->AllocateDefaultPins();

                bLightingHooked =
                    Link(EntryThen, CallL->GetExecPin()) &&
                    Link(SelfL->FindPin(UEdGraphSchema_K2::PN_Self), CallL->FindPin(TEXT("WeatherController"))) &&
                    Link(CallL->GetThenPin(), PrevNext);
            }
        }
        break;
    }

    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
    FKismetEditorUtilities::CompileBlueprint(BP);
    const bool bCompiledOk = (BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);

    FString Log = FString::Printf(TEXT("Patched InitializeWeatherSky (Linked=%d) & ApplyWeatherSkyLighting (Hooked=%d); CompileStatus=%d; "), bAllLinked ? 1 : 0, bLightingHooked ? 1 : 0, int32(BP->Status));
    if (bCompiledOk && bAllLinked && bLightingHooked)
    {
        UPackage* Pkg = BP->GetOutermost();
        FString Filename = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
        FSavePackageArgs SaveArgs;
        SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
        const bool bSaved = UPackage::SavePackage(Pkg, BP, *Filename, SaveArgs);
        Log += bSaved ? TEXT("Saved BP_WeatherController OK.") : TEXT("Save FAILED.");
    }
    return Log;
}

FString USurfaceMaterialBlueprintLibrary::PatchRippleManagerSlopeThreshold(float MinNormalZ)
{
    UBlueprint* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/RainyWeather/Blueprints/BP_RippleManager.BP_RippleManager"));
    if (!BP) return TEXT("Failed to load BP_RippleManager");

    UEdGraph* G = nullptr;
    for (UEdGraph* Graph : BP->FunctionGraphs)
    {
        if (Graph && Graph->GetFName() == TEXT("ProcessRainCandidate"))
        {
            G = Graph;
            break;
        }
    }
    if (!G) return TEXT("Missing graph ProcessRainCandidate");

    int32 Updated = 0;
    FString NewValStr = FString::SanitizeFloat(MinNormalZ);
    BP->Modify();
    G->Modify();
    for (UEdGraphNode* N : G->Nodes)
    {
        if (!N) continue;
        if (auto* Call = Cast<UK2Node_CallFunction>(N))
        {
            if (Call->FunctionReference.GetMemberName() == TEXT("Greater_DoubleDouble"))
            {
                if (UEdGraphPin* PinB = Call->FindPin(TEXT("B")))
                {
                    const double Cur = FCString::Atod(*PinB->DefaultValue);
                    if (PinB->LinkedTo.IsEmpty() && Cur > 0.5 && Cur <= 0.99)
                    {
                        PinB->Modify();
                        PinB->DefaultValue = NewValStr;
                        ++Updated;
                    }
                }
            }
        }
    }

    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
    FKismetEditorUtilities::CompileBlueprint(BP);
    const bool bCompiledOk = (BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
    FString Log = FString::Printf(TEXT("UpdatedSlopeNodes=%d (to %s); CompileStatus=%d; "), Updated, *NewValStr, int32(BP->Status));
    if (bCompiledOk && Updated > 0)
    {
        UPackage* Pkg = BP->GetOutermost();
        FString Filename = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
        FSavePackageArgs SaveArgs;
        SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
        const bool bSaved = UPackage::SavePackage(Pkg, BP, *Filename, SaveArgs);
        Log += bSaved ? TEXT("Saved BP_RippleManager OK.") : TEXT("Save FAILED.");
    }
    return Log;
}

FString USurfaceMaterialBlueprintLibrary::EnsureDepthCapturePowerVariable()
{
    UBlueprint* BP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/RainyWeather/Blueprints/BP_RainDepthCapture.BP_RainDepthCapture"));
    if (!BP) return TEXT("Failed to load BP_RainDepthCapture");

    const FName VarName(TEXT("PuddleSlopePower"));
    FText TargetCategory = FText::FromString(TEXT("Default"));
    for (const FBPVariableDescription& V : BP->NewVariables)
    {
        if (V.VarName == TEXT("EdgeFeatherCm"))
        {
            TargetCategory = V.Category;
            break;
        }
    }

    BP->Modify();
    int32 ExistingIdx = FBlueprintEditorUtils::FindNewVariableIndex(BP, VarName);
    if (ExistingIdx == INDEX_NONE)
    {
        FEdGraphPinType PinType;
        PinType.PinCategory = UEdGraphSchema_K2::PC_Real;
        PinType.PinSubCategory = UEdGraphSchema_K2::PC_Double;
        FBlueprintEditorUtils::AddMemberVariable(BP, VarName, PinType, TEXT("2.2"));
        ExistingIdx = FBlueprintEditorUtils::FindNewVariableIndex(BP, VarName);
    }
    if (ExistingIdx != INDEX_NONE)
    {
        FBPVariableDescription& Desc = BP->NewVariables[ExistingIdx];
        Desc.PropertyFlags &= ~CPF_DisableEditOnInstance;
        Desc.PropertyFlags |= CPF_Edit | CPF_BlueprintVisible;
        Desc.Category = TargetCategory;
        Desc.DefaultValue = TEXT("2.2");
    }

    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
    FKismetEditorUtilities::CompileBlueprint(BP);
    const bool bCompiledOk = (BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
    FString Log = FString::Printf(TEXT("Added/Updated PuddleSlopePower (Category=%s, Default=2.2); CompileStatus=%d; "), *TargetCategory.ToString(), int32(BP->Status));
    if (bCompiledOk && ExistingIdx != INDEX_NONE)
    {
        UPackage* Pkg = BP->GetOutermost();
        FString Filename = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
        FSavePackageArgs SaveArgs;
        SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
        const bool bSaved = UPackage::SavePackage(Pkg, BP, *Filename, SaveArgs);
        Log += bSaved ? TEXT("Saved BP_RainDepthCapture OK.") : TEXT("Save FAILED.");
    }
    return Log;
}

void USurfaceMaterialBlueprintLibrary::FinishAllAssetAndShaderCompilation()
{
    FAssetCompilingManager::Get().FinishAllCompilation();
    if (GShaderCompilingManager)
    {
        GShaderCompilingManager->FinishAllCompilation();
    }
}
