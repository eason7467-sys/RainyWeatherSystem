#include "PuddleMaskEditorLibrary.h"
#include "PuddleMaskAsset.h"
#include "PuddleMaskController.h"
#include "PuddleUVBindingComponent.h"
#include "PuddleUVSurface.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Async/ParallelFor.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "ObjectTools.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture2D.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialFunctionInterface.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionNamedReroute.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "MaterialEditingLibrary.h"
#include "Misc/PackageName.h"
#include "HAL/FileManager.h"
#include "UObject/SavePackage.h"
#include "UObject/Package.h"

static const TCHAR* ParentPath = TEXT("/Game/RainyWeather/Materials/Master/M_Opaque.M_Opaque");
static const TCHAR* CollectionPath = TEXT("/Game/RainyWeather/MPC/MPC_Weather.MPC_Weather");
static const TCHAR* Marker = TEXT("TA.PuddleMask.SpatialRegion.v1");

static bool SaveObject(UObject* Object)
{
    const FString File = FPackageName::LongPackageNameToFilename(Object->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true);
    FSavePackageArgs Args; Args.TopLevelFlags = RF_Public | RF_Standalone;
    return UPackage::SavePackage(Object->GetOutermost(), Object, *File, Args);
}

FString UPuddleMaskEditorLibrary::InspectMaterial()
{
    auto* Material = LoadObject<UMaterial>(nullptr, ParentPath);
    if (!Material) return TEXT("ERROR: M_PuddleSurface unavailable");
    FString Result;
    for (UMaterialExpression* Expression : Material->GetExpressions())
    {
        Result+=Expression->GetName()+TEXT(" type=")+Expression->GetClass()->GetName()+TEXT(" desc=")+Expression->Desc+TEXT("\n");
        if(auto* Scalar=Cast<UMaterialExpressionScalarParameter>(Expression))Result+=FString::Printf(TEXT("  parameter=%s default=%g\n"),*Scalar->ParameterName.ToString(),Scalar->DefaultValue);
        if(auto* Parameter=Cast<UMaterialExpressionCollectionParameter>(Expression))Result+=TEXT("  collection=")+(Parameter->Collection?Parameter->Collection->GetPathName():TEXT("null"))+TEXT(" parameter=")+Parameter->ParameterName.ToString()+TEXT("\n");
        for(FExpressionInputIterator It(Expression);It;++It)
        {
            if(It->Expression)Result+=TEXT("  ")+Expression->GetInputName(It.Index).ToString()+TEXT(" <- ")+It->Expression->GetName()+TEXT("\n");
        }
        if (auto* Named = Cast<UMaterialExpressionNamedRerouteDeclaration>(Expression))
            Result += Named->GetPathName() + TEXT(" name=") + Named->Name.ToString() + TEXT("\n");
        if (auto* Custom = Cast<UMaterialExpressionCustom>(Expression))
        {
            Result+=TEXT("code=")+Custom->Code+TEXT("\n");
            Result += Custom->GetPathName() + TEXT(" custom=") + Custom->Description + TEXT(" inputs=");
            for (auto& Input : Custom->Inputs) Result += Input.InputName.ToString() + TEXT(",");
            Result += TEXT("\n");
        }
    }
    int32 Regions=0,WithoutPaint=0;
    for(UMaterialExpression* Expression:Material->GetExpressions())if(auto* Custom=Cast<UMaterialExpressionCustom>(Expression))for(auto& Input:Custom->Inputs)if(Input.InputName==TEXT("Region"))
    {
        ++Regions;TSet<UMaterialExpression*> Seen;TArray<UMaterialExpression*> Queue;if(Input.Input.Expression)Queue.Add(Input.Input.Expression);bool Found=false;
        while(!Queue.IsEmpty())
        {
            auto* E=Queue.Pop();if(Seen.Contains(E))continue;Seen.Add(E);
            if(auto* C=Cast<UMaterialExpressionCustom>(E))if(C->Description==Marker){Found=true;continue;}
            for(FExpressionInputIterator It(E);It;++It)if(It->Expression)Queue.Add(It->Expression);
        }
        WithoutPaint+=!Found;
    }
    Result+=FString::Printf(TEXT("REGION_AUDIT inputs=%d without_paint=%d\n"),Regions,WithoutPaint);
    return Result;
}

FString UPuddleMaskEditorLibrary::InstallMaterialInterface()
{
    auto* Material = LoadObject<UMaterial>(nullptr, ParentPath);
    if (!Material) return TEXT("ERROR: M_PuddleSurface unavailable");
    TArray<UMaterialExpression*> Sources,OriginalExpressions;
    bool Installed=false;
    for (UMaterialExpression* Expression : Material->GetExpressions())
    {
        OriginalExpressions.Add(Expression);
        if (auto* Custom = Cast<UMaterialExpressionCustom>(Expression))
        {
            if (Custom->Description == Marker) Installed=true;
            if(Custom->Inputs.Num()==4 && Custom->Inputs[0].InputName==TEXT("P") && Custom->Inputs[1].InputName==TEXT("Center") && Custom->Inputs[2].InputName==TEXT("HalfExtent") && Custom->Inputs[3].InputName==TEXT("Feather") && Custom->Code.Contains(TEXT("NearestFaceMargin"))) Sources.AddUnique(Custom);
        }
        if (auto* FuncCall = Cast<UMaterialExpressionMaterialFunctionCall>(Expression))
            if (FuncCall->MaterialFunction && FuncCall->MaterialFunction->GetFName() == TEXT("MF_SoftBoxMask")) Sources.AddUnique(FuncCall);
        if (auto* Named = Cast<UMaterialExpressionNamedRerouteDeclaration>(Expression))
            if (Named->Name == TEXT("BasinMask") && Named->Input.Expression) Sources.AddUnique(Named->Input.Expression);
    }
    if (!Installed && Sources.IsEmpty()) return TEXT("ERROR: no recognized spatial Basin source. Material unchanged; inspect graph first.");

    const FString BackupPackage = TEXT("/Game/RainyWeather/PuddleMasks/_Backup/M_Opaque_") + FDateTime::UtcNow().ToString(TEXT("%Y%m%d_%H%M%S"));
    auto* Backup = DuplicateObject<UMaterial>(Material, CreatePackage(*BackupPackage), *FPackageName::GetLongPackageAssetName(BackupPackage));
    Backup->SetFlags(RF_Public | RF_Standalone);
    FAssetRegistryModule::AssetCreated(Backup);
    if (!SaveObject(Backup)) return TEXT("ERROR: failed to save material backup");

    auto* Collection = LoadObject<UMaterialParameterCollection>(nullptr, CollectionPath);
    if (!Collection) return TEXT("ERROR: required weather collection unavailable");
    if(!Collection->GetParameterId(TEXT("PaintMaskEnabled")).IsValid())
    {
        FString CollectionBackup=TEXT("/Game/RainyWeather/PuddleMasks/_Backup/MPC_Weather_")+FDateTime::UtcNow().ToString(TEXT("%Y%m%d_%H%M%S"));
        auto* SavedCollection=DuplicateObject<UMaterialParameterCollection>(Collection,CreatePackage(*CollectionBackup),*FPackageName::GetLongPackageAssetName(CollectionBackup));SavedCollection->SetFlags(RF_Public|RF_Standalone);FAssetRegistryModule::AssetCreated(SavedCollection);if(!SaveObject(SavedCollection))return TEXT("ERROR: weather collection backup failed");
        Collection->Modify();
        FCollectionScalarParameter Enabled; Enabled.ParameterName = TEXT("PaintMaskEnabled"); Enabled.Id = FGuid::NewGuid(); Enabled.DefaultValue = 0;
        Collection->ScalarParameters.Add(Enabled);
        for (const TCHAR* Name : {TEXT("PaintMaskMinXY"), TEXT("PaintMaskSizeXY")})
        {
            FCollectionVectorParameter Parameter; Parameter.ParameterName = Name; Parameter.Id = FGuid::NewGuid();
            Parameter.DefaultValue = Name == FString(TEXT("PaintMaskSizeXY")) ? FLinearColor(2000, 2000, 0, 0) : FLinearColor(-1000, -1000, 0, 0);
            if(!Collection->GetParameterId(Name).IsValid())Collection->VectorParameters.Add(Parameter);
        }
        Collection->PostEditChange();Collection->MarkPackageDirty();
        if (!SaveObject(Collection)) return TEXT("ERROR: collection save failed");
    }
    if(Installed)
    {
        for(UMaterialExpression* E:OriginalExpressions)
        {
            if(auto* T=Cast<UMaterialExpressionTextureObjectParameter>(E))if(T->ParameterName==TEXT("PuddleRegionMask")){T->SamplerType=SAMPLERTYPE_LinearGrayscale;}
            if(auto* P=Cast<UMaterialExpressionCollectionParameter>(E))if(P->ParameterName.ToString().StartsWith(TEXT("PaintMask"))){P->Collection=Collection;P->ParameterId=Collection->GetParameterId(P->ParameterName);}
        }
        Material->PostEditChange();UMaterialEditingLibrary::RecompileMaterial(Material);if(!SaveObject(Material))return TEXT("ERROR: interface migration save failed");
        return TEXT("OK: interface verified; independent PaintMask fields share the existing weather MPC to respect UE two-collection limit");
    }
    auto* Black = LoadObject<UTexture2D>(nullptr, TEXT("/Game/RainyWeather/Textures/Masks/T_PuddleMask_Black.T_PuddleMask_Black"));
    if (!Black)
    {
        Black = NewObject<UTexture2D>(CreatePackage(TEXT("/Game/RainyWeather/Textures/Masks/T_PuddleMask_Black")), TEXT("T_PuddleMask_Black"), RF_Public | RF_Standalone);
        const uint8 Pixel = 0;
        Black->Source.Init(1, 1, 1, 1, TSF_G8, &Pixel);
        Black->SRGB = false; Black->CompressionSettings = TC_Grayscale; Black->CompressionNone = true;
        Black->AddressX = Black->AddressY = TA_Clamp;
        Black->PostEditChange(); FAssetRegistryModule::AssetCreated(Black);
        if (!SaveObject(Black)) return TEXT("ERROR: fallback texture save failed");
    }

    Material->Modify();
    int32 Rewired=0;
    for(UMaterialExpression* Basin:Sources)
    {
    Basin->Modify();
    auto Add = [Material,Basin](UClass* Type, int32 X, int32 Y) { auto* E=UMaterialEditingLibrary::CreateMaterialExpression(Material, Type, X, Y);E->SubgraphExpression=Basin->SubgraphExpression;return E; };
    const int32 X = Basin->MaterialExpressionEditorX - 900, Y = Basin->MaterialExpressionEditorY + 600;
    auto* Position = CastChecked<UMaterialExpressionWorldPosition>(Add(UMaterialExpressionWorldPosition::StaticClass(), X, Y));
    auto* Texture = CastChecked<UMaterialExpressionTextureObjectParameter>(Add(UMaterialExpressionTextureObjectParameter::StaticClass(), X, Y + 150));
    Texture->ParameterName = TEXT("PuddleRegionMask"); Texture->Texture = Black; Texture->SamplerType = SAMPLERTYPE_LinearGrayscale;
    Texture->ExpressionGUID = FGuid::NewGuid();
    auto MakeParameter = [&](const TCHAR* Name, int32 Offset)
    {
        auto* Parameter = CastChecked<UMaterialExpressionCollectionParameter>(Add(UMaterialExpressionCollectionParameter::StaticClass(), X, Y + Offset));
        Parameter->Collection = Collection; Parameter->ParameterName = Name;
        Parameter->ParameterId = Collection->GetParameterId(Name);
        return Parameter;
    };
    auto* Min = MakeParameter(TEXT("PaintMaskMinXY"), 300);
    auto* Size = MakeParameter(TEXT("PaintMaskSizeXY"), 450);
    auto* Enabled = MakeParameter(TEXT("PaintMaskEnabled"), 600);
    auto* Custom = CastChecked<UMaterialExpressionCustom>(Add(UMaterialExpressionCustom::StaticClass(), X + 500, Y));
    Custom->Description = Marker; Custom->OutputType = CMOT_Float1;
    Custom->Inputs.Reset();
    Custom->Code = TEXT("if(Enabled<0.5)return saturate(Legacy);\nfloat2 uv=(PositionWS.xy-MinXY.xy)/max(SizeXY.xy,float2(1,1));\nif(any(uv<0)||any(uv>=1))return 0;\nreturn saturate(Texture2DSampleLevel(Mask,MaskSampler,uv,0).r);");
    auto Input = [Custom](FName Name, UMaterialExpression* Expression)
    {
        FCustomInput Value; Value.InputName = Name; Value.Input.Expression = Expression; Custom->Inputs.Add(Value);
    };
    FCustomInput Legacy; Legacy.InputName = TEXT("Legacy"); Legacy.Input.Expression = Basin; Custom->Inputs.Add(Legacy);
    Input(TEXT("PositionWS"), Position); Input(TEXT("Mask"), Texture); Input(TEXT("MinXY"), Min); Input(TEXT("SizeXY"), Size); Input(TEXT("Enabled"), Enabled);
    for(UMaterialExpression* Consumer:OriginalExpressions)
        for(FExpressionInputIterator It(Consumer);It;++It)
            if(It->Expression==Basin) {Consumer->Modify();It->Expression=Custom;++Rewired;}
    Custom->PostEditChange(); Texture->PostEditChange();
    }
    Material->PostEditChange(); Material->MarkPackageDirty();
    UMaterialEditingLibrary::RecompileMaterial(Material);
    if (!SaveObject(Material)) return TEXT("ERROR: material save failed; backup=") + BackupPackage;
    return FString::Printf(TEXT("OK: %d spatial sources, %d outgoing links switched before existing slope/shelter; backup=%s"),Sources.Num(),Rewired,*BackupPackage);
}

