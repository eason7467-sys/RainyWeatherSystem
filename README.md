<div align="center">

<img src="./docs/media/logo.svg" width="96" height="96" alt="Rainy Weather System Logo" />

<h1>Rainy Weather System</h1>

<p><strong>基于 Unreal Engine 5.8 的实时程序化雨天系统与工具链</strong><br />
动态晴雨过渡 · 屋檐与玻璃实时遮雨 · 逐物体 UV 水坑绘制 · GPU HLSL 水波涟漪 · Niagara 雨滴与水花</p>

<p>
  <a href="https://github.com/eason7467-sys/RainyWeatherSystem/releases">
    <img src="https://img.shields.io/badge/DOWNLOAD-UE_5.8_PROJECT_ZIP-5865F2?style=for-the-badge" alt="Download UE 5.8 Project ZIP" />
  </a>
  <img src="https://img.shields.io/badge/ENGINE-UNREAL_ENGINE_5.8-0EA5E9?style=for-the-badge" alt="Unreal Engine 5.8" />
  <img src="https://img.shields.io/badge/STACK-C%2B%2B_%C2%B7_HLSL_%C2%B7_NIAGARA-10B981?style=for-the-badge" alt="C++ HLSL Niagara" />
  <a href="https://www.bilibili.com/video/BV1AWkyz9EfX/">
    <img src="https://img.shields.io/badge/SHOWCASE-BILIBILI_2K_60FPS-FB7299?style=for-the-badge" alt="Bilibili 2K 60fps Showcase" />
  </a>
</p>

<p><strong>简体中文</strong> · <a href="./README_EN.md">English</a></p>

</div>

---

## 实机一览

### 1. 内置示例关卡 `L_WeatherShowcase`（下载即玩）

