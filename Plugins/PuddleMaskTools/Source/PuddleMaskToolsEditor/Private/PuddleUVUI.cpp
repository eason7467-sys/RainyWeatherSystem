#include "PuddleUVSession.h"
#include "PuddleMaskAsset.h"
#include "PuddleUVBindingComponent.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "EditorViewportClient.h"
#include "EdMode.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "ToolMenus.h"
#include "Containers/Ticker.h"
#include "Interfaces/IMainFrameModule.h"
#include "UObject/ObjectSaveContext.h"
#include "InputCoreTypes.h"
#if PLATFORM_WINDOWS
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "Layout/WidgetPath.h"
#include "SEditorViewport.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SViewport.h"
#include "Windows/WindowsApplication.h"
#endif

static const FName UVMode(TEXT("EM_PuddleUVMask")),UVTab(TEXT("TA_PuddleMask"));
static const TCHAR* ShapeNames[]={TEXT("圆形软笔"),TEXT("不规则圆水坑"),TEXT("细长水坑"),TEXT("弯曲水坑"),TEXT("双连水坑"),TEXT("破碎小水洼")};
static void BrushBasis(const FPuddleUVHit& H,FVector& N,FVector& X,FVector& Y)
{
    auto& D=*GPuddleUV->Docs[H.Doc];const auto& T=D.Surface->Triangles[H.Face];auto Transform=H.Component->GetComponentTransform();N=FVector::CrossProduct(Transform.TransformVector(T.P[1]-T.P[0]),Transform.TransformVector(T.P[2]-T.P[0])).GetSafeNormal();X=FVector::VectorPlaneProject(FVector::ForwardVector,N).GetSafeNormal();if(X.IsNearlyZero())X=FVector::VectorPlaneProject(FVector::RightVector,N).GetSafeNormal();Y=FVector::CrossProduct(N,X);
}
template<typename F>static void BrushContour(PuddleMask::BrushShape Shape,float Softness,float Angle,F Draw)
{
    static int CachedShape=-1;static float CachedSoftness=-1,CachedAngle=-1;static TArray<TPair<FVector2D,FVector2D>> Segments;
    if(CachedShape!=int(Shape) || CachedSoftness!=Softness || CachedAngle!=Angle)
    {
    CachedShape=int(Shape);CachedSoftness=Softness;CachedAngle=Angle;Segments.Reset();
    auto Alpha=[&](double X,double Y){return PuddleMask::BrushAlpha(Shape,X,Y,Softness,FMath::DegreesToRadians(Angle))>.08;};
    const int Grid=36;const double Step=2.4/Grid;
    for(int Y=0;Y<Grid;++Y)for(int X=0;X<Grid;++X)
    {
        double A=-1.2+X*Step,B=-1.2+Y*Step;FVector2D Corners[4]={{A,B},{A+Step,B},{A+Step,B+Step},{A,B+Step}};TArray<FVector2D> Cross;
        for(int K=0;K<4;++K)if(Alpha(Corners[K].X,Corners[K].Y)!=Alpha(Corners[(K+1)%4].X,Corners[(K+1)%4].Y))Cross.Add((Corners[K]+Corners[(K+1)%4])*.5);
        for(int K=0;K+1<Cross.Num();K+=2)Segments.Emplace(Cross[K],Cross[K+1]);
    }
    }
    for(const auto& Segment:Segments)Draw(Segment.Key,Segment.Value);
}
class FPuddleUVMode : public FEdMode
{
    FPuddleUVHit Hit;
    bool Pick(FEditorViewportClient* C,FViewport* V,int X,int Y)
    {
        FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(V,C->GetScene(),C->EngineShowFlags));auto* View=C->CalcSceneView(&Family);FVector Origin,Direction;View->DeprojectFVector2D(FVector2D(X,Y),Origin,Direction);return GPuddleUV->PickRay(Origin,Direction,Hit);
    }