FString UPuddleMaskEditorLibrary::ValidateSavedMask(UPuddleMaskAsset* Asset)
{
    return Asset && Asset->IsValidMask() ? TEXT("OK") : TEXT("ERROR: invalid saved mask");
}

FString UPuddleMaskEditorLibrary::ListSceneUVMasks()
{
    UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    if (!World) return TEXT("ERROR: no active editor world");

    FString Out;
    int32 Count = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!Actor) continue;
        TArray<UPuddleUVBindingComponent*> Comps;
        Actor->GetComponents<UPuddleUVBindingComponent>(Comps);
        for (UPuddleUVBindingComponent* Comp : Comps)
        {
            if (!Comp) continue;
            UPuddleMaskAsset* Asset = Comp->Mask.Get();
            int32 NonZero = 0;
            int32 MaxVal = 0;
            if (Asset && Asset->IsValidMask())
            {
                for (uint8 P : Asset->Pixels)
                {
                    if (P > 0) { ++NonZero; if (P > MaxVal) MaxVal = P; }
                }
            }
            const double Ratio = (Asset && Asset->Pixels.Num() > 0) ? (100.0 * double(NonZero) / double(Asset->Pixels.Num())) : 0.0;
            Out += FString::Printf(TEXT("[%d] Actor=%s | Comp=%s | Asset=%s | Res=%d | UV=%d | Painted=%.2f%% (max=%d)\n"),
                Count++,
                *Actor->GetActorLabel(),
                *Comp->GetName(),
                Asset ? *Asset->GetPathName() : TEXT("None"),
                Asset ? Asset->Resolution : 0,
                Asset ? Asset->UVChannel : -1,
                Ratio,
                MaxVal);
        }
    }
    if (Count == 0) return TEXT("INFO: no UPuddleUVBindingComponent found in current level");
    return Out;
}

FString UPuddleMaskEditorLibrary::ExportMaskToPng(UPuddleMaskAsset* Asset, const FString& OutPngPath)
{
    if (!Asset || !Asset->IsValidMask())
    {
        return TEXT("ERROR: invalid UPuddleMaskAsset");
    }
    IImageWrapperModule& ImgMod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
    TSharedPtr<IImageWrapper> Wrapper = ImgMod.CreateImageWrapper(EImageFormat::PNG);
    if (!Wrapper.IsValid())
    {
        return TEXT("ERROR: failed to create PNG ImageWrapper");
    }
    if (!Wrapper->SetRaw(Asset->Pixels.GetData(), Asset->Pixels.Num(), Asset->Resolution, Asset->Resolution, ERGBFormat::Gray, 8))
    {
        return TEXT("ERROR: ImageWrapper SetRaw failed");
    }
    const TArray64<uint8>& PngData = Wrapper->GetCompressed(0);
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutPngPath), true);
    if (!FFileHelper::SaveArrayToFile(PngData, *OutPngPath))
    {
        return FString::Printf(TEXT("ERROR: failed to write PNG to %s"), *OutPngPath);
    }
    int32 NonZero = 0;
    for (uint8 P : Asset->Pixels) if (P > 0) ++NonZero;
    return FString::Printf(TEXT("OK: exported %dx%d mask (%d painted px) -> %s"), Asset->Resolution, Asset->Resolution, NonZero, *OutPngPath);
}

FString UPuddleMaskEditorLibrary::ImportMaskFromPng(UPuddleMaskAsset* Asset, const FString& InPngPath, bool bSaveAsset)
{
    if (!Asset || Asset->Resolution <= 0)
    {
        return TEXT("ERROR: invalid UPuddleMaskAsset");
    }
    TArray<uint8> FileData;
    if (!FFileHelper::LoadFileToArray(FileData, *InPngPath))
    {
        return FString::Printf(TEXT("ERROR: cannot read %s"), *InPngPath);
    }
    IImageWrapperModule& ImgMod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
    const EImageFormat Format = ImgMod.DetectImageFormat(FileData.GetData(), FileData.Num());
    TSharedPtr<IImageWrapper> Wrapper = ImgMod.CreateImageWrapper(Format != EImageFormat::Invalid ? Format : EImageFormat::PNG);
    if (!Wrapper.IsValid() || !Wrapper->SetCompressed(FileData.GetData(), FileData.Num()))
    {
        return FString::Printf(TEXT("ERROR: invalid image format %s"), *InPngPath);
    }

    const int32 SrcW = Wrapper->GetWidth();
    const int32 SrcH = Wrapper->GetHeight();
    TArray<uint8> GrayRaw;
    if (!Wrapper->GetRaw(ERGBFormat::Gray, 8, GrayRaw) || GrayRaw.Num() != SrcW * SrcH)
    {
        // Fallback via RGBA8 -> R channel
        TArray<uint8> RgbaRaw;
        if (!Wrapper->GetRaw(ERGBFormat::RGBA, 8, RgbaRaw) || RgbaRaw.Num() != SrcW * SrcH * 4)
        {
            return TEXT("ERROR: failed to decode PNG pixels");
        }
        GrayRaw.SetNumUninitialized(SrcW * SrcH);
        for (int32 i = 0; i < SrcW * SrcH; ++i)
        {
            GrayRaw[i] = RgbaRaw[i * 4];
        }
    }

    const int32 DstRes = Asset->Resolution;
    Asset->Modify();
    Asset->Pixels.SetNumUninitialized(DstRes * DstRes);
    if (SrcW == DstRes && SrcH == DstRes)
    {
        FMemory::Memcpy(Asset->Pixels.GetData(), GrayRaw.GetData(), DstRes * DstRes);
    }
    else
    {
        // Bilinear resample to Asset->Resolution
        for (int32 y = 0; y < DstRes; ++y)
        {
            const float fy = (DstRes > 1) ? (float(y) * float(SrcH - 1) / float(DstRes - 1)) : 0.0f;
            const int32 y0 = FMath::Clamp(FMath::FloorToInt(fy), 0, SrcH - 1);
            const int32 y1 = FMath::Clamp(y0 + 1, 0, SrcH - 1);
            const float wy = fy - float(y0);
            for (int32 x = 0; x < DstRes; ++x)
            {
                const float fx = (DstRes > 1) ? (float(x) * float(SrcW - 1) / float(DstRes - 1)) : 0.0f;
                const int32 x0 = FMath::Clamp(FMath::FloorToInt(fx), 0, SrcW - 1);
                const int32 x1 = FMath::Clamp(x0 + 1, 0, SrcW - 1);
                const float wx = fx - float(x0);
                const float v00 = float(GrayRaw[y0 * SrcW + x0]);
                const float v10 = float(GrayRaw[y0 * SrcW + x1]);
                const float v01 = float(GrayRaw[y1 * SrcW + x0]);
                const float v11 = float(GrayRaw[y1 * SrcW + x1]);
                const float v = FMath::Lerp(FMath::Lerp(v00, v10, wx), FMath::Lerp(v01, v11, wx), wy);
                Asset->Pixels[y * DstRes + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(v), 0, 255));
            }
        }
    }
    Asset->MarkPackageDirty();

    int32 Reloaded = 0;
    if (UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr)
    {
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            if (!(*It)) continue;
            TArray<UPuddleUVBindingComponent*> Comps;
            (*It)->GetComponents<UPuddleUVBindingComponent>(Comps);
            for (UPuddleUVBindingComponent* Comp : Comps)
            {
                if (Comp && Comp->Mask.Get() == Asset)
                {
                    Comp->ReloadMask();
                    ++Reloaded;
                }
            }
        }
    }

    bool bSaved = false;
    if (bSaveAsset)
    {
        bSaved = SaveObject(Asset);
    }
    return FString::Printf(TEXT("OK: imported %dx%d -> %dx%d | ReloadedBindings=%d | Saved=%s"),
        SrcW, SrcH, DstRes, DstRes, Reloaded, bSaved ? TEXT("true") : TEXT("false"));
}

namespace
{
    struct FWorldPuddleDef
    {
        double X = 0.0, Y = 0.0;
        double Rx = 180.0, Ry = 120.0;
        double CosA = 1.0, SinA = 0.0;
        double Feather = 35.0;
        double Value = 1.0;
        double NoiseAmp = 0.28;
        double Seed = 1.0;
        double MaxR = 260.0;
    };

    static inline float Hash2D(int32 ix, int32 iy)
    {
        uint32 h = uint32(ix) * 374761393u + uint32(iy) * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return float((h ^ (h >> 16)) & 0x00FFFFFFu) / 16777215.0f;
    }

    static inline float ValueNoise2D(float x, float y)
    {
        const int32 ix = FMath::FloorToInt(x);
        const int32 iy = FMath::FloorToInt(y);
        const float fx = x - float(ix);
        const float fy = y - float(iy);
        const float ux = fx * fx * (3.0f - 2.0f * fx);
        const float uy = fy * fy * (3.0f - 2.0f * fy);
        const float a = Hash2D(ix, iy);
        const float b = Hash2D(ix + 1, iy);
        const float c = Hash2D(ix, iy + 1);
        const float d = Hash2D(ix + 1, iy + 1);
        return FMath::Lerp(FMath::Lerp(a, b, ux), FMath::Lerp(c, d, ux), uy);
    }