下载 [Releases](https://github.com/eason7467-sys/RainyWeatherSystem/releases) 中的完整工程包并打开 `L_WeatherShowcase`，即可直接体验如下全部实机内容——包含 14 组 PBR / 自发光 / 单层水体 / 半透明玻璃对照展台、逐物体 UV 水坑绘制实验区（LAB01）以及几何遮雨对照实验区（LAB02）。

![L_WeatherShowcase 主展廊暴雨实机](./docs/media/showcase_02_rainy.jpg)

<details>
<summary>点击查看同机位「晴天基准」全景对比</summary>
<br />

![L_WeatherShowcase 主展廊晴天基准](./docs/media/showcase_01_sunny.jpg)

</details>

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/media/showcase_03_water_glass.jpg" alt="单层水体、半透明水面涟漪与竖向玻璃流滴" />
      <br />
      <sub><b>水面涟漪与玻璃流滴</b> · 单层水体、半透明水面波纹、遮雨石板与透明/磨砂玻璃雨滴</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/media/showcase_04_shelter_lab.jpg" alt="LAB02 几何遮雨对照实验区" />
      <br />
      <sub><b>几何遮雨对照（LAB02）</b> · 顶板遮挡下的干燥球体与暴露淋湿球体及地面干湿边界对比</sub>
    </td>
  </tr>
</table>

### 2. 第三方复杂场景接入实测

> [!NOTE]
> 以下画面为将本系统插件接入第三方写实日式古镇资产的实际运行测试效果，用于验证复杂屋檐、油纸伞、布棚与石板地面的迁移表现。因体积与第三方资产授权限制，该古镇场景不包含在 Release 工程包中。

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/media/03_eaves_dry_wet.jpg" alt="第三方场景屋檐实时遮雨与干湿过渡" />
      <br />
      <sub><b>屋檐遮雨</b> · 檐下干燥地面与檐外积水反光自然衔接</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/media/05_umbrella_shelter.jpg" alt="第三方场景油纸伞遮雨与广场积水涟漪" />
      <br />
      <sub><b>动态遮雨与涟漪</b> · 伞下避雨空间、湿润木质与石板水坑</sub>
    </td>
  </tr>
</table>

<details>
<summary>点击展开更多第三方场景实测图（晴雨全景对比 · 布棚 UV 手绘水坑 · 高空青瓦水花）</summary>
<br />

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/media/02_storm_overview.jpg" alt="第三方场景暴雨全景" />
      <br />
      <sub><b>暴雨全景</b> · 阴云大气光照、雨丝与广域地面积水反光</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/media/01_sunny_overview.jpg" alt="第三方场景晴天全景对比" />
      <br />
      <sub><b>晴天基准对比</b> · 同机位体积云与晴日光照平滑过渡</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/media/04_canopy_puddles.jpg" alt="布棚顶部逐物体UV手绘水坑与水波涟漪" />
      <br />
      <sub><b>逐物体 UV 水坑遮罩</b> · 精确控制布棚凹陷处积水与同心涟漪</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/media/06_tiled_roof_splash.jpg" alt="高空青瓦雨滴落点水花与古镇全景" />
      <br />
      <sub><b>高空青瓦落点水花</b> · 屋顶瓦片实时雨滴碰撞溅射与远景雨雾</sub>
    </td>
  </tr>
</table>

</details>

---

## 下载与运行

1. 前往 [Releases](https://github.com/eason7467-sys/RainyWeatherSystem/releases) 下载完整独立工程包 `RainyWeatherSystem_UE5.8.zip`（包含插件、材质、蓝图与内置示例关卡 `L_WeatherShowcase`）。
2. 解压后使用 **Unreal Engine 5.8** 打开 `RainyWeatherSystem.uproject`。
3. 打开示例关卡 `L_WeatherShowcase`，点击 **Play（运行）** 即可实时体验完整晴雨过渡、风场雨丝、水花与水波涟漪。

> **演示视频（2K 60fps 实机录制）：** [前往 Bilibili 观看完整演示](https://www.bilibili.com/video/BV1AWkyz9EfX/)

---

## 核心插件源码架构

本仓库主页直接提供全部 6 个自研 C++ / HLSL 插件的纯文本源码，方便查阅实现细节与二次集成：

| 插件模块 | 核心职责 | 关键入口 |
| :--- | :--- | :--- |
| **`RippleBatch`** | GPU 批量水波涟漪渲染、落点水花管理、天气天空与体积云原生驱动 | [RippleBatch.usf (HLSL)](./Plugins/RippleBatch/Shaders/RippleBatch.usf) · [源码目录](./Plugins/RippleBatch/Source) |
| **`RainDepthCaptureTools`** | 俯视正交深度瓦片捕获，处理屋檐、建筑与半透明玻璃雨棚遮雨 | [源码目录](./Plugins/RainDepthCaptureTools/Source) |
| **`PuddleMaskTools`** | 编辑器内逐物体 UV 水坑深度遮罩绘制面板（`RWS 水坑遮罩绘制`）与像素 I/O | [源码目录](./Plugins/PuddleMaskTools/Source) |
| **`SurfaceMaterialTools`** | 场景材质一键批量接入雨天湿润、积水与涟漪管线的工具集 | [源码目录](./Plugins/SurfaceMaterialTools/Source) |
| **`NormalHeightTools`** | 由法线贴图生成地表高度贴图，辅助砖缝积水与干湿渐变过渡 | [源码目录](./Plugins/NormalHeightTools/Source) |
| **`MaterialShaderMapping`** | 材质着色器虚拟路径与渲染映射辅助模块 | [源码目录](./Plugins/MaterialShaderMapping/Source) |

---

## 核心蓝图与参数调节

打开 `L_WeatherShowcase`，在 **World Outliner（世界大纲）** 中选中对应的蓝图 Actor，再到 **Details（细节）** 面板搜索下文的参数名。查看雨丝、水花和涟漪时，请点击 **Play（运行）**。

### `BP_WeatherController` · 天气控制器

- **手动查看晴雨过渡。** 开启 `Use Manual Weather Scrub`，拖动 `Manual Weather Time`。`0` 对应晴天，往 `1` 调可逐步查看强降雨状态。
- **让雨来得更慢、停得更慢。** 调大 `Rain Rise Seconds` 或 `Rain Fall Seconds`，分别延长雨势增强或减弱的时间。
- **调整地面湿润和干燥的速度。** 调大 `Wet Build Rate`，地面变湿更快。调大 `Wet Dry Rate`，停雨后干得更快。
- **调整积水出现的时机和速度。** `Puddle Start Wetness` 越高，地面需要越湿才开始积水。`Puddle Build Rate` 和 `Puddle Drain Rate` 分别控制积水增长和消退的速度。
- **让雨天雾更浓。** 把 `Rainy Fog Density` 设得比 `Sunny Fog Density` 高。这两个值分别控制雨天和晴天的指数高度雾密度。

> [!TIP]
> 只想让某一块地面少积水，可以调它的材质实例参数 `PuddleAmountMax`。想指定这块地面哪里积水、哪里浅，用 **RWS 水坑遮罩绘制**。当全局积水量和材质上限都为 `1` 时，Mask 灰度 `0.2` 对应当地归一化水位 `0.2`。实际可见的积水还受地表高度和遮雨影响。

### `BP_RainSystem` · 雨丝与风

- **让雨斜着下。** 开启 `Rain Wind Enabled`，用 `Rain Wind Direction Degrees` 设定水平风向，用 `Rain Wind Tilt Degrees` 调整雨丝倾斜角度。
- **让风向随时间摆动。** `Rain Wind Jitter Degrees` 调摆动幅度，`Rain Wind Jitter Period Seconds` 调摆动周期。`Rain Gust Blend` 和 `Rain Gust Period Seconds` 分别调整阵风的影响程度和周期。
- **移动雨粒子的跟随高度。** `Follow Height` 控制雨粒子跟随时的垂直偏移，单位是厘米。

### `BP_RainDepthCapture` · 屋檐与玻璃遮雨

- **让遮雨捕获覆盖指定区域。** 用 `Coverage Width Cm` 调整俯视捕获的宽度，打开 `Show Coverage Grid` 查看范围。移动 Actor 或改变覆盖宽度后，重新执行捕获。
- **让屋檐下的干湿边缘更柔和。** 调大 `Edge Feather Cm`，让遮雨边缘的过渡区域变宽。
- **让玻璃雨棚参与遮雨。** 选中 `Rain Depth Tiling` 组件，开启 `Include Translucent Glass Shelter`，再重新捕获。系统会在捕获时处理受支持的半透明遮雨材质。

### `BP_RippleManager` · 地面涟漪与落点水花

- **调整涟漪出现的范围。** 用 `Coverage Size Cm` 设置水平覆盖尺寸，让它盖住需要显示涟漪的地面。
- **让波纹更明显、持续更久。** 分别调大 `Ripple Amplitude` 和 `Ripple Lifetime`。
- **让波纹扩散得更快、更远。** 分别调大 `Speed Cm Per Sec` 和 `Max Radius Cm`。
- **调整水花和涟漪的数量。** `Splash Particles Per Impact` 控制单次落点产生的水花粒子数，`Max Active Ripples` 控制同时活跃的涟漪上限。调高这两项会增加运行开销。

> [!NOTE]
> 接入自己的场景时，请分别检查两个覆盖范围：用 `BP_RainDepthCapture` 覆盖需要计算遮雨的区域，用 `BP_RippleManager` 覆盖需要显示涟漪的地面。
