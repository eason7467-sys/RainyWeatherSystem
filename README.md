# Rainy Weather System

基于 Unreal Engine 5.8 的实时雨天系统，包含晴雨过渡、材质湿润、逐物体 UV 水坑绘制、屋顶遮雨、涟漪、Niagara 雨滴和水花。

## 下载和运行

从 [Releases](https://github.com/eason7467-sys/RainyWeatherSystem/releases) 下载完整工程 ZIP。解压后用 UE 5.8 打开 `RainyWeatherSystem.uproject`，进入 `L_WeatherShowcase` 并点击运行。
## 演示视频

https://www.bilibili.com/video/BV1X5y6zcEZd/?spm_id_from=333.1387.homepage.video_card.click

## 核心蓝图与参数调节

打开 L_WeatherShowcase，在 World Outliner（世界大纲） 中选中对应的 Actor，再到 Details（细节） 调整参数。观察雨丝、水花和涟漪时，请点击 Play（运行）。
BP_WeatherController · 天气控制器
想调整什么	参数与效果
手动查看晴雨过渡	开启 Use Manual Weather Scrub，拖动 Manual Weather Time。`0` 对应晴天，往 1 调可以观察天气逐步进入强降雨状态。
调整运行时雨势变化	Rain Rise Seconds 和 Rain Fall Seconds 分别控制雨势增强和减弱的时长。数值越大，变化越慢。
调整地面变湿和干燥	Wet Build Rate 越大，地面越快湿润。`Wet Dry Rate` 越大，停雨后干得越快。
调整积水出现和退去	Puddle Start Wetness 控制达到多湿才开始积水。`Puddle Build Rate` 和 Puddle Drain Rate 分别控制蓄水和退水速度。
调整晴雨雾感	Sunny Fog Density 和 Rainy Fog Density 分别设置晴天和雨天的指数高度雾密度。想让下雨时雾更浓，就把雨天密度调得更高。


如果只想让某一块地面少积水，到那块地面的材质实例里调 PuddleAmountMax。如果要改这块地面上哪里积水、哪里浅，用 RWS 水坑遮罩绘制。例如全局积水量和材质上限都为 1 时，Mask 灰度 0.2 对应当地归一化水位 0.2，实际水面还受地表高度和遮雨影响。
BP_RainSystem · 雨丝与风
想调整什么	参数与效果
让雨斜着下	开启 Rain Wind Enabled。`Rain Wind Direction Degrees` 调水平风向，`Rain Wind Tilt Degrees` 调雨丝倾斜角度。
让风向和雨势有变化	Rain Wind Jitter Degrees 调风向摆动幅度，`Rain Wind Jitter Period Seconds` 调摆动周期。`Rain Gust Blend` 和 Rain Gust Period Seconds 调阵风影响和周期。
调整雨粒子跟随高度	Follow Height 调雨粒子跟随时的垂直偏移，单位是厘米。


整体雨势由 BP_WeatherController 驱动。想做「雨更斜」，先调这里的风倾角。想做「雨势慢慢增强」，回天气控制器调过渡时长。
BP_RainDepthCapture · 屋檐与玻璃遮雨
想调整什么	参数与效果
让遮雨覆盖到指定区域	Coverage Width Cm 调整俯视深度捕获的覆盖宽度。可打开 Show Coverage Grid 查看范围，移动或调整覆盖范围后重新捕获。
让屋檐边缘过渡更柔和	调大 Edge Feather Cm，让遮雨边界的过渡区更宽。
让玻璃雨棚参与遮雨	在 Rain Depth Tiling 组件上开启 Include Translucent Glass Shelter。系统捕获时会处理受支持的半透明遮雨材质。


BP_RippleManager · 地面涟漪与落点水花
想调整什么	参数与效果
扩大地面涟漪工作范围	Coverage Size Cm 调整水平覆盖尺寸。新场景里先让范围盖住需要出现涟漪的地面。
让波纹更明显或留得更久	Ripple Amplitude 调法线波纹强度，`Ripple Lifetime` 调持续时间。
让波纹扩散更快或更远	Speed Cm Per Sec 调扩散速度，`Max Radius Cm` 调最大半径。
调整落点水花和同时显示的波纹数量	Splash Particles Per Impact 调单次落点的水花粒子数，`Max Active Ripples` 调同时活跃的涟漪上限。这两项也会影响运行开销。


示例里两种范围各管一件事。 BP_RainDepthCapture 的范围用于判断屋顶、屋檐和玻璃下方哪里被遮住。`BP_RippleManager` 的范围用于让需要的地面区域出现涟漪。接入新场景时，可以分别检查这两个范围。