    static inline float FbmNoise2D(float x, float y)
    {
        float sum = 0.0f;
        float amp = 0.55f;
        float freq = 1.0f;
        for (int32 i = 0; i < 3; ++i)
        {
            sum += amp * (ValueNoise2D(x * freq, y * freq) * 2.0f - 1.0f);
            freq *= 2.13f;
            amp *= 0.48f;
        }
        return sum;
    }

    static inline float EvalWorldPuddleField(double wx, double wy, float BaseMin, float BaseMax, const TArray<FWorldPuddleDef>& Puddles)
    {
        // Continuous world-space macro micro-terrain undulation (so flat streets have dry crowns ~0.26 and damp dips ~0.54)
        float baseVal = BaseMin;
        if (BaseMax > BaseMin + 0.001f)
        {
            const float macro1 = FbmNoise2D(float(wx / 1150.0 + 3.1), float(wy / 1150.0 - 5.7)); // ~11.5m wave
            const float macro2 = FbmNoise2D(float(wx / 420.0 - 8.3), float(wy / 420.0 + 2.9));   // ~4.2m wave
            const float micro  = FbmNoise2D(float(wx / 150.0 + 1.7), float(wy / 150.0 + 9.1));   // ~1.5m detail
            const float h = FMath::Clamp(0.50f + 0.38f * macro1 + 0.22f * macro2 + 0.08f * micro, 0.0f, 1.0f);
            const float sh = h * h * (3.0f - 2.0f * h);
            baseVal = FMath::Lerp(BaseMin, BaseMax, sh);
        }

        float best = baseVal;
        for (const FWorldPuddleDef& P : Puddles)
        {
            const double dx = wx - P.X;
            const double dy = wy - P.Y;
            if (FMath::Abs(dx) > P.MaxR || FMath::Abs(dy) > P.MaxR) continue;
            const double lx = dx * P.CosA + dy * P.SinA;
            const double ly = -dx * P.SinA + dy * P.CosA;
            const double nx = lx / FMath::Max(P.Rx, 1.0);
            const double ny = ly / FMath::Max(P.Ry, 1.0);
            const double dist = FMath::Sqrt(nx * nx + ny * ny);
            if (dist > 1.65) continue;

            // Organic world-space domain warp (shared seamlessly across tile boundaries)
            const float n1 = FbmNoise2D(float(wx / 190.0 + P.Seed * 13.7), float(wy / 190.0 - P.Seed * 7.3));
            const float n2 = FbmNoise2D(float(wx / 68.0 - P.Seed * 4.1), float(wy / 68.0 + P.Seed * 11.9));
            const double warped = dist + double(n1) * P.NoiseAmp + double(n2) * (P.NoiseAmp * 0.35);

            const double fNorm = FMath::Clamp(P.Feather / FMath::Max(FMath::Min(P.Rx, P.Ry), 10.0), 0.06, 0.45);
            const double t = FMath::Clamp((1.0 + fNorm - warped) / (2.0 * fNorm), 0.0, 1.0);
            const double s = t * t * (3.0 - 2.0 * t);
            const float val = float(FMath::Lerp(double(baseVal), P.Value, s));
            if (val > best) best = val;
        }
        return FMath::Clamp(best, 0.0f, 1.0f);
    }
}