public:
    void PaintAt(FEditorViewportClient* Client, FViewport* Viewport, FIntPoint Position,
                 bool bBegin, bool bErase, TOptional<float> Pressure = {})
    {
        Pick(Client, Viewport, Position.X, Position.Y);
        const bool bPrepareDuringStroke = GPuddleUV->bStroke && Hit.Component.IsValid() && Hit.Doc == INDEX_NONE &&
            (GPuddleUV->bContinuous || GPuddleUV->Shape == PuddleMask::BrushShape::Round);
        if (bBegin || bPrepareDuringStroke)
        {
            GPuddleUV->Begin(Hit, bErase, Pressure);
        }
        else
        {
            GPuddleUV->Move(Hit, Pressure);
        }
        Client->Invalidate();
    }

    virtual bool UsesToolkits()const override{return false;}
    virtual void Exit() override
    {
        bool Stay=GPuddleUV && !IsEngineExitRequested() && !GPuddleUV->ConfirmLeave();if(GPuddleUV){GPuddleUV->End();GPuddleUV->Preview(false);}FEdMode::Exit();
        if(Stay)FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float){if(GPuddleUV){GLevelEditorModeTools().ActivateMode(UVMode);GPuddleUV->Preview(true);}return false;}));
    }
    virtual bool LostFocus(FEditorViewportClient* C,FViewport* V) override{if(GPuddleUV)GPuddleUV->End();return FEdMode::LostFocus(C,V);}
    virtual bool MouseMove(FEditorViewportClient* C,FViewport* V,int32 X,int32 Y) override
    {
        if(!GPuddleUV)return false;if(V->KeyState(EKeys::LeftAlt)||V->KeyState(EKeys::RightAlt)){GPuddleUV->End();return false;}
        PaintAt(C, V, FIntPoint(X, Y), false, GPuddleUV->bErase);
        return true;
    }
    virtual bool CapturedMouseMove(FEditorViewportClient* C,FViewport* V,int32 X,int32 Y) override{return MouseMove(C,V,X,Y);}
    virtual bool InputKey(FEditorViewportClient* C,FViewport* V,FKey K,EInputEvent E) override
    {
        if(!GPuddleUV)return false;if(K==EKeys::LeftMouseButton && E==IE_Released){GPuddleUV->End();return true;}
        if(V->KeyState(EKeys::LeftAlt)||V->KeyState(EKeys::RightAlt)){GPuddleUV->End();return false;}
        if(E==IE_Pressed && GPuddleUV->Key(K,V->KeyState(EKeys::LeftControl)||V->KeyState(EKeys::RightControl)))return true;
        if(K==EKeys::MouseScrollUp || K==EKeys::MouseScrollDown){if(E==IE_Pressed)GPuddleUV->Radius=FMath::Clamp(GPuddleUV->Radius*(K==EKeys::MouseScrollUp?1.1f:1/1.1f),.1f,100000.f);return true;}
        if(K==EKeys::LeftMouseButton && E==IE_Pressed){PaintAt(C, V, FIntPoint(V->GetMouseX(), V->GetMouseY()), true, V->KeyState(EKeys::LeftShift)||V->KeyState(EKeys::RightShift));return true;}return false;
    }
    virtual void Render(const FSceneView* V,FViewport* P,FPrimitiveDrawInterface* D) override
    {
        FEdMode::Render(V,P,D);if(!GPuddleUV || !GPuddleUV->Cursor.Valid())return;const auto& H=GPuddleUV->Cursor;FVector N,X,Y;BrushBasis(H,N,X,Y);
        BrushContour(GPuddleUV->Shape,GPuddleUV->Softness,GPuddleUV->Angle,[&](FVector2D A,FVector2D B){D->DrawLine(H.World+(X*A.X+Y*A.Y)*GPuddleUV->Radius+N*.5,H.World+(X*B.X+Y*B.Y)*GPuddleUV->Radius+N*.5,FLinearColor::Yellow,SDPG_Foreground,1.5);});
    }
};
class SPuddleUVCanvas : public SLeafWidget
{
    mutable FSlateBrush TextureBrush;
    FVector2D Pan = FVector2D::ZeroVector;
    FVector2D LastMouse;
    float Zoom = 1;
    float ViewAngle = 0;
    bool Panning = false;

    FQuat2D Rotation() const { return FQuat2D(FMath::DegreesToRadians(ViewAngle)); }
    FVector2D Center(const FGeometry& Geometry) const { return FVector2D(Geometry.GetLocalSize()) * .5 + Pan; }

    FVector2D Extent(const FGeometry& Geometry) const
    {
        const auto* Document = GPuddleUV->Current();
        const FVector2D Size = Document ? Document->Surface->Size : FVector2D(1, 1);
        const double Radians = FMath::DegreesToRadians(double(ViewAngle));
        const double Cosine = FMath::Abs(FMath::Cos(Radians));
        const double Sine = FMath::Abs(FMath::Sin(Radians));
        const FVector2D RotatedBounds(Size.X * Cosine + Size.Y * Sine, Size.X * Sine + Size.Y * Cosine);
        const FVector2D Available(Geometry.GetLocalSize());
        const double Fit = FMath::Max(UE_SMALL_NUMBER,
            FMath::Min(Available.X / RotatedBounds.X, Available.Y / RotatedBounds.Y));
        return Size * (Fit * Zoom);
    }

    FVector2D FromCanvas(const FGeometry& Geometry, FVector2D Position) const
    {
        return Rotation().Inverse().TransformPoint(Position - Center(Geometry)) / Extent(Geometry) + FVector2D(.5, .5);
    }

    FVector2D ToCanvas(const FGeometry& Geometry, FVector2D Fraction) const
    {
        return Center(Geometry) + Rotation().TransformPoint((Fraction - FVector2D(.5, .5)) * Extent(Geometry));
    }

    FVector2D UV(const FGeometry& Geometry, FVector2D Position) const
    {
        const auto* Document = GPuddleUV->Current();
        return Document ? Document->Surface->Min + FromCanvas(Geometry, Position) * Document->Surface->Size
                        : FVector2D(-1, -1);
    }
public:
    SLATE_BEGIN_ARGS(SPuddleUVCanvas){}SLATE_END_ARGS()
    void Construct(const FArguments&){SetClipping(EWidgetClipping::ClipToBounds);}
    float GetViewAngle() const { return ViewAngle; }

