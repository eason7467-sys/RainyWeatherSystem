#pragma once
#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "PuddleMaskAsset.generated.h"

UCLASS(BlueprintType)
class PUDDLEMASKTOOLS_API UPuddleMaskAsset : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") int32 FormatVersion = 1;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") int32 Resolution = 2048;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") FVector2D MinXY = FVector2D(-1000, -1000);
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") FVector2D SizeXY = FVector2D(2000, 2000);
    UPROPERTY() TArray<uint8> Pixels;
    // Version 2 is object-local UV data. Version 1 remains a legacy world-XY mask.
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") bool bMeshUV = false;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") int32 UVChannel = 0;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") TObjectPtr<class UStaticMesh> PaintMesh;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mask") TObjectPtr<class UStaticMesh> OriginalMesh;
    UPROPERTY() FGuid OriginalBuildGuid;
    UFUNCTION(BlueprintPure, Category="Puddle Mask") bool IsValidMask() const;
};