FString UPuddleMaskEditorLibrary::BakeWorldPuddleLayout(const FString& SpecJsonPath, const FString& PreviewPngPath)
{
    UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    if (!World) return TEXT("ERROR: no active editor world");

    FString InstallMsg;
    if (!PuddleUV::InstallMaterial(InstallMsg))
    {
        return FString::Printf(TEXT("ERROR: InstallMaterial failed: %s"), *InstallMsg);
    }

    FString JsonStr;
    if (!FFileHelper::LoadFileToString(JsonStr, *SpecJsonPath))
    {
        return FString::Printf(TEXT("ERROR: cannot read spec json: %s"), *SpecJsonPath);
    }

    TSharedPtr<FJsonObject> Root;
    TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        return TEXT("ERROR: invalid spec json");
    }

    const float BaseValue = float(Root->HasField(TEXT("base_value")) ? Root->GetNumberField(TEXT("base_value")) : 0.40);
    const float BaseMin = float(Root->HasField(TEXT("base_min")) ? Root->GetNumberField(TEXT("base_min")) : BaseValue);
    const float BaseMax = float(Root->HasField(TEXT("base_max")) ? Root->GetNumberField(TEXT("base_max")) : BaseValue);
    const uint8 BaseByte = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(BaseValue * 255.0f), 0, 255));
    const double MaxWalkableZ = Root->HasField(TEXT("max_walkable_z")) ? Root->GetNumberField(TEXT("max_walkable_z")) : 280.0;
    const bool bBindSharedBase = Root->HasField(TEXT("bind_shared_base")) ? Root->GetBoolField(TEXT("bind_shared_base")) : true;

    TArray<FString> GroundPrefixes;
    if (const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr; Root->TryGetArrayField(TEXT("ground_prefixes"), Arr) && Arr)
    {
        for (const auto& V : *Arr) GroundPrefixes.Add(V->AsString());
    }
    if (GroundPrefixes.IsEmpty())
    {
        GroundPrefixes = { TEXT("SM_StoneFloor_"), TEXT("SM_PebbleFloor_"), TEXT("SM_DirtPatch_"), TEXT("SM_StoneFloorDeco_"), TEXT("SM_StoneStep_") };
    }

    TArray<FWorldPuddleDef> Puddles;
    if (const TArray<TSharedPtr<FJsonValue>>* PArr = nullptr; Root->TryGetArrayField(TEXT("puddles"), PArr) && PArr)
    {
        int32 Idx = 0;
        for (const auto& V : *PArr)
        {
            const TSharedPtr<FJsonObject> Obj = V->AsObject();
            if (!Obj.IsValid()) continue;
            FWorldPuddleDef P;
            P.X = Obj->GetNumberField(TEXT("x"));
            P.Y = Obj->GetNumberField(TEXT("y"));
            P.Rx = Obj->HasField(TEXT("rx")) ? Obj->GetNumberField(TEXT("rx")) : 180.0;
            P.Ry = Obj->HasField(TEXT("ry")) ? Obj->GetNumberField(TEXT("ry")) : 120.0;
            const double AngleRad = FMath::DegreesToRadians(Obj->HasField(TEXT("angle")) ? Obj->GetNumberField(TEXT("angle")) : 0.0);
            P.CosA = FMath::Cos(AngleRad);
            P.SinA = FMath::Sin(AngleRad);
            P.Feather = Obj->HasField(TEXT("feather")) ? Obj->GetNumberField(TEXT("feather")) : 38.0;
            P.Value = Obj->HasField(TEXT("value")) ? Obj->GetNumberField(TEXT("value")) : 1.0;
            P.NoiseAmp = Obj->HasField(TEXT("noise_amp")) ? Obj->GetNumberField(TEXT("noise_amp")) : 0.28;
            P.Seed = Obj->HasField(TEXT("seed")) ? Obj->GetNumberField(TEXT("seed")) : double(++Idx);
            P.MaxR = FMath::Max(P.Rx, P.Ry) * 1.65 + P.Feather + 40.0;
            Puddles.Add(P);
        }
    }

    const FString MapName = World->GetMapName();
    const FString BaseFolder = FString::Printf(TEXT("/Game/RainyWeather/PuddleMasks/%s"), *MapName);

    // Cache prepared (PaintMesh, UVChannel) per original StaticMesh so repeated 650k-tri floors never re-prepare!
    TMap<UStaticMesh*, TPair<UStaticMesh*, int32>> MeshPrepCache;
    TSet<UStaticMesh*> FailedMeshes;
    // Cache FPuddleUVSurface per (StaticMesh, UVChannel) so repeated floor meshes rasterize only once!
    TMap<TPair<UStaticMesh*, int32>, TSharedPtr<FPuddleUVSurface>> SurfaceCache;
    auto GetSurface = [&](UStaticMesh* Mesh, int32 Channel, FString& Err) -> TSharedPtr<FPuddleUVSurface>
    {
        const TPair<UStaticMesh*, int32> Key(Mesh, Channel);
        if (TSharedPtr<FPuddleUVSurface>* Found = SurfaceCache.Find(Key)) return *Found;
        TSharedPtr<FPuddleUVSurface> S = MakeShared<FPuddleUVSurface>();
        if (!S->Build(Mesh, Channel, Err) || !S->Raster(2048, Err))
        {
            return nullptr;
        }
        SurfaceCache.Add(Key, S);
        return S;
    };

    // Cache shared 2048 uniform 0.60 UPuddleMaskAsset per UStaticMesh (for pure-base tiles outside puddles)
    TMap<UStaticMesh*, UPuddleMaskAsset*> SharedBaseMasks;
    auto GetSharedBaseMask = [&](UStaticMesh* Mesh) -> UPuddleMaskAsset*
    {
        if (UPuddleMaskAsset** Found = SharedBaseMasks.Find(Mesh)) return *Found;
        const FString AssetName = TEXT("PM_Base060_") + ObjectTools::SanitizeObjectName(Mesh->GetName());
        const FString PkgPath = BaseFolder + TEXT("/Base060/") + AssetName;
        UPuddleMaskAsset* Asset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!Asset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            Asset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(Asset);
        }
        Asset->Modify();
        Asset->FormatVersion = 2;
        Asset->Resolution = 2048;
        Asset->bMeshUV = true;
        Asset->UVChannel = 0;
        Asset->MinXY = FVector2D(0.0, 0.0);
        Asset->SizeXY = FVector2D(1.0, 1.0);
        Asset->PaintMesh = Mesh;
        Asset->OriginalMesh = Mesh;
        Asset->OriginalBuildGuid = Mesh->GetLightingGuid();
        Asset->Pixels.Init(BaseByte, 2048 * 2048);
        Asset->MarkPackageDirty();
        SaveObject(Asset);
        SharedBaseMasks.Add(Mesh, Asset);
        return Asset;
    };

    int32 UniqueBakedCount = 0;
    int32 SharedBaseCount = 0;
    int32 FailedCount = 0;
    int64 TotalPuddlePixels = 0;
    TArray<FBox2D> BakedTileBoxes;
    TArray<UStaticMeshComponent*> HitComps;
    TArray<UStaticMeshComponent*> BaseComps;

    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!Actor || Actor->IsActorBeingDestroyed() || Actor->IsEditorOnly()) continue;
        TInlineComponentArray<UStaticMeshComponent*> Comps(Actor);
        for (UStaticMeshComponent* Comp : Comps)
        {
            if (!Comp || Comp->IsA<UInstancedStaticMeshComponent>()) continue;
            UStaticMesh* SM = Comp->GetStaticMesh();
            if (!SM) continue;
            const FString MName = SM->GetName();
            bool bIsGround = false;
            for (const FString& Pref : GroundPrefixes)
            {
                if (MName.StartsWith(Pref)) { bIsGround = true; break; }
            }
            if (!bIsGround) continue;
            if (!PuddleUV::HasCompatibleMaterial(Comp)) continue;

            const FBoxSphereBounds Bounds = Comp->Bounds;
            const FVector Origin = Bounds.Origin;
            const FVector Ext = Bounds.BoxExtent;

            bool bHitsPuddle = false;
            if (Origin.Z < MaxWalkableZ)
            {
                for (const FWorldPuddleDef& P : Puddles)
                {
                    const double closestX = FMath::Clamp(P.X, Origin.X - Ext.X, Origin.X + Ext.X);
                    const double closestY = FMath::Clamp(P.Y, Origin.Y - Ext.Y, Origin.Y + Ext.Y);
                    const double d2 = FMath::Square(P.X - closestX) + FMath::Square(P.Y - closestY);
                    if (d2 <= P.MaxR * P.MaxR)
                    {
                        bHitsPuddle = true;
                        break;
                    }
                }
            }
            if (bHitsPuddle) HitComps.Add(Comp);
            else if (bBindSharedBase) BaseComps.Add(Comp);
        }
    }

    // Group by StaticMesh so each 650k-tri surface is rasterized once and freed before the next mesh type!
    HitComps.Sort([](const UStaticMeshComponent& A, const UStaticMeshComponent& B)
    {
        return A.GetStaticMesh() < B.GetStaticMesh();
    });

    UStaticMesh* LastHitMesh = nullptr;
    for (UStaticMeshComponent* Comp : HitComps)
    {
        AActor* Actor = Comp->GetOwner();
        UStaticMesh* SM = Comp->GetStaticMesh();
        if (SM != LastHitMesh)
        {
            SurfaceCache.Empty();
            LastHitMesh = SM;
            UE_LOG(LogTemp, Display, TEXT("BakeWorldPuddleLayout: processing mesh group %s"), *SM->GetName());
        }
        const FBoxSphereBounds Bounds = Comp->Bounds;
        const FVector Origin = Bounds.Origin;
        const FVector Ext = Bounds.BoxExtent;
        if (true)
            {
                UPuddleUVBindingComponent* Binding = nullptr;
                UPuddleMaskAsset* Asset = nullptr;
                TSharedPtr<FPuddleUVSurface> Surf;
                FString Err;

                if (const TPair<UStaticMesh*, int32>* CachedPrep = MeshPrepCache.Find(SM))
                {
                    UStaticMesh* PaintMesh = CachedPrep->Key;
                    const int32 Channel = CachedPrep->Value;
                    Surf = GetSurface(PaintMesh, Channel, Err);
                    if (!Surf.IsValid())
                    {
                        ++FailedCount;
                        continue;
                    }
                    if (Comp->GetStaticMesh() != PaintMesh)
                    {
                        Comp->Modify();
                        Comp->SetStaticMesh(PaintMesh);
                    }
                    TArray<UPuddleUVBindingComponent*> Existing;
                    Actor->GetComponents(Existing);
                    for (UPuddleUVBindingComponent* B : Existing)
                    {
                        if (B && B->Target == Comp) { Binding = B; break; }
                    }
                    if (!Binding)
                    {
                        Actor->Modify();
                        Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
                        Actor->AddInstanceComponent(Binding);
                        Binding->RegisterComponent();
                    }
                    const FString SafeName = TEXT("PM_") + ObjectTools::SanitizeObjectName(Actor->GetActorLabel()) + TEXT("_") + Comp->GetName();
                    const FString PkgPath = BaseFolder + TEXT("/") + SafeName;
                    Asset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + SafeName));
                    if (!Asset)
                    {
                        UPackage* Pkg = CreatePackage(*PkgPath);
                        Asset = NewObject<UPuddleMaskAsset>(Pkg, *SafeName, RF_Public | RF_Standalone | RF_Transactional);
                        FAssetRegistryModule::AssetCreated(Asset);
                    }
                    Asset->Modify();
                    Asset->FormatVersion = 2;
                    Asset->Resolution = 2048;
                    Asset->bMeshUV = true;
                    Asset->UVChannel = Channel;
                    Asset->PaintMesh = PaintMesh;
                    Asset->OriginalMesh = SM;
                    Asset->OriginalBuildGuid = SM->GetLightingGuid();
                    Asset->MinXY = Surf->Min;
                    Asset->SizeXY = Surf->Size;
                    Binding->Modify();
                    Binding->Target = Comp;
                    Binding->Mask = Asset;
                    Actor->MarkPackageDirty();
                }
                else
                {
                    if (FailedMeshes.Contains(SM))
                    {
                        ++FailedCount;
                        continue;
                    }
                    if (!PuddleUV::Prepare(Comp, Binding, Err) || !Binding || !Binding->Mask)
                    {
                        FailedMeshes.Add(SM);
                        ++FailedCount;
                        UE_LOG(LogTemp, Warning, TEXT("BakeWorldPuddleLayout Prepare failed on %s: %s"), *Actor->GetActorLabel(), *Err);
                        continue;
                    }
                    Asset = Binding->Mask.Get();
                    MeshPrepCache.Add(SM, TPair<UStaticMesh*, int32>(Asset->PaintMesh.Get(), Asset->UVChannel));
                    Surf = GetSurface(Asset->PaintMesh.Get(), Asset->UVChannel, Err);
                    if (!Surf.IsValid())
                    {
                        ++FailedCount;
                        UE_LOG(LogTemp, Warning, TEXT("BakeWorldPuddleLayout Raster failed on %s: %s"), *Actor->GetActorLabel(), *Err);
                        continue;
                    }
                }

                const int32 Res = Asset->Resolution;
                Asset->Modify();
                Asset->Pixels.Init(BaseByte, Res * Res);
                const FTransform Xform = Comp->GetComponentTransform();
                const FVector2D UVMin = Surf->Min;
                const FVector2D UVSize = Surf->Size;
                const double InvRes = 1.0 / double(Res);

                TArray<uint8> PaintedMask;
                PaintedMask.Init(0, Res * Res);

                ParallelFor(Res, [&](int32 y)
                {
                    const double v = UVMin.Y + (double(y) + 0.5) * InvRes * UVSize.Y;
                    const int32 RowOffset = y * Res;
                    for (int32 x = 0; x < Res; ++x)
                    {
                        const int32 Face = Surf->TexelTriangle[RowOffset + x];
                        if (Face == INDEX_NONE) continue;
                        const double u = UVMin.X + (double(x) + 0.5) * InvRes * UVSize.X;
                        const FVector WPos = Surf->WorldAt(FVector2D(u, v), Face, Xform);
                        const float Val = EvalWorldPuddleField(WPos.X, WPos.Y, BaseMin, BaseMax, Puddles);
                        const uint8 ByteVal = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(Val * 255.0f), 0, 255));
                        Asset->Pixels[RowOffset + x] = ByteVal;
                        PaintedMask[RowOffset + x] = 1;
                    }
                });

                // 2-pixel seam dilation for puddle pixels outside UV islands so bilinear never dips
                for (int32 Pass = 0; Pass < 2; ++Pass)
                {
                    TArray<uint8> Src = Asset->Pixels;
                    TArray<uint8> SrcMask = PaintedMask;
                    ParallelFor(Res, [&](int32 y)
                    {
                        const int32 Row = y * Res;
                        for (int32 x = 0; x < Res; ++x)
                        {
                            if (SrcMask[Row + x]) continue;
                            uint8 Best = BaseByte;
                            bool Any = false;
                            for (int32 dy = -1; dy <= 1; ++dy)
                            {
                                const int32 ny = y + dy;
                                if (ny < 0 || ny >= Res) continue;
                                for (int32 dx = -1; dx <= 1; ++dx)
                                {
                                    const int32 nx = x + dx;
                                    if (nx < 0 || nx >= Res) continue;
                                    const int32 ni = ny * Res + nx;
                                    if (SrcMask[ni])
                                    {
                                        Any = true;
                                        if (Src[ni] > Best) Best = Src[ni];
                                    }
                                }
                            }
                            if (Any)
                            {
                                Asset->Pixels[Row + x] = Best;
                                PaintedMask[Row + x] = 1;
                            }
                        }
                    });
                }

                for (uint8 B : Asset->Pixels) if (B > BaseByte + 4) ++TotalPuddlePixels;
                Asset->MarkPackageDirty();
                SaveObject(Asset);
                Binding->ReloadMask();
                Binding->RefreshBinding();
                ++UniqueBakedCount;
                BakedTileBoxes.Add(FBox2D(FVector2D(Origin.X - Ext.X, Origin.Y - Ext.Y), FVector2D(Origin.X + Ext.X, Origin.Y + Ext.Y)));
            }
    }
    SurfaceCache.Empty();

    for (UStaticMeshComponent* Comp : BaseComps)
    {
        AActor* Actor = Comp->GetOwner();
        UStaticMesh* SM = Comp->GetStaticMesh();
        // Pure 0.60 base tile: attach binding pointing to shared 2048 uniform 0.60 asset (zero GPU bloat)
        UPuddleUVBindingComponent* Binding = nullptr;
        TArray<UPuddleUVBindingComponent*> Existing;
        Actor->GetComponents(Existing);
        for (UPuddleUVBindingComponent* B : Existing)
        {
            if (B && B->Target == Comp) { Binding = B; break; }
        }
        UPuddleMaskAsset* SharedAsset = GetSharedBaseMask(SM);
        if (!Binding)
        {
            Actor->Modify();
            Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
            Actor->AddInstanceComponent(Binding);
            Binding->RegisterComponent();
        }
        Binding->Modify();
        Binding->Target = Comp;
        Binding->Mask = SharedAsset;
        Actor->MarkPackageDirty();
        Binding->ReloadMask();
        Binding->RefreshBinding();
        ++SharedBaseCount;
    }

    // Export top-down preview PNG of the baked world puddle field
    if (!PreviewPngPath.IsEmpty())
    {
        const int32 PW = 1400, PH = 950;
        const double XMin = -7500.0, XMax = 6500.0;
        const double YMin = -4500.0, YMax = 5000.0;
        TArray<uint8> Rgba;
        Rgba.SetNumUninitialized(PW * PH * 4);
        ParallelFor(PH, [&](int32 py)
        {
            const double wy = YMin + (double(py) + 0.5) / double(PH) * (YMax - YMin);
            for (int32 px = 0; px < PW; ++px)
            {
                const double wx = XMin + (double(px) + 0.5) / double(PW) * (XMax - XMin);
                const float v = EvalWorldPuddleField(wx, wy, BaseMin, BaseMax, Puddles);
                const float t = FMath::Clamp((v - BaseMin) / FMath::Max(1.0f - BaseMin, 0.01f), 0.0f, 1.0f);
                // Low dry crown ~0.26 = dark charcoal; medium ~0.50 = slate; puddle 1.0 = bright cyan-blue
                const uint8 r = uint8(FMath::Lerp(34.0f, 35.0f, t));
                const uint8 g = uint8(FMath::Lerp(38.0f, 218.0f, t));
                const uint8 b = uint8(FMath::Lerp(46.0f, 255.0f, t));
                const int32 idx = (py * PW + px) * 4;
                Rgba[idx + 0] = r;
                Rgba[idx + 1] = g;
                Rgba[idx + 2] = b;
                Rgba[idx + 3] = 255;
            }
        });
        IImageWrapperModule& ImgMod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
        TSharedPtr<IImageWrapper> Wrapper = ImgMod.CreateImageWrapper(EImageFormat::PNG);
        if (Wrapper.IsValid() && Wrapper->SetRaw(Rgba.GetData(), Rgba.Num(), PW, PH, ERGBFormat::RGBA, 8))
        {
            IFileManager::Get().MakeDirectory(*FPaths::GetPath(PreviewPngPath), true);
            FFileHelper::SaveArrayToFile(Wrapper->GetCompressed(0), *PreviewPngPath);
        }
    }

    return FString::Printf(TEXT("OK: Unique2048Baked=%d | Shared2048Base060=%d (SharedAssets=%d) | Failed=%d | PuddlePx=%lld | Puddles=%d"),
        UniqueBakedCount, SharedBaseCount, SharedBaseMasks.Num(), FailedCount, TotalPuddlePixels, Puddles.Num());
}