    void SetViewAngle(float Degrees)
    {
        if (HasMouseCapture() || !FMath::IsFinite(Degrees))
        {
            return;
        }
        ViewAngle = FMath::UnwindDegrees(Degrees);
        Invalidate(EInvalidateWidgetReason::Paint);
    }

    void PaintAt(const FGeometry& Geometry, FVector2D ScreenPosition, bool bBegin, bool bErase,
                 TOptional<float> Pressure = {})
    {
        FPuddleUVHit Hit;
        if (GPuddleUV->PickUV(UV(Geometry, Geometry.AbsoluteToLocal(ScreenPosition)), Hit))
        {
            if (bBegin) GPuddleUV->Begin(Hit, bErase, Pressure);
            else GPuddleUV->Move(Hit, Pressure);
        }
        else if (!bBegin)
        {
            GPuddleUV->Gap();
        }
    }

    virtual bool SupportsKeyboardFocus()const override{return true;}
    virtual FVector2D ComputeDesiredSize(float)const override{return FVector2D(600,600);}
    virtual int32 OnPaint(const FPaintArgs&,const FGeometry& G,const FSlateRect&,FSlateWindowElementList& Out,int32 L,const FWidgetStyle&,bool)const override
    {
        FSlateDrawElement::MakeBox(Out,L,G.ToPaintGeometry(),FAppStyle::GetBrush("WhiteBrush"),ESlateDrawEffect::None,FLinearColor(.04,.04,.04));auto* D=GPuddleUV->Current();if(!D || !GPuddleUV->Canvas)return L;
        TextureBrush.SetResourceObject(GPuddleUV->Canvas);TextureBrush.DrawAs=ESlateBrushDrawType::Image;
        const FVector2D Size = Extent(G);
        const FVector2D TopLeft = Center(G) - Size * .5;
        FSlateDrawElement::MakeBox(Out, L+1, G.ToPaintGeometry(
            FVector2f(Size), FSlateLayoutTransform(FVector2f(TopLeft)), FSlateRenderTransform(Rotation())), &TextureBrush);
        // UV island outlines are cached in the preview texture, not redrawn per triangle.
        const auto& H=GPuddleUV->Cursor;
        if(H.Valid() && H.Doc==GPuddleUV->Active)
        {
            FVector N,X,Y;BrushBasis(H,N,X,Y);const auto& T=D->Surface->Triangles[H.Face];auto Inv=H.Component->GetComponentTransform();
            auto Project=[&](FVector2D P){FVector Local=Inv.InverseTransformPosition(H.World+(X*P.X+Y*P.Y)*GPuddleUV->Radius);FVector B=FMath::ComputeBaryCentric2D(Local,T.P[0],T.P[1],T.P[2]);return ToCanvas(G,(T.UV[0]*B.X+T.UV[1]*B.Y+T.UV[2]*B.Z-D->Surface->Min)/D->Surface->Size);};
            BrushContour(GPuddleUV->Shape,GPuddleUV->Softness,GPuddleUV->Angle,[&](FVector2D A,FVector2D B){TArray<FVector2D> Pts{Project(A),Project(B)};FSlateDrawElement::MakeLines(Out,L+3,G.ToPaintGeometry(),Pts,ESlateDrawEffect::None,FLinearColor::Yellow,true,1.2);});
        }
        return L+3;
    }
    virtual FReply OnMouseButtonDown(const FGeometry& G,const FPointerEvent& E) override
    {
        LastMouse=G.AbsoluteToLocal(E.GetScreenSpacePosition());if(E.GetEffectingButton()==EKeys::RightMouseButton || E.GetEffectingButton()==EKeys::MiddleMouseButton || E.IsAltDown())Panning=true;
        else if(E.GetEffectingButton()==EKeys::LeftMouseButton){PaintAt(G, E.GetScreenSpacePosition(), true, E.IsShiftDown());}else return FReply::Unhandled();
        return FReply::Handled().CaptureMouse(SharedThis(this)).SetUserFocus(SharedThis(this));
    }
    virtual FReply OnMouseMove(const FGeometry& G,const FPointerEvent& E) override{FVector2D P=G.AbsoluteToLocal(E.GetScreenSpacePosition());if(Panning)Pan+=P-LastMouse;else PaintAt(G, E.GetScreenSpacePosition(), false, false);LastMouse=P;return FReply::Handled();}
    virtual FReply OnMouseButtonUp(const FGeometry&,const FPointerEvent&) override{GPuddleUV->End();Panning=false;return FReply::Handled().ReleaseMouseCapture();}
    virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override{GPuddleUV->End();Panning=false;}
    virtual FReply OnMouseWheel(const FGeometry& G,const FPointerEvent& E) override
    {
        if (E.IsControlDown())
        {
            const FVector2D Position = G.AbsoluteToLocal(E.GetScreenSpacePosition());
            const FVector2D Fraction = FromCanvas(G, Position);
            Zoom = FMath::Clamp(Zoom * FMath::Pow(1.2f, E.GetWheelDelta()), .1f, 32.f);
            Pan += Position - ToCanvas(G, Fraction);
            Invalidate(EInvalidateWidgetReason::Paint);
        }
        else
        {
            GPuddleUV->Radius = FMath::Clamp(GPuddleUV->Radius * FMath::Pow(1.1f, E.GetWheelDelta()), .1f, 100000.f);
        }
        return FReply::Handled();
    }
    virtual FReply OnKeyDown(const FGeometry&,const FKeyEvent& E) override{return GPuddleUV->Key(E.GetKey(),E.IsControlDown())?FReply::Handled():FReply::Unhandled();}
};
#if PLATFORM_WINDOWS
class FPuddlePenInput final : public IInputProcessor, public IWindowsMessageHandler
{
    struct FSample
    {
        uint32 Message;
        uint32 PointerId;
        FVector2D Position;
        TOptional<float> Pressure;
        double Time;
    };

