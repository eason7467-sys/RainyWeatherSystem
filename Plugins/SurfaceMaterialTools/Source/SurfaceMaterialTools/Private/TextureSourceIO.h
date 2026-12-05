#pragma once
#include "CoreMinimal.h"
#include "Engine/Texture2D.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/MetaData.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectHash.h"
#include "HAL/FileManager.h"

namespace TATextureIO
{
inline FString Meta(UObject*o,const TCHAR*key){return o?o->GetOutermost()->GetMetaData().GetValue(o,key):FString();}
inline void SetMeta(UObject*o,const TCHAR*key,const FString&v){o->GetOutermost()->GetMetaData().SetValue(o,key,*v);}
inline FString SourceId(UTexture2D*t){return t?t->Source.GetId().ToString()+FString::Printf(TEXT("|flip=%d"),int(t->bFlipGreenChannel)):TEXT("");}
inline bool Read(UTexture2D*t,FImage&out,FString&error)
{
    if(!t||!t->Source.IsValid()){error=TEXT("没有可用的纹理源数据");return false;}
    if(t->Source.GetNumBlocks()!=1||t->Source.GetNumLayers()!=1){error=TEXT("多块/多层/UDIM纹理不支持；请先使用普通Texture2D");return false;}
    FImage source;if(!t->Source.GetMipImage(source,0)){error=TEXT("纹理源图解码失败");return false;}
    if(source.NumSlices!=1){error=TEXT("只支持单张二维纹理");return false;}
    // Read data channels, never apply sRGB decoding to normal/roughness/height bytes.
    source.GammaSpace=EGammaSpace::Linear;
    source.CopyTo(out,ERawImageFormat::RGBA32F,EGammaSpace::Linear);return true;
}
inline bool SaveAsset(UObject*o,FString&error)
{
    UPackage*p=o->GetOutermost();FSavePackageArgs args;args.TopLevelFlags=RF_Public|RF_Standalone;args.SaveFlags=SAVE_NoError;
    const FString name=FPackageName::LongPackageNameToFilename(p->GetName(),FPackageName::GetAssetPackageExtension());
    if(!IFileManager::Get().MakeDirectory(*FPaths::GetPath(name),true)){error=TEXT("无法创建输出目录：")+FPaths::GetPath(name);return false;}
    if(!UPackage::SavePackage(p,o,*name,args)){error=TEXT("资产保存失败：")+name;return false;}return true;
}
inline UTexture2D* NewG16(const FString&packageName,int w,int h,const uint16*data,bool tileable,FString&error)
{
    if(!packageName.StartsWith(TEXT("/Game/"))||!FPackageName::IsValidLongPackageName(packageName)){error=TEXT("输出路径必须是/Game下的有效资产路径");return nullptr;}
    if(FPackageName::DoesPackageExist(packageName)){error=TEXT("同名资产已存在，未覆盖：")+packageName;return nullptr;}
    UPackage*p=FindPackage(nullptr,*packageName);
    bool containsObject=false;
    const FName assetName(*FPackageName::GetLongPackageAssetName(packageName));
    if(p){
        ForEachObjectWithPackage(p,[&containsObject,assetName](UObject*object){
            containsObject=object->IsAsset()||object->GetFName()==assetName;
            return !containsObject;
        });
    }
    if(containsObject){error=TEXT("目标内存包已有资产，已跳过：")+packageName;return nullptr;}
    if(!p)p=CreatePackage(*packageName);
    auto*t=NewObject<UTexture2D>(p,*FPackageName::GetLongPackageAssetName(packageName),RF_Public|RF_Standalone|RF_Transactional);
    t->Source.Init(w,h,1,1,TSF_G16,reinterpret_cast<const uint8*>(data));
    // Default to TC_Default (SAMPLERTYPE_LinearColor) for Height/Roughness; caller sets TC_Grayscale when target sampler is LinearGrayscale.
    t->SRGB=false;t->CompressionSettings=TC_Default;t->CompressionNone=true;
    t->MipGenSettings=TMGS_FromTextureGroup;t->AddressX=t->AddressY=tileable?TA_Wrap:TA_Clamp;
    t->PostEditChange();t->MarkPackageDirty();FAssetRegistryModule::AssetCreated(t);return t;
}
}