FString UPuddleMaskEditorLibrary::BakePropSpecialMasks(const FString& PreviewDir)
{
    UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    if (!World) return TEXT("ERROR: no active editor world");

    FString InstallMsg;
    if (!PuddleUV::InstallMaterial(InstallMsg))
    {
        return FString::Printf(TEXT("ERROR: InstallMaterial failed: %s"), *InstallMsg);
    }

    const FString MapName = World->GetMapName();
    const FString PropFolder = FString::Printf(TEXT("/Game/RainyWeather/PuddleMasks/%s/Props"), *MapName);

    // Group target static mesh components by StaticMesh:
    // 1) Pillows / Cushions: geometric center pit = 1.0, surrounding puffed ridge = 0.0
    // 2) Carpets: soft organic low-gray 0.12 ~ 0.32
    // 3) StoneTrims (elevated black curb stones): thin damp film 0.15~0.28 + scattered organic micro-puddles 0.58~0.78 (like Ref Fig 3)
    // 4) DrainCovers: low-gray 0.15~0.34 (water drains through holes)
    // 5) StoneFloorDeco (circular plaza centerpiece): raised outer ring 0.30~0.45 + recessed blue floral center 0.68~1.00
    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> PillowGroups;
    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> CarpetGroups;
    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> TrimGroups;
    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> DrainGroups;
    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> DecoGroups;

    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!Actor || Actor->IsActorBeingDestroyed() || Actor->IsEditorOnly()) continue;
        TInlineComponentArray<UStaticMeshComponent*> Comps(Actor);
        for (UStaticMeshComponent* Comp : Comps)
        {
            if (!Comp || Comp->IsA<UInstancedStaticMeshComponent>()) continue;
            UStaticMesh* SM = Comp->GetStaticMesh();
            if (!SM) continue;
            if (!PuddleUV::HasCompatibleMaterial(Comp)) continue;

            const FString MName = SM->GetName();
            if (MName.Contains(TEXT("Pillow")) || MName.Contains(TEXT("Cushion")))
            {
                PillowGroups.FindOrAdd(SM).Add(Comp);
            }
            else if (MName.Contains(TEXT("Carpet")))
            {
                CarpetGroups.FindOrAdd(SM).Add(Comp);
            }
            else if (MName.StartsWith(TEXT("SM_StoneTrim_")))
            {
                TrimGroups.FindOrAdd(SM).Add(Comp);
            }
            else if (MName.StartsWith(TEXT("SM_DrainCover_")))
            {
                DrainGroups.FindOrAdd(SM).Add(Comp);
            }
            else if (MName.StartsWith(TEXT("SM_StoneFloorDeco_")))
            {
                DecoGroups.FindOrAdd(SM).Add(Comp);
            }
        }
    }

    auto SavePreviewPng = [&](UPuddleMaskAsset* Asset, const FString& FileName)
    {
        if (PreviewDir.IsEmpty() || !Asset || !Asset->IsValidMask()) return;
        ExportMaskToPng(Asset, PreviewDir / FileName);
    };

    int32 PillowActorsBound = 0;
    int32 CarpetActorsBound = 0;
    int32 FailedCount = 0;
    FString Details;

    // --- 1. Bake Pillow / Cushion Pit Masks ---
    for (auto& Pair : PillowGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;

        // Prepare first instance to get guaranteed non-overlapping PaintMesh + UVChannel
        UPuddleUVBindingComponent* FirstBinding = nullptr;
        FString Err;
        if (!PuddleUV::Prepare(Comps[0], FirstBinding, Err) || !FirstBinding || !FirstBinding->Mask)
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Pillow Prepare failed %s: %s\n"), *OriginalSM->GetName(), *Err);
            continue;
        }

        UStaticMesh* PaintMesh = FirstBinding->Mask->PaintMesh.Get();
        const int32 Channel = FirstBinding->Mask->UVChannel;
        FPuddleUVSurface Surf;
        if (!Surf.Build(PaintMesh, Channel, Err) || !Surf.Raster(1024, Err))
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Pillow Raster failed %s: %s\n"), *OriginalSM->GetName(), *Err);
            continue;
        }

        // Analyze local geometry of top-facing triangles to find exact center pit vs puffed rim
        FBox TopBox(ForceInit);
        for (const FPuddleUVTriangle& T : Surf.Triangles)
        {
            const FVector N = FVector::CrossProduct(T.P[1] - T.P[0], T.P[2] - T.P[0]).GetSafeNormal();
            if (N.Z > 0.25)
            {
                TopBox += T.P[0]; TopBox += T.P[1]; TopBox += T.P[2];
            }
        }
        const FVector Center = TopBox.GetCenter();
        const FVector HalfExt = TopBox.GetExtent();
        const double Rx = FMath::Max(HalfExt.X, 1.0);
        const double Ry = FMath::Max(HalfExt.Y, 1.0);

        double RimPeakZ = -DBL_MAX;
        double PitMinZ = DBL_MAX;
        for (const FPuddleUVTriangle& T : Surf.Triangles)
        {
            const FVector N = FVector::CrossProduct(T.P[1] - T.P[0], T.P[2] - T.P[0]).GetSafeNormal();
            if (N.Z <= 0.25) continue;
            const FVector M = (T.P[0] + T.P[1] + T.P[2]) / 3.0;
            const double r = FMath::Sqrt(FMath::Square((M.X - Center.X) / Rx) + FMath::Square((M.Y - Center.Y) / Ry));
            if (r >= 0.35 && r <= 0.80 && M.Z > RimPeakZ) RimPeakZ = M.Z;
            if (r <= 0.32 && M.Z < PitMinZ) PitMinZ = M.Z;
        }
        if (RimPeakZ <= PitMinZ + 0.2)
        {
            RimPeakZ = TopBox.Max.Z;
            PitMinZ = TopBox.Min.Z;
        }
        const double PitDepthRange = FMath::Max(RimPeakZ - PitMinZ, 0.5);

        // Create shared 1024 asset for all instances of this pillow mesh
        const FString AssetName = TEXT("PM_PropPit_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 1024;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = Channel;
        SharedAsset->PaintMesh = PaintMesh;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = Surf.Min;
        SharedAsset->SizeXY = Surf.Size;
        SharedAsset->Pixels.Init(0, Res * Res);

        const FVector2D UVMin = Surf.Min;
        const FVector2D UVSize = Surf.Size;
        const double InvRes = 1.0 / double(Res);

        ParallelFor(Res, [&](int32 y)
        {
            const double v = UVMin.Y + (double(y) + 0.5) * InvRes * UVSize.Y;
            const int32 Row = y * Res;
            for (int32 x = 0; x < Res; ++x)
            {
                const int32 Face = Surf.TexelTriangle[Row + x];
                if (Face == INDEX_NONE) continue;
                const FPuddleUVTriangle& Tri = Surf.Triangles[Face];
                const FVector N = FVector::CrossProduct(Tri.P[1] - Tri.P[0], Tri.P[2] - Tri.P[0]).GetSafeNormal();
                if (N.Z < 0.15) continue;

                const double u = UVMin.X + (double(x) + 0.5) * InvRes * UVSize.X;
                const FVector LPos = Surf.WorldAt(FVector2D(u, v), Face, FTransform::Identity);
                const double r = FMath::Sqrt(FMath::Square((LPos.X - Center.X) / Rx) + FMath::Square((LPos.Y - Center.Y) / Ry));
                if (r > 0.54) continue; // Outside center bowl -> strictly 0 (puffed ridge stays dry/wet-only, no puddle)

                // Depth below surrounding puffed rim
                const double normDepth = FMath::Clamp((RimPeakZ - LPos.Z) / PitDepthRange, 0.0, 1.0);
                // Smooth depth ramp: bottom of pit reaches 1.0, upper inner walls fade cleanly to 0.0
                const double dt = FMath::Clamp((normDepth - 0.18) / 0.45, 0.0, 1.0);
                const double depthMask = dt * dt * (3.0 - 2.0 * dt);
                // Radial guard ensuring outer ridge is strictly 0
                const double rt = FMath::Clamp((0.52 - r) / 0.24, 0.0, 1.0);
                const double radialMask = rt * rt * (3.0 - 2.0 * rt);
                const float val = float(depthMask * radialMask);
                SharedAsset->Pixels[Row + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(val * 255.0f), 0, 255));
            }
        });

        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        SavePreviewPng(SharedAsset, AssetName + TEXT(".png"));

        int32 PitPx = 0;
        for (uint8 B : SharedAsset->Pixels) if (B > 10) ++PitPx;
        Details += FString::Printf(TEXT("Pillow %s: count=%d RimPeakZ=%.2f PitMinZ=%.2f PitPx=%d\n"),
            *OriginalSM->GetName(), Comps.Num(), RimPeakZ, PitMinZ, PitPx);

        for (UStaticMeshComponent* Comp : Comps)
        {
            AActor* Actor = Comp->GetOwner();
            if (Comp->GetStaticMesh() != PaintMesh)
            {
                Comp->Modify();
                Comp->SetStaticMesh(PaintMesh);
            }
            UPuddleUVBindingComponent* Binding = nullptr;
            TArray<UPuddleUVBindingComponent*> Existing;
            Actor->GetComponents(Existing);
            for (UPuddleUVBindingComponent* B : Existing)
            {
                if (B && B->Target == Comp) { Binding = B; break; }
            }
            if (!Binding)
            {
                Actor->Modify();
                Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
                Actor->AddInstanceComponent(Binding);
                Binding->RegisterComponent();
            }
            Binding->Modify();
            Binding->Target = Comp;
            Binding->Mask = SharedAsset;
            Actor->MarkPackageDirty();
            Binding->ReloadMask();
            Binding->RefreshBinding();
            ++PillowActorsBound;
        }
    }

    // --- 2. Bake Carpet Low-Gray Masks (0.16 ~ 0.30, gentle fabric absorption feel) ---
    for (auto& Pair : CarpetGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;

        const FString AssetName = TEXT("PM_PropCarpet_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 1024;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = 0;
        SharedAsset->PaintMesh = OriginalSM;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = FVector2D(0.0, 0.0);
        SharedAsset->SizeXY = FVector2D(1.0, 1.0);
        SharedAsset->Pixels.SetNumUninitialized(Res * Res);

        ParallelFor(Res, [&](int32 y)
        {
            const float fy = (float(y) + 0.5f) / float(Res);
            const int32 Row = y * Res;
            for (int32 x = 0; x < Res; ++x)
            {
                const float fx = (float(x) + 0.5f) / float(Res);
                // Edges slightly damper (0.28), interior slightly drier (0.16) + subtle organic weave variation
                const float edgeDist = FMath::Min(FMath::Min(fx, 1.0f - fx), FMath::Min(fy, 1.0f - fy));
                const float edgeBoost = FMath::Clamp(1.0f - edgeDist / 0.22f, 0.0f, 1.0f);
                const float n = FbmNoise2D(fx * 5.5f + 2.1f, fy * 5.5f - 1.3f);
                const float val = FMath::Clamp(0.18f + 0.10f * edgeBoost + 0.05f * n, 0.12f, 0.32f);
                SharedAsset->Pixels[Row + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(val * 255.0f), 0, 255));
            }
        });

        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        SavePreviewPng(SharedAsset, AssetName + TEXT(".png"));
        Details += FString::Printf(TEXT("Carpet %s: count=%d (low-gray 0.12~0.32)\n"), *OriginalSM->GetName(), Comps.Num());

        for (UStaticMeshComponent* Comp : Comps)
        {
            AActor* Actor = Comp->GetOwner();
            UPuddleUVBindingComponent* Binding = nullptr;
            TArray<UPuddleUVBindingComponent*> Existing;
            Actor->GetComponents(Existing);
            for (UPuddleUVBindingComponent* B : Existing)
            {
                if (B && B->Target == Comp) { Binding = B; break; }
            }
            if (!Binding)
            {
                Actor->Modify();
                Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
                Actor->AddInstanceComponent(Binding);
                Binding->RegisterComponent();
            }
            Binding->Modify();
            Binding->Target = Comp;
            Binding->Mask = SharedAsset;
            Actor->MarkPackageDirty();
            Binding->ReloadMask();
            Binding->RefreshBinding();
            ++CarpetActorsBound;
        }
    }

    int32 TrimActorsBound = 0;
    int32 DrainActorsBound = 0;
    int32 DecoActorsBound = 0;

    auto BindSharedMaskToComps = [](const TArray<UStaticMeshComponent*>& Comps, UStaticMesh* PaintMesh, UPuddleMaskAsset* Asset, int32& OutCount)
    {
        for (UStaticMeshComponent* Comp : Comps)
        {
            AActor* Actor = Comp->GetOwner();
            if (PaintMesh && Comp->GetStaticMesh() != PaintMesh)
            {
                Comp->Modify();
                Comp->SetStaticMesh(PaintMesh);
            }
            UPuddleUVBindingComponent* Binding = nullptr;
            TArray<UPuddleUVBindingComponent*> Existing;
            Actor->GetComponents(Existing);
            for (UPuddleUVBindingComponent* B : Existing)
            {
                if (B && B->Target == Comp) { Binding = B; break; }
            }
            if (!Binding)
            {
                Actor->Modify();
                Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
                Actor->AddInstanceComponent(Binding);
                Binding->RegisterComponent();
            }
            Binding->Modify();
            Binding->Target = Comp;
            Binding->Mask = Asset;
            Actor->MarkPackageDirty();
            Binding->ReloadMask();
            Binding->RefreshBinding();
            ++OutCount;
        }
    };

    // --- 3. Bake Elevated Black Curb Stones (SM_StoneTrim_*: thin 0.15~0.28 + scattered organic 0.58~0.76 patches like Fig 3) ---
    int32 TrimIdx = 0;
    for (auto& Pair : TrimGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;
        ++TrimIdx;

        const FString AssetName = TEXT("PM_PropTrim_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 1024;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = 0;
        SharedAsset->PaintMesh = OriginalSM;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = FVector2D(0.0, 0.0);
        SharedAsset->SizeXY = FVector2D(1.0, 1.0);
        SharedAsset->Pixels.SetNumUninitialized(Res * Res);

        const float Seed = float(TrimIdx) * 3.7f;
        // 3 organic small micro-puddle pockets in UV space so elevated stone looks mostly damp-thin with occasional shallow pools
        const FVector4 Pockets[3] = {
            FVector4(0.24f + 0.04f * FMath::Sin(Seed), 0.34f + 0.05f * FMath::Cos(Seed), 0.13f, 0.72f),
            FVector4(0.68f + 0.05f * FMath::Cos(Seed * 1.3f), 0.58f + 0.04f * FMath::Sin(Seed * 1.1f), 0.15f, 0.76f),
            FVector4(0.47f - 0.04f * FMath::Sin(Seed * 1.7f), 0.21f + 0.04f * FMath::Cos(Seed * 0.9f), 0.11f, 0.64f)
        };

        ParallelFor(Res, [&](int32 y)
        {
            const float fy = (float(y) + 0.5f) / float(Res);
            const int32 Row = y * Res;
            for (int32 x = 0; x < Res; ++x)
            {
                const float fx = (float(x) + 0.5f) / float(Res);
                const float nBase = FbmNoise2D(fx * 6.5f + Seed, fy * 6.5f - Seed * 0.7f);
                float val = FMath::Clamp(0.21f + 0.07f * nBase, 0.14f, 0.30f);

                for (int32 k = 0; k < 3; ++k)
                {
                    const float dx = fx - Pockets[k].X;
                    const float dy = fy - Pockets[k].Y;
                    const float dist = FMath::Sqrt(dx * dx + dy * dy) / Pockets[k].Z;
                    if (dist < 1.7f)
                    {
                        const float nw = FbmNoise2D(fx * 11.0f + Seed + float(k) * 5.3f, fy * 11.0f - float(k) * 3.1f);
                        const float warped = dist + nw * 0.42f;
                        const float t = FMath::Clamp((1.22f - warped) / 0.52f, 0.0f, 1.0f);
                        const float s = t * t * (3.0f - 2.0f * t);
                        val = FMath::Max(val, FMath::Lerp(val, Pockets[k].W, s));
                    }
                }
                SharedAsset->Pixels[Row + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(val * 255.0f), 0, 255));
            }
        });

        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        if (TrimIdx == 1) SavePreviewPng(SharedAsset, AssetName + TEXT(".png"));
        Details += FString::Printf(TEXT("StoneTrim %s: count=%d (thin 0.14~0.30 + pockets 0.64~0.76)\n"), *OriginalSM->GetName(), Comps.Num());
        BindSharedMaskToComps(Comps, OriginalSM, SharedAsset, TrimActorsBound);
    }

    // --- 4. Bake Wooden Drain Covers (SM_DrainCover_01a: low-gray 0.15~0.34, water drains down) ---
    for (auto& Pair : DrainGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;

        const FString AssetName = TEXT("PM_PropDrain_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 1024;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = 0;
        SharedAsset->PaintMesh = OriginalSM;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = FVector2D(0.0, 0.0);
        SharedAsset->SizeXY = FVector2D(1.0, 1.0);
        SharedAsset->Pixels.SetNumUninitialized(Res * Res);

        ParallelFor(Res, [&](int32 y)
        {
            const float fy = (float(y) + 0.5f) / float(Res);
            const int32 Row = y * Res;
            for (int32 x = 0; x < Res; ++x)
            {
                const float fx = (float(x) + 0.5f) / float(Res);
                const float n = FbmNoise2D(fx * 7.0f + 1.4f, fy * 7.0f - 2.6f);
                const float val = FMath::Clamp(0.24f + 0.09f * n, 0.15f, 0.35f);
                SharedAsset->Pixels[Row + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(val * 255.0f), 0, 255));
            }
        });

        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        SavePreviewPng(SharedAsset, AssetName + TEXT(".png"));
        Details += FString::Printf(TEXT("DrainCover %s: count=%d (low-gray 0.15~0.35)\n"), *OriginalSM->GetName(), Comps.Num());
        BindSharedMaskToComps(Comps, OriginalSM, SharedAsset, DrainActorsBound);
    }

    // --- 5. Bake Circular Plaza Centerpiece (SM_StoneFloorDeco_06m_01a: raised outer ring 0.30~0.44, recessed blue floral disc 0.72~1.00) ---
    for (auto& Pair : DecoGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;

        UPuddleUVBindingComponent* FirstBinding = nullptr;
        FString Err;
        if (!PuddleUV::Prepare(Comps[0], FirstBinding, Err) || !FirstBinding || !FirstBinding->Mask)
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Deco Prepare failed %s: %s\n"), *OriginalSM->GetName(), *Err);
            continue;
        }
        UStaticMesh* PaintMesh = FirstBinding->Mask->PaintMesh.Get();
        const int32 Channel = FirstBinding->Mask->UVChannel;
        FPuddleUVSurface Surf;
        if (!Surf.Build(PaintMesh, Channel, Err) || !Surf.Raster(2048, Err))
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Deco Raster failed %s: %s\n"), *OriginalSM->GetName(), *Err);
            continue;
        }

        const FBox Box = PaintMesh->GetBoundingBox();
        const FVector Center = Box.GetCenter();
        const FVector HalfExt = Box.GetExtent();
        const double Radius = FMath::Max(FMath::Min(HalfExt.X, HalfExt.Y), 10.0);

        const FString AssetName = TEXT("PM_PropDecoRing_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 2048;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = Channel;
        SharedAsset->PaintMesh = PaintMesh;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = Surf.Min;
        SharedAsset->SizeXY = Surf.Size;
        SharedAsset->Pixels.Init(170, Res * Res);

        const FVector2D UVMin = Surf.Min;
        const FVector2D UVSize = Surf.Size;
        const double InvRes = 1.0 / double(Res);

        ParallelFor(Res, [&](int32 y)
        {
            const double v = UVMin.Y + (double(y) + 0.5) * InvRes * UVSize.Y;
            const int32 Row = y * Res;
            for (int32 x = 0; x < Res; ++x)
            {
                const int32 Face = Surf.TexelTriangle[Row + x];
                if (Face == INDEX_NONE) continue;
                const double u = UVMin.X + (double(x) + 0.5) * InvRes * UVSize.X;
                const FVector LPos = Surf.WorldAt(FVector2D(u, v), Face, FTransform::Identity);
                const double dx = (LPos.X - Center.X) / Radius;
                const double dy = (LPos.Y - Center.Y) / Radius;
                const double r = FMath::Sqrt(dx * dx + dy * dy);

                const float n1 = FbmNoise2D(float(dx * 2.6 + 1.7), float(dy * 2.6 - 0.9));
                const float n2 = FbmNoise2D(float(dx * 5.2 - 2.3), float(dy * 5.2 + 3.1));

                // Outer raised stone rim (r > 0.74): restrained 0.28~0.44 damp stone
                // Inner recessed floral disc (r < 0.72): lush wet 0.72~0.92 + two organic 1.0 shallow mirror pools
                const double rimBlend = FMath::Clamp((r - 0.68) / 0.14, 0.0, 1.0);
                const double rimS = rimBlend * rimBlend * (3.0 - 2.0 * rimBlend);

                float innerVal = FMath::Clamp(0.78f + 0.14f * n1 + 0.06f * n2, 0.66f, 0.94f);
                // Two organic full-1.0 pools nestled inside the recessed floral disc
                const double dPool1 = FMath::Sqrt(FMath::Square((dx + 0.22) / 0.34) + FMath::Square((dy - 0.14) / 0.28)) + double(n2) * 0.25;
                const double dPool2 = FMath::Sqrt(FMath::Square((dx - 0.24) / 0.30) + FMath::Square((dy + 0.18) / 0.26)) + double(n1) * 0.25;
                const float p1 = float(FMath::Clamp((1.15 - dPool1) / 0.45, 0.0, 1.0));
                const float p2 = float(FMath::Clamp((1.15 - dPool2) / 0.45, 0.0, 1.0));
                const float pMax = FMath::Max(p1 * p1 * (3.0f - 2.0f * p1), p2 * p2 * (3.0f - 2.0f * p2));
                innerVal = FMath::Lerp(innerVal, 1.0f, pMax);

                const float rimVal = FMath::Clamp(0.35f + 0.08f * n1, 0.26f, 0.45f);
                const float finalVal = float(FMath::Lerp(double(innerVal), double(rimVal), rimS));
                SharedAsset->Pixels[Row + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(finalVal * 255.0f), 0, 255));
            }
        });

        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        SavePreviewPng(SharedAsset, AssetName + TEXT(".png"));
        Details += FString::Printf(TEXT("DecoCenterpiece %s: count=%d (rim 0.26~0.45, floral inner 0.66~1.00)\n"), *OriginalSM->GetName(), Comps.Num());
        BindSharedMaskToComps(Comps, PaintMesh, SharedAsset, DecoActorsBound);
    }

    return FString::Printf(TEXT("OK: Pillows=%d | Carpets=%d | StoneTrims=%d | DrainCovers=%d | DecoRings=%d | Failed=%d\n%s"),
        PillowActorsBound, CarpetActorsBound, TrimActorsBound, DrainActorsBound, DecoActorsBound, FailedCount, *Details);
}

