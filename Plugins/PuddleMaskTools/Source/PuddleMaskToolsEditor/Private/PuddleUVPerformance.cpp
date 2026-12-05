#include "PuddleMaskEditorLibrary.h"
#include "PuddleUVSession.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/FileHelper.h"
#include "Misc/Crc.h"
#include "RenderingThread.h"
#include "UObject/StrongObjectPtr.h"

static TSharedPtr<FPuddleUVSurface> MakePerfSurface(int Grid,int Resolution)
{
    auto S=MakeShared<FPuddleUVSurface>();S->Min=FVector2D(0,0);S->Size=FVector2D(1,1);
    for(int Y=0;Y<Grid;++Y)for(int X=0;X<Grid;++X)
    {
        FVector2D UV[4]={{double(X)/Grid,double(Y)/Grid},{double(X+1)/Grid,double(Y)/Grid},{double(X+1)/Grid,double(Y+1)/Grid},{double(X)/Grid,double(Y+1)/Grid}};
        for(int K=0;K<2;++K){FPuddleUVTriangle T;const int V[2][3]={{0,1,2},{0,2,3}};for(int J=0;J<3;++J){T.UV[J]=UV[V[K][J]];T.P[J]=FVector(T.UV[J].X*400,T.UV[J].Y*400,0);}int I=S->Triangles.Add(T);auto& A=S->Triangles[I].Adjacent;A.Add(I+(K?-1:1));if(!K){if(Y)A.Add(((Y-1)*Grid+X)*2+1);if(X+1<Grid)A.Add((Y*Grid+X+1)*2+1);}else{if(Y+1<Grid)A.Add(((Y+1)*Grid+X)*2);if(X)A.Add((Y*Grid+X-1)*2);}}
    }
    FString Error;S->Raster(Resolution,Error);return S;
}
FString UPuddleMaskEditorLibrary::RunUVPaintPerformanceChecks(const FString& OutputPath)
{
    auto Report=MakeShared<FJsonObject>();TArray<TSharedPtr<FJsonValue>> Rows;
    for(int Grid:{1,64})
    {
        const int Resolution=2048;auto S=MakePerfSurface(Grid,Resolution);const FTransform Transform(FRotator(0,23,0),FVector(1000,-500,300),FVector(1.2,.8,1));
        for(int Shape:{0,1})
        {
            PuddleMask::Image Image;Image.Width=Image.Height=Resolution;Image.MinX=Image.MinY=0;Image.SizeX=Image.SizeY=1;Image.Pixels.resize(Resolution*Resolution);
            TArray<double> Times;for(int N=0;N<12;++N){FVector2D UV(.25+.5*N/11.,.5+.04*FMath::Sin(double(N)));int Face=S->AtUV(UV);FVector Center=S->WorldAt(UV,Face,Transform);double Start=FPlatformTime::Seconds();S->Paint(Image,Transform,Face,Center,70,.65f,.5f,.8f,PuddleMask::BrushShape(Shape),27);Times.Add((FPlatformTime::Seconds()-Start)*1000);}
            auto Row=MakeShared<FJsonObject>();double Sum=0;for(double T:Times)Sum+=T;Times.Sort();Row->SetNumberField(TEXT("triangles"),S->Triangles.Num());Row->SetNumberField(TEXT("resolution"),Resolution);Row->SetNumberField(TEXT("shape"),Shape);Row->SetNumberField(TEXT("paint_mean_ms"),Sum/Times.Num());Row->SetNumberField(TEXT("paint_p95_ms"),Times[FMath::Min(Times.Num()-1,FMath::FloorToInt(Times.Num()*.95))]);Row->SetNumberField(TEXT("crc"),FCrc::MemCrc32(Image.Pixels.data(),Image.Pixels.size()));
            FString PixelPath=OutputPath+FString::Printf(TEXT(".%d.%d.pixels"),Grid,Shape);FFileHelper::SaveArrayToFile(TArrayView<const uint8>(Image.Pixels.data(),Image.Pixels.size()),*PixelPath);Row->SetStringField(TEXT("pixel_path"),PixelPath);
            double Start=FPlatformTime::Seconds();int Hits=0;for(int N=0;N<200;++N){FVector Point=Transform.TransformPosition(FVector(100+(N%20)*10,100+(N/20)*10,0)),Hit;double Distance=10000;int Face=INDEX_NONE;Hits+=S->Trace(Transform,Point+FVector(0,0,1000),FVector(0,0,-1),Distance,Face,Hit);}
            Row->SetNumberField(TEXT("trace_mean_ms"),(FPlatformTime::Seconds()-Start)*1000/200);Row->SetNumberField(TEXT("trace_hits"),Hits);Rows.Add(MakeShared<FJsonValueObject>(Row));
        }
        auto Session=MakeShared<FPuddleUVSession>();auto D=MakeShared<FPuddleUVDocument>();D->Surface=S;D->Image.Width=D->Image.Height=Resolution;D->Image.MinX=D->Image.MinY=0;D->Image.SizeX=D->Image.SizeY=1;D->Image.Pixels.resize(Resolution*Resolution);auto* Component=NewObject<UStaticMeshComponent>();TStrongObjectPtr<UStaticMeshComponent> KeepComponent(Component);Component->SetWorldTransform(Transform);D->Component=Component;Session->Docs.Add(D);Session->Active=0;Session->Radius=70;Session->Strength=.65f;Session->Softness=.5f;Session->Value=.8f;Session->Upload(0);FlushRenderingCommands();
        FPuddleUVHit Hit;Hit.Component=Component;Hit.Doc=0;Hit.UV=FVector2D(.25,.5);Hit.Face=S->AtUV(Hit.UV);Hit.World=S->WorldAt(Hit.UV,Hit.Face,Transform);Session->Begin(Hit,false);double Start=FPlatformTime::Seconds();for(int N=1;N<=16;++N){Hit.UV=FVector2D(.25+.5*N/16.,.5);Hit.Face=S->AtUV(Hit.UV);Hit.World=S->WorldAt(Hit.UV,Hit.Face,Transform);Session->Move(Hit);}double MoveMs=(FPlatformTime::Seconds()-Start)*1000/16;Session->End();FlushRenderingCommands();auto Row=MakeShared<FJsonObject>();Row->SetNumberField(TEXT("triangles"),S->Triangles.Num());Row->SetNumberField(TEXT("move_event_mean_ms"),MoveMs);Row->SetNumberField(TEXT("stroke_crc"),FCrc::MemCrc32(D->Image.Pixels.data(),D->Image.Pixels.size()));Row->SetNumberField(TEXT("undo_count"),Session->ActionCursor);Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Report->SetArrayField(TEXT("cases"),Rows);Report->SetStringField(TEXT("scope"),TEXT("CPU synthetic planar grids, 2048 Mask, fixed world brush radius 70cm, NullRHI for CPU timing; not whole-scene FPS"));FString JSON;auto Writer=TJsonWriterFactory<>::Create(&JSON);FJsonSerializer::Serialize(Report,Writer);FFileHelper::SaveStringToFile(JSON,*OutputPath);return JSON;
}
