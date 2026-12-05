#pragma once
#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "PuddleMaskEditorLibrary.generated.h"
class UPuddleMaskAsset;

UCLASS()
class PUDDLEMASKTOOLSEDITOR_API UPuddleMaskEditorLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString InspectMaterial();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString InstallMaterialInterface();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString ValidateSavedMask(UPuddleMaskAsset* Asset);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static bool CapturePainter(const FString& Filename);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static void StartPIECheck();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static void StopPIECheck();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString InspectTrace();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString InstallUVInterface();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString RunUVAcceptanceChecks();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static void OpenUVPainter();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString UVPainterStatus();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString RunUVPreviewRecoveryChecks();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString PrepareSceneUVMasks();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString RunUVDepthAcceptanceChecks();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString RunUVPaintPerformanceChecks(const FString& OutputPath);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString ListSceneUVMasks();
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString ExportMaskToPng(UPuddleMaskAsset* Asset, const FString& OutPngPath);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString ImportMaskFromPng(UPuddleMaskAsset* Asset, const FString& InPngPath, bool bSaveAsset);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString BakeWorldPuddleLayout(const FString& SpecJsonPath, const FString& PreviewPngPath);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString BakePropSpecialMasks(const FString& PreviewDir);
    UFUNCTION(BlueprintCallable, Category="Puddle Mask|Editor") static FString BakeStallCanopyMasks(const FString& PreviewDir);
};