FString UPuddleMaskEditorLibrary::BakeStallCanopyMasks(const FString& PreviewDir)
{
    UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    if (!World) return TEXT("ERROR: no active editor world");

    FString InstallMsg;
    if (!PuddleUV::InstallMaterial(InstallMsg))
    {
        return FString::Printf(TEXT("ERROR: InstallMaterial failed: %s"), *InstallMsg);
    }

    const FString MapName = World->GetMapName();
    const FString PropFolder = FString::Printf(TEXT("/Game/RainyWeather/PuddleMasks/%s/Props"), *MapName);

    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> StallGroups;
    TMap<UStaticMesh*, TArray<UStaticMeshComponent*>> UmbrellaGroups;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (!Actor || Actor->IsActorBeingDestroyed() || Actor->IsEditorOnly()) continue;
        TInlineComponentArray<UStaticMeshComponent*> Comps(Actor);
        for (UStaticMeshComponent* Comp : Comps)
        {
            if (!Comp || Comp->IsA<UInstancedStaticMeshComponent>()) continue;
            UStaticMesh* SM = Comp->GetStaticMesh();
            if (!SM) continue;
            if (!PuddleUV::HasCompatibleMaterial(Comp)) continue;

            const FString MName = SM->GetName();
            if (MName.Contains(TEXT("Stall")) || MName.Contains(TEXT("MarketTent")))
            {
                StallGroups.FindOrAdd(SM).Add(Comp);
            }
            else if (MName.Contains(TEXT("Umbrela")) && !MName.Contains(TEXT("Stand")))
            {
                UmbrellaGroups.FindOrAdd(SM).Add(Comp);
            }
        }
    }

    int32 StallsBound = 0;
    int32 FailedCount = 0;
    FString Details;

    for (auto& Pair : StallGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;

        UPuddleUVBindingComponent* FirstBinding = nullptr;
        FString Err;
        if (!PuddleUV::Prepare(Comps[0], FirstBinding, Err) || !FirstBinding || !FirstBinding->Mask)
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Stall Prepare failed %s: %s\n"), *OriginalSM->GetName(), *Err);
            continue;
        }

        UStaticMesh* PaintMesh = FirstBinding->Mask->PaintMesh.Get();
        const int32 Channel = FirstBinding->Mask->UVChannel;
        FPuddleUVSurface Surf;
        if (!Surf.Build(PaintMesh, Channel, Err) || !Surf.Raster(1024, Err))
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Stall Raster failed %s: %s\n"), *OriginalSM->GetName(), *Err);
            continue;
        }

        // 1. Identify top canopy layer (upper 90cm of mesh with upward normals)
        const FBox MeshBox = PaintMesh->GetBoundingBox();
        const double CanopyMinZ = MeshBox.Max.Z - FMath::Min(MeshBox.GetSize().Z * 0.42, 95.0);
        FBox CanopyBox(ForceInit);
        for (const FPuddleUVTriangle& T : Surf.Triangles)
        {
            const FVector N = FVector::CrossProduct(T.P[1] - T.P[0], T.P[2] - T.P[0]).GetSafeNormal();
            const FVector M = (T.P[0] + T.P[1] + T.P[2]) / 3.0;
            if (N.Z > 0.30 && M.Z >= CanopyMinZ)
            {
                CanopyBox += T.P[0]; CanopyBox += T.P[1]; CanopyBox += T.P[2];
            }
        }
        if (!CanopyBox.IsValid)
        {
            ++FailedCount;
            Details += FString::Printf(TEXT("Stall no canopy geometry found: %s\n"), *OriginalSM->GetName());
            continue;
        }

        // 2. Build 64x64 top-down canopy MAX-Z heightfield (takes ONLY top cloth surface, ignoring beams/underside below!)
        const int32 GW = 64, GH = 64;
        TArray<double> GridZ; GridZ.Init(-DBL_MAX, GW * GH);
        TArray<uint8> GridValid; GridValid.Init(0, GW * GH);
        const FVector CMin = CanopyBox.Min;
        const FVector CSize = CanopyBox.GetSize();
        const double InvSX = 1.0 / FMath::Max(CSize.X, 1.0);
        const double InvSY = 1.0 / FMath::Max(CSize.Y, 1.0);

        for (const FPuddleUVTriangle& T : Surf.Triangles)
        {
            const FVector N = FVector::CrossProduct(T.P[1] - T.P[0], T.P[2] - T.P[0]).GetSafeNormal();
            if (N.Z <= 0.35) continue;
            const FVector M = (T.P[0] + T.P[1] + T.P[2]) / 3.0;
            if (M.Z < CanopyMinZ) continue;
            // Rasterize triangle bounding box into 64x64 grid taking MAX Z so top cloth always wins
            FBox TriBox(ForceInit); TriBox += T.P[0]; TriBox += T.P[1]; TriBox += T.P[2];
            const int32 x0 = FMath::Clamp(int32((TriBox.Min.X - CMin.X) * InvSX * (GW - 1)), 0, GW - 1);
            const int32 x1 = FMath::Clamp(int32((TriBox.Max.X - CMin.X) * InvSX * (GW - 1)), 0, GW - 1);
            const int32 y0 = FMath::Clamp(int32((TriBox.Min.Y - CMin.Y) * InvSY * (GH - 1)), 0, GH - 1);
            const int32 y1 = FMath::Clamp(int32((TriBox.Max.Y - CMin.Y) * InvSY * (GH - 1)), 0, GH - 1);
            for (int32 gy = y0; gy <= y1; ++gy)
            {
                for (int32 gx = x0; gx <= x1; ++gx)
                {
                    const int32 idx = gy * GW + gx;
                    if (!GridValid[idx] || M.Z > GridZ[idx])
                    {
                        GridZ[idx] = M.Z;
                        GridValid[idx] = 1;
                    }
                }
            }
        }

        // Small gap fill (2 passes)
        for (int32 Pass = 0; Pass < 2; ++Pass)
        {
            TArray<double> NextZ = GridZ;
            TArray<uint8> NextV = GridValid;
            for (int32 y = 0; y < GH; ++y)
            {
                for (int32 x = 0; x < GW; ++x)
                {
                    if (GridValid[y * GW + x]) continue;
                    double s = 0; int32 c = 0;
                    for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx)
                    {
                        const int32 nx = x + dx, ny = y + dy;
                        if (nx >= 0 && nx < GW && ny >= 0 && ny < GH && GridValid[ny * GW + nx]) { s += GridZ[ny * GW + nx]; ++c; }
                    }
                    if (c > 0) { NextZ[y * GW + x] = s / double(c); NextV[y * GW + x] = 1; }
                }
            }
            GridZ = MoveTemp(NextZ);
            GridValid = MoveTemp(NextV);
        }

        TArray<double> AllValidZ;
        for (int32 i = 0; i < GW * GH; ++i) if (GridValid[i]) AllValidZ.Add(GridZ[i]);
        AllValidZ.Sort();
        const double ZP50 = AllValidZ.Num() > 0 ? AllValidZ[AllValidZ.Num() / 2] : CanopyBox.GetCenter().Z;
        const double ZP10 = AllValidZ.Num() > 0 ? AllValidZ[int32(AllValidZ.Num() * 0.10)] : CanopyBox.Min.Z;
        const double ZP90 = AllValidZ.Num() > 0 ? AllValidZ[int32(AllValidZ.Num() * 0.90)] : CanopyBox.Max.Z;
        const double ZP15 = ZP10;
        const double ZP85 = ZP90;
        const double ZSpan = FMath::Max(ZP90 - ZP10, 1.0);

        // Save Raw Top-Down Heightfield preview (bright = high ridge/poles, dark = sagging cloth bowls)
        if (!PreviewDir.IsEmpty())
        {
            const int32 DW = 512, DH = 512;
            TArray<uint8> Gray; Gray.SetNumUninitialized(DW * DH);
            for (int32 py = 0; py < DH; ++py)
            {
                const int32 gy = FMath::Clamp(py * GH / DH, 0, GH - 1);
                for (int32 px = 0; px < DW; ++px)
                {
                    const int32 gx = FMath::Clamp(px * GW / DW, 0, GW - 1);
                    const int32 idx = gy * GW + gx;
                    const float h = GridValid[idx] ? float(FMath::Clamp((GridZ[idx] - ZP10) / ZSpan, 0.0, 1.0)) : 0.0f;
                    Gray[py * DW + px] = uint8(FMath::Clamp(FMath::RoundToInt(h * 255.0f), 0, 255));
                }
            }
            IImageWrapperModule& ImgMod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
            TSharedPtr<IImageWrapper> W = ImgMod.CreateImageWrapper(EImageFormat::PNG);
            if (W.IsValid() && W->SetRaw(Gray.GetData(), Gray.Num(), DW, DH, ERGBFormat::Gray, 8))
            {
                FFileHelper::SaveArrayToFile(W->GetCompressed(0), *(PreviewDir / (TEXT("RawHeight_") + OriginalSM->GetName() + TEXT(".png"))));
            }
        }

        // Compute mask on 64x64 grid:
        // Keep full 1.0 everywhere on the canopy, ONLY surgically erasing the small stray crescent puddle on SM_Stall_02a's center spine!
        TArray<float> ConcavityGrid;
        ConcavityGrid.Init(1.0f, GW * GH);
        const bool bIsTwoBayStall = OriginalSM->GetName().Contains(TEXT("Stall_02a"));

        if (bIsTwoBayStall)
        {
            const double HalfX = FMath::Max(CSize.X * 0.5, 1.0);
            const double HalfY = FMath::Max(CSize.Y * 0.5, 1.0);
            for (int32 y = 0; y < GH; ++y)
            {
                const double wy = CMin.Y + (double(y) + 0.5) / double(GH) * CSize.Y;
                const double cy = wy - CanopyBox.GetCenter().Y;
                for (int32 x = 0; x < GW; ++x)
                {
                    const double wx = CMin.X + (double(x) + 0.5) / double(GW) * CSize.X;
                    const double cx = wx - CanopyBox.GetCenter().X;

                    // Small elliptical eraser strictly on the center cross-beam ridge (|cy| < ~22cm, |cx| < ~46cm)
                    const double ex = cx / (HalfX * 0.62);
                    const double ey = cy / (HalfY * 0.18);
                    const double d = FMath::Sqrt(ex * ex + ey * ey);
                    const float keep = FMath::SmoothStep(0.70f, 1.15f, float(d));
                    ConcavityGrid[y * GW + x] = keep;
                }
            }
        }

        // Save 64x64 top-down concavity debug preview scaled up to 512x512 so we can visually verify!
        if (!PreviewDir.IsEmpty())
        {
            const int32 DW = 512, DH = 512;
            TArray<uint8> Gray; Gray.SetNumUninitialized(DW * DH);
            for (int32 py = 0; py < DH; ++py)
            {
                const int32 gy = FMath::Clamp(py * GH / DH, 0, GH - 1);
                for (int32 px = 0; px < DW; ++px)
                {
                    const int32 gx = FMath::Clamp(px * GW / DW, 0, GW - 1);
                    Gray[py * DW + px] = uint8(FMath::Clamp(FMath::RoundToInt(ConcavityGrid[gy * GW + gx] * 255.0f), 0, 255));
                }
            }
            IImageWrapperModule& ImgMod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
            TSharedPtr<IImageWrapper> W = ImgMod.CreateImageWrapper(EImageFormat::PNG);
            if (W.IsValid() && W->SetRaw(Gray.GetData(), Gray.Num(), DW, DH, ERGBFormat::Gray, 8))
            {
                FFileHelper::SaveArrayToFile(W->GetCompressed(0), *(PreviewDir / (TEXT("TopDown_") + OriginalSM->GetName() + TEXT(".png"))));
            }
        }

        // 3. Bake 1024 UV mask from the concavity field
        const FString AssetName = TEXT("PM_PropStall_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (PreviewDir.EndsWith(TEXT("VERIFY_ONLY")) && bIsTwoBayStall && SharedAsset && SharedAsset->IsValidMask())
        {
            const int32 Res = SharedAsset->Resolution;
            TArray<uint8> Rgba; Rgba.Init(24, Res * Res * 4);
            const FVector2D UVMin = Surf.Min, UVSize = Surf.Size;
            const double InvRes = 1.0 / double(Res);
            for (int32 y = 0; y < Res; ++y)
            {
                const double v = UVMin.Y + (double(y) + 0.5) * InvRes * UVSize.Y;
                const int32 Row = y * Res;
                for (int32 x = 0; x < Res; ++x)
                {
                    const int32 idx = (Row + x) * 4;
                    Rgba[idx + 3] = 255;
                    const int32 Face = Surf.TexelTriangle[Row + x];
                    if (Face != INDEX_NONE)
                    {
                        const FPuddleUVTriangle& Tri = Surf.Triangles[Face];
                        const FVector N = FVector::CrossProduct(Tri.P[1] - Tri.P[0], Tri.P[2] - Tri.P[0]).GetSafeNormal();
                        const double u = UVMin.X + (double(x) + 0.5) * InvRes * UVSize.X;
                        const FVector LPos = Surf.WorldAt(FVector2D(u, v), Face, FTransform::Identity);
                        if (LPos.Z >= CanopyMinZ && N.Z > 0.25)
                        {
                            Rgba[idx + 0] = 65; Rgba[idx + 1] = 65; Rgba[idx + 2] = 75; // canopy cloth
                            if (N.Z > 0.965) { Rgba[idx + 0] = 255; Rgba[idx + 1] = 230; Rgba[idx + 2] = 40; } // flat puddle-prone spot!
                        }
                    }
                    if (SharedAsset->Pixels[Row + x] < 128)
                    {
                        // Red tint where our current Mask erases to 0
                        Rgba[idx + 0] = uint8(FMath::Min(255, int32(Rgba[idx + 0]) / 2 + 128));
                        Rgba[idx + 1] = uint8(int32(Rgba[idx + 1]) / 3);
                        Rgba[idx + 2] = uint8(int32(Rgba[idx + 2]) / 3);
                    }
                }
            }
            IImageWrapperModule& ImgMod = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
            TSharedPtr<IImageWrapper> W = ImgMod.CreateImageWrapper(EImageFormat::PNG);
            if (W.IsValid() && W->SetRaw(Rgba.GetData(), Rgba.Num(), Res, Res, ERGBFormat::RGBA, 8))
            {
                FFileHelper::SaveArrayToFile(W->GetCompressed(0), *(PreviewDir + TEXT("_FlatSpotOverlay.png")));
            }
            return TEXT("VERIFY_OVERLAY_EXPORTED");
        }
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 1024;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = Channel;
        SharedAsset->PaintMesh = PaintMesh;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = Surf.Min;
        SharedAsset->SizeXY = Surf.Size;
        SharedAsset->Pixels.Init(255, Res * Res);

        const FVector2D UVMin = Surf.Min;
        const FVector2D UVSize = Surf.Size;
        const double InvRes = 1.0 / double(Res);

        if (bIsTwoBayStall)
        {
            ParallelFor(Res, [&](int32 y)
            {
                const double v = UVMin.Y + (double(y) + 0.5) * InvRes * UVSize.Y;
                const int32 Row = y * Res;
                for (int32 x = 0; x < Res; ++x)
                {
                    const int32 Face = Surf.TexelTriangle[Row + x];
                    if (Face == INDEX_NONE) continue;
                    const FPuddleUVTriangle& Tri = Surf.Triangles[Face];
                    const FVector N = FVector::CrossProduct(Tri.P[1] - Tri.P[0], Tri.P[2] - Tri.P[0]).GetSafeNormal();
                    if (N.Z < 0.25) continue;

                    const double u = UVMin.X + (double(x) + 0.5) * InvRes * UVSize.X;
                    const FVector LPos = Surf.WorldAt(FVector2D(u, v), Face, FTransform::Identity);
                    if (LPos.Z < CanopyMinZ) continue; // Keep stall wood frame/counter untouched (255)

                    // Bilinear sample ConcavityGrid (1.0 everywhere except small center spine eraser = 0.0)
                    const double gxF = FMath::Clamp((LPos.X - CMin.X) * InvSX * (GW - 1), 0.0, double(GW - 1));
                    const double gyF = FMath::Clamp((LPos.Y - CMin.Y) * InvSY * (GH - 1), 0.0, double(GH - 1));
                    const int32 x0 = FMath::Clamp(int32(gxF), 0, GW - 1), x1 = FMath::Min(x0 + 1, GW - 1);
                    const int32 y0 = FMath::Clamp(int32(gyF), 0, GH - 1), y1 = FMath::Min(y0 + 1, GH - 1);
                    const float wx = float(gxF - double(x0)), wy = float(gyF - double(y0));
                    const float c00 = ConcavityGrid[y0 * GW + x0], c10 = ConcavityGrid[y0 * GW + x1];
                    const float c01 = ConcavityGrid[y1 * GW + x0], c11 = ConcavityGrid[y1 * GW + x1];
                    const float val = FMath::Lerp(FMath::Lerp(c00, c10, wx), FMath::Lerp(c01, c11, wx), wy);
                    SharedAsset->Pixels[Row + x] = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(val * 255.0f), 0, 255));
                }
            });
        }

        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        if (!PreviewDir.IsEmpty()) ExportMaskToPng(SharedAsset, PreviewDir / (AssetName + TEXT(".png")));

        int32 PocketPx = 0;
        for (uint8 B : SharedAsset->Pixels) if (B > 12) ++PocketPx;
        Details += FString::Printf(TEXT("Stall %s: count=%d ZP15=%.1f ZP50=%.1f ZP85=%.1f PocketPx=%d\n"),
            *OriginalSM->GetName(), Comps.Num(), ZP15, ZP50, ZP85, PocketPx);

        for (UStaticMeshComponent* Comp : Comps)
        {
            AActor* Actor = Comp->GetOwner();
            if (Comp->GetStaticMesh() != PaintMesh)
            {
                Comp->Modify();
                Comp->SetStaticMesh(PaintMesh);
            }
            UPuddleUVBindingComponent* Binding = nullptr;
            TArray<UPuddleUVBindingComponent*> Existing;
            Actor->GetComponents(Existing);
            for (UPuddleUVBindingComponent* B : Existing)
            {
                if (B && B->Target == Comp) { Binding = B; break; }
            }
            if (!Binding)
            {
                Actor->Modify();
                Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
                Actor->AddInstanceComponent(Binding);
                Binding->RegisterComponent();
            }
            Binding->Modify();
            Binding->Target = Comp;
            Binding->Mask = SharedAsset;
            Actor->MarkPackageDirty();
            Binding->ReloadMask();
            Binding->RefreshBinding();
            ++StallsBound;
        }
    }

    // --- 2. Bake Umbrella Low-Gray Masks (eliminate heavy standing puddle sheet on sloped paper umbrellas) ---
    int32 UmbrellasBound = 0;
    for (auto& Pair : UmbrellaGroups)
    {
        UStaticMesh* OriginalSM = Pair.Key;
        TArray<UStaticMeshComponent*>& Comps = Pair.Value;
        if (Comps.IsEmpty()) continue;

        const FString AssetName = TEXT("PM_PropUmbrella_") + ObjectTools::SanitizeObjectName(OriginalSM->GetName());
        const FString PkgPath = PropFolder + TEXT("/") + AssetName;
        UPuddleMaskAsset* SharedAsset = LoadObject<UPuddleMaskAsset>(nullptr, *(PkgPath + TEXT(".") + AssetName));
        if (!SharedAsset)
        {
            UPackage* Pkg = CreatePackage(*PkgPath);
            SharedAsset = NewObject<UPuddleMaskAsset>(Pkg, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
            FAssetRegistryModule::AssetCreated(SharedAsset);
        }

        const int32 Res = 1024;
        SharedAsset->Modify();
        SharedAsset->FormatVersion = 2;
        SharedAsset->Resolution = Res;
        SharedAsset->bMeshUV = true;
        SharedAsset->UVChannel = 0;
        SharedAsset->PaintMesh = OriginalSM;
        SharedAsset->OriginalMesh = OriginalSM;
        SharedAsset->OriginalBuildGuid = OriginalSM->GetLightingGuid();
        SharedAsset->MinXY = FVector2D(0.0, 0.0);
        SharedAsset->SizeXY = FVector2D(1.0, 1.0);
        // Subtle 0.08 (~20/255) keeps wet oiled-paper sheen & rain splashes while eliminating heavy pooled water sheets
        SharedAsset->Pixels.Init(20, Res * Res);
        SharedAsset->MarkPackageDirty();
        SaveObject(SharedAsset);
        Details += FString::Printf(TEXT("Umbrella %s: count=%d (thin wet 0.08, no heavy pool)\n"), *OriginalSM->GetName(), Comps.Num());

        for (UStaticMeshComponent* Comp : Comps)
        {
            AActor* Actor = Comp->GetOwner();
            UPuddleUVBindingComponent* Binding = nullptr;
            TArray<UPuddleUVBindingComponent*> Existing;
            Actor->GetComponents(Existing);
            for (UPuddleUVBindingComponent* B : Existing)
            {
                if (B && B->Target == Comp) { Binding = B; break; }
            }
            if (!Binding)
            {
                Actor->Modify();
                Binding = NewObject<UPuddleUVBindingComponent>(Actor, NAME_None, RF_Transactional);
                Actor->AddInstanceComponent(Binding);
                Binding->RegisterComponent();
            }
            Binding->Modify();
            Binding->Target = Comp;
            Binding->Mask = SharedAsset;
            Actor->MarkPackageDirty();
            Binding->ReloadMask();
            Binding->RefreshBinding();
            ++UmbrellasBound;
        }
    }

    return FString::Printf(TEXT("OK: StallsBound=%d (meshes=%d) | UmbrellasBound=%d (meshes=%d) | Failed=%d\n%s"),
        StallsBound, StallGroups.Num(), UmbrellasBound, UmbrellaGroups.Num(), FailedCount, *Details);
}




