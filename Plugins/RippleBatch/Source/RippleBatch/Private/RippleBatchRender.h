#pragma once
#include "CoreMinimal.h"
class UTextureRenderTarget2D;
struct FRippleBatchGPUEvent { FVector4f PositionStart,LifeAmplitude,Bounds; };
struct FRippleBatchShape { FVector4f Center,Size,Wave,Envelope; float Now; };
void RenderRippleBatch(UTextureRenderTarget2D* Target,const FRippleBatchShape& Shape,TArray<FRippleBatchGPUEvent>&& Events);