    static constexpr double SampleLifetime = 1.0;
    TArray<FSample> Samples;
    TWeakPtr<SWidget> StrokeWidget;
    TOptional<uint32> PenId;
    int32 SlatePointer = INDEX_NONE;

    TOptional<FSample> TakeSample(uint32 Message, const FPointerEvent& Event)
    {
        const double Now = FPlatformTime::Seconds();
        const int32 Index = Samples.IndexOfByPredicate([&](const FSample& Sample)
        {
            return Sample.Message == Message && Now - Sample.Time <= SampleLifetime &&
                (!PenId.IsSet() || Sample.PointerId == PenId.GetValue()) &&
                FVector2D::DistSquared(Sample.Position, Event.GetScreenSpacePosition()) <= 4.0;
        });
        if (Index == INDEX_NONE) return {};
        const FSample Result = Samples[Index];
        Samples.RemoveAt(Index, EAllowShrinking::No);
        return Result;
    }

    TSharedPtr<SWidget> PaintAt(FSlateApplication& App, const FPointerEvent& Event, bool bBegin, TOptional<float> Pressure)
    {
        const FVector2D Position = Event.GetScreenSpacePosition();
        const bool bErase = App.GetModifierKeys().IsShiftDown();
        const FWidgetPath Path = App.LocateWindowUnderMouse(Position, App.GetInteractiveTopLevelWindows(), false, Event.GetUserIndex());
        const TSharedPtr<SWidget> Owner = StrokeWidget.Pin();
        for (int32 Index = Path.Widgets.Num() - 1; Index >= 0; --Index)
        {
            const FArrangedWidget& Widget = Path.Widgets[Index];
            if (Widget.Widget->GetType() == FName(TEXT("SPuddleUVCanvas")) && (bBegin || Widget.Widget == Owner))
            {
                const auto Canvas = StaticCastSharedRef<SPuddleUVCanvas>(Widget.Widget);
                if (bBegin) App.SetKeyboardFocus(Canvas);
                Canvas->PaintAt(Widget.Geometry, Position, bBegin, bErase, Pressure);
                return Canvas;
            }
        }

        auto* Mode = GLevelEditorModeTools().GetActiveModeTyped<FPuddleUVMode>(UVMode);
        if (!Mode) return {};
        for (FEditorViewportClient* Client : GEditor->GetAllViewportClients())
        {
            if (!Client || !Client->IsLevelEditorClient()) continue;
            const auto EditorViewport = Client->GetEditorViewportWidget();
            const auto Viewport = EditorViewport ? EditorViewport->GetSceneViewport() : nullptr;
            const auto Widget = Viewport ? Viewport->GetViewportWidget().Pin() : nullptr;
            if (!Widget || (!bBegin && Widget != Owner)) continue;
            const auto Arranged = Path.FindArrangedWidget(Widget.ToSharedRef());
            if (!Arranged) continue;
            const FGeometry& Geometry = Arranged->Geometry;
            const FVector2D Pixel = Geometry.AbsoluteToLocal(Position) * Geometry.Scale;
            if (bBegin) App.SetKeyboardFocus(Widget);
            Mode->PaintAt(Client, Viewport.Get(), FIntPoint(FMath::FloorToInt(Pixel.X), FMath::FloorToInt(Pixel.Y)),
                          bBegin, bBegin ? bErase : GPuddleUV->bErase, Pressure);
            return Widget;
        }
        return {};
    }

