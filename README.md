简体中文 | [English](./README_EN.md)

# Rainy Weather System

基于 Unreal Engine 5.8 的实时雨天系统，包含晴雨过渡、材质湿润、逐物体 UV 水坑绘制、屋顶遮雨、涟漪、Niagara 雨滴和水花。

## 下载和运行

从 [Releases](https://github.com/eason7467-sys/RainyWeatherSystem/releases) 下载完整工程 ZIP。解压后用 UE 5.8 打开 `RainyWeatherSystem.uproject`，进入 `L_WeatherShowcase` 并点击运行。
## 演示视频

https://www.bilibili.com/video/BV1AWkyz9EfX/?spm_id_from=333.1387.homepage.video_card.click

## 核心蓝图与参数调节

打开 `L_WeatherShowcase`，在 **World Outliner（世界大纲）** 中选中对应的蓝图 Actor，再到 **Details（细节）** 面板搜索下文的参数名。查看雨丝、水花和涟漪时，请点击 **Play（运行）**。

### BP_WeatherController · 天气控制器

- **手动查看晴雨过渡。** 开启 `Use Manual Weather Scrub`，拖动 `Manual Weather Time`。`0` 对应晴天，往 `1` 调可逐步查看强降雨状态。
- **让雨来得更慢、停得更慢。** 调大 `Rain Rise Seconds` 或 `Rain Fall Seconds`，分别延长雨势增强或减弱的时间。
- **调整地面湿润和干燥的速度。** 调大 `Wet Build Rate`，地面变湿更快。调大 `Wet Dry Rate`，停雨后干得更快。
- **调整积水出现的时机和速度。** `Puddle Start Wetness` 越高，地面需要越湿才开始积水。`Puddle Build Rate` 和 `Puddle Drain Rate` 分别控制积水增长和消退的速度。
- **让雨天雾更浓。** 把 `Rainy Fog Density` 设得比 `Sunny Fog Density` 高。这两个值分别控制雨天和晴天的指数高度雾密度。

> 只想让某一块地面少积水，可以调它的材质实例参数 `PuddleAmountMax`。想指定这块地面哪里积水、哪里浅，用 **RWS 水坑遮罩绘制**。当全局积水量和材质上限都为 `1` 时，Mask 灰度 `0.2` 对应当地归一化水位 `0.2`。实际可见的积水还受地表高度和遮雨影响。

### BP_RainSystem · 雨丝与风

- **让雨斜着下。** 开启 `Rain Wind Enabled`，用 `Rain Wind Direction Degrees` 设定水平风向，用 `Rain Wind Tilt Degrees` 调整雨丝倾斜角度。
- **让风向随时间摆动。** `Rain Wind Jitter Degrees` 调摆动幅度，`Rain Wind Jitter Period Seconds` 调摆动周期。`Rain Gust Blend` 和 `Rain Gust Period Seconds` 分别调整阵风的影响程度和周期。
- **移动雨粒子的跟随高度。** `Follow Height` 控制雨粒子跟随时的垂直偏移，单位是厘米。

### BP_RainDepthCapture · 屋檐与玻璃遮雨

- **让遮雨捕获覆盖指定区域。** 用 `Coverage Width Cm` 调整俯视捕获的宽度，打开 `Show Coverage Grid` 查看范围。移动 Actor 或改变覆盖宽度后，重新执行捕获。
- **让屋檐下的干湿边缘更柔和。** 调大 `Edge Feather Cm`，让遮雨边缘的过渡区域变宽。
- **让玻璃雨棚参与遮雨。** 选中 `Rain Depth Tiling` 组件，开启 `Include Translucent Glass Shelter`，再重新捕获。系统会在捕获时处理受支持的半透明遮雨材质。

### BP_RippleManager · 地面涟漪与落点水花

- **调整涟漪出现的范围。** 用 `Coverage Size Cm` 设置水平覆盖尺寸，让它盖住需要显示涟漪的地面。
- **让波纹更明显、持续更久。** 分别调大 `Ripple Amplitude` 和 `Ripple Lifetime`。
- **让波纹扩散得更快、更远。** 分别调大 `Speed Cm Per Sec` 和 `Max Radius Cm`。
- **调整水花和涟漪的数量。** `Splash Particles Per Impact` 控制单次落点产生的水花粒子数，`Max Active Ripples` 控制同时活跃的涟漪上限。调高这两项会增加运行开销。

> 接入自己的场景时，分别检查两个覆盖范围。用 `BP_RainDepthCapture` 覆盖需要计算遮雨的区域，用 `BP_RippleManager` 覆盖需要显示涟漪的地面。
