#include "RippleBatchRender.h"
#include "Engine/TextureRenderTarget2D.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphUtils.h"
#include "RenderGraphBuilder.h"
#include "PipelineStateCache.h"
#include "RHIStaticStates.h"
#include "CommonRenderResources.h"
#include "TextureResource.h"

BEGIN_SHADER_PARAMETER_STRUCT(FRippleBatchParameters,)
    SHADER_PARAMETER(FVector4f,RegionCenter)
    SHADER_PARAMETER(FVector4f,RegionSize)
    SHADER_PARAMETER(FVector4f,Wave)
    SHADER_PARAMETER(FVector4f,Envelope)
    SHADER_PARAMETER(float,DrawNow)
    SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>,RippleData)
    RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()
class FRippleBatchVS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FRippleBatchVS);SHADER_USE_PARAMETER_STRUCT(FRippleBatchVS,FGlobalShader);
    using FParameters=FRippleBatchParameters;
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P){return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5);}
};
class FRippleBatchPS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FRippleBatchPS);SHADER_USE_PARAMETER_STRUCT(FRippleBatchPS,FGlobalShader);
    using FParameters=FRippleBatchParameters;
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P){return IsFeatureLevelSupported(P.Platform,ERHIFeatureLevel::SM5);}
};
IMPLEMENT_GLOBAL_SHADER(FRippleBatchVS,"/Plugin/RippleBatch/RippleBatch.usf","MainVS",SF_Vertex);
IMPLEMENT_GLOBAL_SHADER(FRippleBatchPS,"/Plugin/RippleBatch/RippleBatch.usf","MainPS",SF_Pixel);

void RenderRippleBatch(UTextureRenderTarget2D* Target,const FRippleBatchShape& Shape,TArray<FRippleBatchGPUEvent>&& Events)
{
    if(!Target)return;
    FTextureRenderTargetResource* Resource=Target->GameThread_GetRenderTargetResource();
    if(!Resource)return;
    ENQUEUE_RENDER_COMMAND(SceneRippleBatch)([Resource,Shape,Data=MoveTemp(Events)](FRHICommandListImmediate& RHICmdList)
    {
        FRHITexture* Texture=Resource->GetRenderTargetTexture();if(!Texture)return;
        FRDGBuilder Graph(RHICmdList);
        FRDGTextureRef Output=Graph.RegisterExternalTexture(CreateRenderTarget(Texture,TEXT("SceneRippleAtlas")));
        AddClearRenderTargetPass(Graph,Output,FLinearColor(0,0,0,0));
        if(!Data.IsEmpty())
        {
            auto* P=Graph.AllocParameters<FRippleBatchParameters>();
            P->RegionCenter=Shape.Center;P->RegionSize=Shape.Size;P->Wave=Shape.Wave;P->Envelope=Shape.Envelope;P->DrawNow=Shape.Now;
            auto* Buffer=CreateStructuredBuffer(Graph,TEXT("SceneRippleEvents"),sizeof(FVector4f),Data.Num()*3,Data.GetData(),Data.Num()*sizeof(FRippleBatchGPUEvent));
            P->RippleData=Graph.CreateSRV(Buffer);
            P->RenderTargets[0]=FRenderTargetBinding(Output,ERenderTargetLoadAction::ELoad);
            const uint32 Count=Data.Num();const FIntPoint Extent=Output->Desc.Extent;
            TShaderMapRef<FRippleBatchVS> VS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
            TShaderMapRef<FRippleBatchPS> PS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
            Graph.AddPass(RDG_EVENT_NAME("SceneRippleBatch %u",Count),P,ERDGPassFlags::Raster,[P,VS,PS,Count,Extent](FRHICommandList& Cmd)
            {
                FGraphicsPipelineStateInitializer State;Cmd.ApplyCachedRenderTargets(State);
                State.BlendState=TStaticBlendState<CW_RGBA,BO_Add,BF_One,BF_One,BO_Add,BF_One,BF_One>::GetRHI();
                State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_None>::GetRHI();
                State.DepthStencilState=TStaticDepthStencilState<false,CF_Always>::GetRHI();
                State.PrimitiveType=PT_TriangleList;
                State.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
                State.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();State.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
                SetGraphicsPipelineState(Cmd,State,0);
                Cmd.SetViewport(0,0,0,Extent.X,Extent.Y,1);
                SetShaderParameters(Cmd,VS,VS.GetVertexShader(),*P);SetShaderParameters(Cmd,PS,PS.GetPixelShader(),*P);
                Cmd.DrawPrimitive(0,2,Count);
            });
        }
        Graph.Execute();
    });
}