    void Finish()
    {
        if (PenId.IsSet() && GPuddleUV) GPuddleUV->End();
        PenId.Reset();
        SlatePointer = INDEX_NONE;
        StrokeWidget.Reset();
    }

public:
    bool ProcessMessage(HWND, uint32 Message, WPARAM WParam, LPARAM, int32&) override
    {
        if (Message != WM_POINTERDOWN && Message != WM_POINTERUPDATE && Message != WM_POINTERUP) return false;
        if (!IsInGameThread() || !GPuddleUV || !GPuddleUV->CanEdit()) return false;
        const uint32 Id = GET_POINTERID_WPARAM(WParam);
        POINTER_PEN_INFO Info = {};
        if (!GetPointerPenInfo(Id, &Info)) return false;
        if (Message == WM_POINTERUPDATE && !(Info.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT)) return false;
        TOptional<float> Pressure;
        if (Info.penMask & PEN_MASK_PRESSURE) Pressure = FMath::Clamp(Info.pressure / 1024.f, 0.f, 1.f);
        if (Samples.Num() >= 128) Samples.RemoveAt(0, 1, EAllowShrinking::No);
        Samples.Add({Message, Id, FVector2D(Info.pointerInfo.ptPixelLocation.x, Info.pointerInfo.ptPixelLocation.y),
                     Pressure, FPlatformTime::Seconds()});
        // UE routes Windows pen packets as Slate touch events; this observer supplies the missing force.
        return false;
    }

    bool HandleMouseButtonDownEvent(FSlateApplication& App, const FPointerEvent& Event) override
    {
        if (!Event.IsTouchEvent() || App.GetModifierKeys().IsAltDown() || PenId.IsSet() || !GPuddleUV ||
            !GPuddleUV->CanEdit() || GPuddleUV->bStroke) return false;
        const auto Sample = TakeSample(WM_POINTERDOWN, Event);
        if (!Sample) return false;
        const auto Owner = PaintAt(App, Event, true, Sample->Pressure);
        if (!Owner) return false;
        StrokeWidget = Owner;
        PenId = Sample->PointerId;
        SlatePointer = Event.GetPointerIndex();
        return true;
    }

    bool HandleMouseMoveEvent(FSlateApplication& App, const FPointerEvent& Event) override
    {
        if (!Event.IsTouchEvent() || !PenId.IsSet() || int32(Event.GetPointerIndex()) != SlatePointer) return false;
        const auto Sample = TakeSample(WM_POINTERUPDATE, Event);
        if (!Sample || !GPuddleUV || !GPuddleUV->CanEdit() || !GPuddleUV->bStroke) return true;
        if (!PaintAt(App, Event, false, Sample->Pressure)) GPuddleUV->Gap();
        return true;
    }

    bool HandleMouseButtonUpEvent(FSlateApplication&, const FPointerEvent& Event) override
    {
        if (Event.IsTouchEvent() && PenId.IsSet() && int32(Event.GetPointerIndex()) == SlatePointer)
        {
            TakeSample(WM_POINTERUP, Event);
            Finish();
        }
        // Let Slate release its platform capture for this pointer.
        return false;
    }

    void Tick(float, FSlateApplication& App, TSharedRef<ICursor>) override
    {
        if (PenId.IsSet() && (!App.IsActive() || !StrokeWidget.IsValid() ||
            !GPuddleUV || !GPuddleUV->CanEdit()))
        {
            Finish();
        }
    }
};
#endif

class SPuddleUVPanel : public SCompoundWidget
{
    TSharedRef<SWidget> Button(const TCHAR* Text,TFunction<void()> F){return SNew(SButton).Text(FText::FromString(Text)).OnClicked_Lambda([F](){F();return FReply::Handled();});}
    TSharedRef<SWidget> Slider(const TCHAR* Text,float* Value,float Min,float Max){return SNew(SVerticalBox)+SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(Text))]+SVerticalBox::Slot().AutoHeight()[SNew(SSpinBox<float>).MinValue(Min).MaxValue(Max).Value_Lambda([Value](){return *Value;}).OnValueChanged_Lambda([Value](float V){*Value=V;})];}
public:
    SLATE_BEGIN_ARGS(SPuddleUVPanel){}SLATE_END_ARGS()
    virtual FReply OnPreviewKeyDown(const FGeometry&,const FKeyEvent& E) override{return GPuddleUV->Key(E.GetKey(),E.IsControlDown())?FReply::Handled():FReply::Unhandled();}
    void Construct(const FArguments&)
    {
        auto Tools=SNew(SVerticalBox);auto Add=[&](TSharedRef<SWidget> W){Tools->AddSlot().AutoHeight().Padding(3)[W];};
        Add(SNew(STextBlock).Text_Lambda([](){auto* D=GPuddleUV->Current();return FText::FromString(FString::Printf(TEXT("%s  画板%d个 / 批量预览%d个\n撤销%llu / 重做%llu  %.1fMiB\n%s"),GPuddleUV->Dirty()?TEXT("●未保存"):TEXT("已保存"),GPuddleUV->Docs.Num(),GPuddleUV->BatchPreviews.Num(),(uint64)GPuddleUV->ActionCursor,(uint64)(GPuddleUV->Actions.size()-GPuddleUV->ActionCursor),GPuddleUV->HistoryBytes/1048576.,D?*D->Asset->GetPathName():TEXT("请选择接收物体")));}).AutoWrapText(true));
        Add(Button(TEXT("加入所选物体（自动准备独立UV）"),[](){GPuddleUV->AddSelected();}));
        Add(SNew(SButton).Text(FText::FromString(TEXT("为全场景适配物体准备 Mask"))).ToolTipText(FText::FromString(TEXT("扫描当前已加载关卡和分区，按组件新建独立Mask；已有的复用，不清空绘制。支持进度取消，完成后请保存关卡。"))).OnClicked_Lambda([](){GPuddleUV->PrepareScene();return FReply::Handled();}));
        Add(Button(TEXT("全选场景适配物体"),[](){GPuddleUV->SelectAllTargets();}));
        Add(Button(TEXT("取消全选"),[](){GPuddleUV->ClearTargetSelection();}));
        Add(SNew(STextBlock).Text_Lambda([](){return FText::FromString(FString::Printf(TEXT("批量选择：%d个物体组件"),GPuddleUV->SelectedTargets.Num()));}));
        Add(SNew(SComboButton).ButtonContent()[SNew(STextBlock).Text_Lambda([](){auto* D=GPuddleUV->Current();return FText::FromString(D && D->Component.IsValid()?D->Component->GetOwner()->GetActorLabel()+FString::Printf(TEXT(" / UV%d"),D->Asset->UVChannel):TEXT("选择当前编辑物体"));})].OnGetMenuContent_Lambda([](){FMenuBuilder Menu(true,nullptr);for(int I=0;I<GPuddleUV->Docs.Num();++I){auto D=GPuddleUV->Docs[I];if(!D->Component.IsValid())continue;Menu.AddMenuEntry(FText::FromString(D->Component->GetOwner()->GetActorLabel()+TEXT(" / ")+D->Component->GetName()),FText(),FSlateIcon(),FUIAction(FExecuteAction::CreateLambda([I](){GPuddleUV->End();GPuddleUV->Select(I);})) );}return Menu.MakeWidget();}));
        Add(Button(TEXT("保存所有物体Mask  [Ctrl+S]"),[](){GPuddleUV->SaveAll();}));
        Add(SNew(SButton).Text_Lambda([](){return FText::FromString(GLevelEditorModeTools().IsModeActive(UVMode)?TEXT("退出3D绘制模式"):TEXT("进入3D绘制模式"));}).OnClicked_Lambda([](){if(GLevelEditorModeTools().IsModeActive(UVMode)){if(GPuddleUV->ConfirmLeave())GLevelEditorModeTools().DeactivateMode(UVMode);}else{GLevelEditorModeTools().ActivateMode(UVMode);GPuddleUV->Preview(true);}return FReply::Handled();}));
        Add(Button(TEXT("笔刷"),[](){GPuddleUV->Tool=FPuddleUVSession::Brush;}));Add(Button(TEXT("橡皮擦"),[](){GPuddleUV->Tool=FPuddleUVSession::Erase;}));
        Add(SNew(SButton).Text_Lambda([](){return FText::FromString(GPuddleUV->SelectedTargets.IsEmpty()?TEXT("油漆桶（点击处四邻域）"):TEXT("油漆桶（填充全选物体）"));}).OnClicked_Lambda([](){GPuddleUV->Bucket();return FReply::Handled();}));
        Add(SNew(STextBlock).Text_Lambda([](){return FText::FromString(FString(TEXT("当前笔形："))+ShapeNames[int(GPuddleUV->Shape)]);}));
        for(int I=0;I<6;++I)Add(Button(ShapeNames[I],[I](){GPuddleUV->Shape=PuddleMask::BrushShape(I);}));
        Add(SNew(SCheckBox).IsChecked_Lambda([](){return GPuddleUV->bContinuous?ECheckBoxState::Checked:ECheckBoxState::Unchecked;}).OnCheckStateChanged_Lambda([](ECheckBoxState S){GPuddleUV->bContinuous=S==ECheckBoxState::Checked;})[SNew(STextBlock).Text(FText::FromString(TEXT("形状连续拖绘（圆笔默认连续）")))]);
        Add(Slider(TEXT("半径（世界厘米）"),&GPuddleUV->Radius,.1f,100000));Add(Slider(TEXT("旋转角度"),&GPuddleUV->Angle,0,360));Add(Slider(TEXT("绘制值：当地水量比例（0～1）"),&GPuddleUV->Value,0,1));Add(Slider(TEXT("强度（鼠标；数位笔自动用压感）"),&GPuddleUV->Strength,0,1));Add(Slider(TEXT("软边"),&GPuddleUV->Softness,0,1));Add(Slider(TEXT("油漆桶容差"),&GPuddleUV->Tolerance,0,1));
        Add(SNew(SCheckBox).IsChecked_Lambda([](){return GPuddleUV->bShowOverlay?ECheckBoxState::Checked:ECheckBoxState::Unchecked;}).OnCheckStateChanged_Lambda([](ECheckBoxState S){GPuddleUV->bShowOverlay=S==ECheckBoxState::Checked;})[SNew(STextBlock).Text(FText::FromString(TEXT("编辑器加深预览（游戏中隐藏）")))]);
        Add(Slider(TEXT("加深强度"),&GPuddleUV->PreviewStrength,0,.85f));
        Add(Button(TEXT("撤销整笔 [Ctrl+Z]"),[](){GPuddleUV->Undo();}));Add(Button(TEXT("重做整笔 [Ctrl+Y]"),[](){GPuddleUV->Redo();}));Add(Button(TEXT("取消当前操作 [Esc]"),[](){GPuddleUV->Cancel();}));
        Add(Button(TEXT("当前物体UV：反相"),[](){GPuddleUV->Transform(0);}));Add(Button(TEXT("当前物体UV：清空"),[](){GPuddleUV->Transform(1);}));Add(Button(TEXT("当前物体UV：全填"),[](){GPuddleUV->Transform(2);}));Add(Button(TEXT("导入当前物体UV PNG"),[](){GPuddleUV->PNG(false);}));Add(Button(TEXT("导出当前物体UV PNG"),[](){GPuddleUV->PNG(true);}));
        const TSharedRef<SPuddleUVCanvas> Canvas = SNew(SPuddleUVCanvas);
        const auto ViewControls = SNew(SHorizontalBox)
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(4)
              [SNew(STextBlock).Text(FText::FromString(TEXT("画板旋转（°）")))]
            + SHorizontalBox::Slot().AutoWidth().Padding(2)
              [Button(TEXT("左转 90°"), [Canvas](){ Canvas->SetViewAngle(Canvas->GetViewAngle() - 90); })]
            + SHorizontalBox::Slot().AutoWidth().Padding(2)
              [SNew(SBox).WidthOverride(74)
                [SNew(SSpinBox<float>).MinValue(-180).MaxValue(180).Delta(1).MaxFractionalDigits(0)
                    .Value_Lambda([Canvas](){ return Canvas->GetViewAngle(); })
                    .OnValueChanged_Lambda([Canvas](float Degrees){ Canvas->SetViewAngle(Degrees); })]]
            + SHorizontalBox::Slot().AutoWidth().Padding(2)
              [Button(TEXT("右转 90°"), [Canvas](){ Canvas->SetViewAngle(Canvas->GetViewAngle() + 90); })]
            + SHorizontalBox::Slot().AutoWidth().Padding(2)
              [Button(TEXT("归零"), [Canvas](){ Canvas->SetViewAngle(0); })];
        ChildSlot[SNew(SHorizontalBox)+SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(290)[SNew(SScrollBox)+SScrollBox::Slot()[Tools]]]+SHorizontalBox::Slot().FillWidth(1)[SNew(SVerticalBox)+SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(FText::FromString(TEXT("当前物体真实UV | UV岛外禁止落笔 | 滚轮半径，Ctrl+滚轮缩放，中/右键平移，Shift擦除"))).AutoWrapText(true)]+SVerticalBox::Slot().AutoHeight()[ViewControls]+SVerticalBox::Slot().FillHeight(1)[Canvas]+SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text_Lambda([](){return FText::FromString(GPuddleUV->Status);}).AutoWrapText(true)]]];
    }
};
class FPuddleUVEditorHost
{
#if PLATFORM_WINDOWS
    TSharedPtr<FPuddlePenInput> Pen;
#endif
    FTSTicker::FDelegateHandle Tick;FDelegateHandle Pre,Post,Begin,End,Close,Exit,ExternalPre,ExternalPost,WorldClean;bool SaveResume=false,PIEResume=false,ExternalResume=false;
    TSharedRef<SDockTab> Open(const FSpawnTabArgs&)
    {
        if(!GPuddleUV){GPuddleUV=MakeShared<FPuddleUVSession>();GPuddleUV->bShowOverlay=false;GPuddleUV->bPreview=true;}
        auto Tab=SNew(SDockTab).TabRole(ETabRole::NomadTab)[SNew(SPuddleUVPanel)];
        Tab->SetCanCloseTab(SDockTab::FCanCloseTab::CreateLambda([](){return !GPuddleUV || GPuddleUV->ConfirmLeave();}));Tab->SetOnTabClosed(SDockTab::FOnTabClosedCallback::CreateLambda([](TSharedRef<SDockTab>){GLevelEditorModeTools().DeactivateMode(UVMode);if(GPuddleUV){GPuddleUV->End();GPuddleUV->bShowOverlay=false;GPuddleUV->LastBindingTime=0;}}));return Tab;
    }
public:
    void Start()
    {
        if(!IsRunningCommandlet() && !FApp::IsUnattended() && !GPuddleUV){GPuddleUV=MakeShared<FPuddleUVSession>();GPuddleUV->bShowOverlay=false;GPuddleUV->bPreview=true;}
        FEditorModeRegistry::Get().RegisterMode<FPuddleUVMode>(UVMode,FText::FromString(TEXT("水坑UV绘制")),FSlateIcon(),false);
        FGlobalTabmanager::Get()->RegisterNomadTabSpawner(UVTab,FOnSpawnTab::CreateRaw(this,&FPuddleUVEditorHost::Open)).SetDisplayName(FText::FromString(TEXT("RWS 水坑遮罩绘制")));
        UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateLambda([this](){FToolMenuOwnerScoped Owner(this);auto* Menu=UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Tools"));Menu->FindOrAddSection(TEXT("PuddleMask")).AddMenuEntry(TEXT("OpenPuddleUV"),FText::FromString(TEXT("RWS 水坑遮罩绘制")),FText::FromString(TEXT("每物体独立UV Mask，3D与2D同步绘制")),FSlateIcon(),FUIAction(FExecuteAction::CreateLambda([](){FGlobalTabmanager::Get()->TryInvokeTab(UVTab);})));}));
#if PLATFORM_WINDOWS
        if (FSlateApplication::IsInitialized())
        {
            auto& Slate = FSlateApplication::Get();
            Pen = MakeShared<FPuddlePenInput>();
            StaticCastSharedPtr<FWindowsApplication>(Slate.GetPlatformApplication())->AddMessageHandler(*Pen);
            Slate.RegisterInputPreProcessor(Pen);
        }
#endif
        Tick=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float){if(GPuddleUV)GPuddleUV->Tick();return true;}),1.f/60);
        Pre=FEditorDelegates::PreSaveWorldWithContext.AddLambda([this](UWorld* W,FObjectPreSaveContext){if(GPuddleUV && W==GEditor->GetEditorWorldContext().World()){GPuddleUV->End();SaveResume=GPuddleUV->bPreview;GPuddleUV->Preview(false);}});
        Post=FEditorDelegates::PostSaveWorldWithContext.AddLambda([this](UWorld*,FObjectPostSaveContext){if(SaveResume && GPuddleUV){GPuddleUV->Preview(true);SaveResume=false;}});
        ExternalPre=FEditorDelegates::PreSaveExternalActors.AddLambda([this](UWorld*){if(GPuddleUV){ExternalResume=GPuddleUV->bPreview;GPuddleUV->Preview(false);}});
        ExternalPost=FEditorDelegates::PostSaveExternalActors.AddLambda([this](UWorld*){if(ExternalResume && GPuddleUV){GPuddleUV->Preview(true);ExternalResume=false;}});
        Begin=FEditorDelegates::PreBeginPIE.AddLambda([this](bool){if(GPuddleUV){GPuddleUV->End();PIEResume=GPuddleUV->bPreview;GPuddleUV->Preview(false);}});
        End=FEditorDelegates::EndPIE.AddLambda([this](bool){if(PIEResume){FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float){if(GEditor && GEditor->PlayWorld)return true;if(GPuddleUV)GPuddleUV->Preview(true);return false;}));PIEResume=false;}});
        Exit=FCoreDelegates::OnEnginePreExit.AddLambda([](){if(GPuddleUV)GPuddleUV->Preview(false);});
        WorldClean=FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld* W,bool,bool){if(GPuddleUV && W && !W->IsGameWorld()){GPuddleUV->End();const bool WasPrev=GPuddleUV->bPreview;GPuddleUV->Preview(false);GPuddleUV->BatchPreviews.Reset();GPuddleUV->bPreview=WasPrev;GPuddleUV->LastBindingTime=0;}});
        Close=FModuleManager::LoadModuleChecked<IMainFrameModule>(TEXT("MainFrame")).RegisterCanCloseEditor(IMainFrameModule::FMainFrameCanCloseEditor::CreateLambda([](){return !GPuddleUV || GPuddleUV->ConfirmLeave();}));
    }
    void Stop()
    {
#if PLATFORM_WINDOWS
        if (Pen && FSlateApplication::IsInitialized())
        {
            auto& Slate = FSlateApplication::Get();
            StaticCastSharedPtr<FWindowsApplication>(Slate.GetPlatformApplication())->RemoveMessageHandler(*Pen);
            Slate.UnregisterInputPreProcessor(Pen);
            Pen.Reset();
        }
#endif
        if(GPuddleUV)GPuddleUV->Preview(false);FTSTicker::GetCoreTicker().RemoveTicker(Tick);FEditorDelegates::PreSaveWorldWithContext.Remove(Pre);FEditorDelegates::PostSaveWorldWithContext.Remove(Post);FEditorDelegates::PreBeginPIE.Remove(Begin);FEditorDelegates::EndPIE.Remove(End);FEditorDelegates::PreSaveExternalActors.Remove(ExternalPre);FEditorDelegates::PostSaveExternalActors.Remove(ExternalPost);FCoreDelegates::OnEnginePreExit.Remove(Exit);FWorldDelegates::OnWorldCleanup.Remove(WorldClean);
        if(auto* M=FModuleManager::GetModulePtr<IMainFrameModule>(TEXT("MainFrame")))M->UnregisterCanCloseEditor(Close);UToolMenus::UnRegisterStartupCallback(this);UToolMenus::UnregisterOwner(this);FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(UVTab);FEditorModeRegistry::Get().UnregisterMode(UVMode);GPuddleUV.Reset();
    }
};
static TUniquePtr<FPuddleUVEditorHost> Host;
void StartupPuddleUVEditor(){Host=MakeUnique<FPuddleUVEditorHost>();Host->Start();}
void ShutdownPuddleUVEditor(){if(Host){Host->Stop();Host.Reset();}}
