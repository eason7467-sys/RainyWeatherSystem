<div align="center">

<img src="./docs/media/logo.svg" width="96" height="96" alt="Rainy Weather System Logo" />

<h1>Rainy Weather System</h1>

<p><strong>Real-Time Procedural Rainy Weather System &amp; Toolset for Unreal Engine 5.8</strong><br />
Dynamic Clear-to-Rain Transitions · Roof &amp; Glass Occlusion · Per-Object UV Puddle Painting · GPU HLSL Ripples · Niagara Rain &amp; Splashes</p>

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

<p><a href="./README.md">简体中文</a> · <strong>English</strong></p>

</div>

---

## Visual Showcase

### Dynamic Clear-to-Rain Transitions × Real-Time Sky, Lighting & Volumetric Clouds

A unified weather timeline smoothly transitions between sunny baseline lighting, building overcast clouds, heavy rainfall with accumulating puddles, and post-rain drying—synchronized across Directional Light, Sky Light, Volumetric Cloud coverage, Exponential Height Fog, and surface wetness.

![Heavy Rain Panorama](./docs/media/02_storm_overview.jpg)

<details>
<summary>Click to view the matching Sunny Baseline panorama for comparison</summary>
<br />

![Sunny Baseline Panorama](./docs/media/01_sunny_overview.jpg)

</details>

### Physical Rain Occlusion × Per-Object UV Puddles & Real-Time GPU Ripples

Top-down tiled depth capture automatically computes rain shelter under eaves, corridors, umbrellas, and translucent glass canopies. Paired with normal-to-height maps for natural crevice pooling, custom HLSL batched ripple rendering, and Niagara impact splashes.

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/media/03_eaves_dry_wet.jpg" alt="Eave Rain Occlusion and Wet-Dry Transition" />
      <br />
      <sub><b>Eave Occlusion</b> · Crisp sheltered dry ground blending into wet reflective flagstones</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/media/05_umbrella_shelter.jpg" alt="Umbrella Shelter and Ground Ripples" />
      <br />
      <sub><b>Shelter &amp; Ripples</b> · Rain occlusion under an oiled-paper umbrella with live ground reflections</sub>
    </td>
  </tr>
</table>

<details>
<summary>Click to view more close-up renders (Canopy Puddle Painting &amp; Roof Tile Splashes)</summary>
<br />

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/media/04_canopy_puddles.jpg" alt="Per-Object UV Puddle Painting on Fabric Canopy" />
      <br />
      <sub><b>Per-Object UV Puddle Mask</b> · Artist-painted water pooling &amp; concentric ripples on cloth</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/media/06_tiled_roof_splash.jpg" alt="Roof Tile Raindrop Impact Splashes" />
      <br />
      <sub><b>Roof Tile Splashes</b> · Real-time raindrop impact splashes on elevated ceramic tiles</sub>
    </td>
  </tr>
</table>

</details>

---

## Download & Quick Start

1. Download the standalone project archive `RainyWeatherSystem_UE5.8.zip` from [Releases](https://github.com/eason7467-sys/RainyWeatherSystem/releases) (includes plugins, materials, Blueprints, and the showcase level).
2. Extract it and open `RainyWeatherSystem.uproject` with **Unreal Engine 5.8**.
3. Open `L_WeatherShowcase` and press **Play (PIE)** to experience live clear-to-rain transitions, wind-driven rain streaks, splashes, and water ripples.

> **2K 60fps Real-Time Showcase Video:** [Watch on Bilibili](https://www.bilibili.com/video/BV1AWkyz9EfX/)

---

## Plugin Source Architecture

All 6 custom C++ / HLSL plugins are available directly in this repository for source inspection and integration:

| Plugin Module | Responsibility | Key Entry |
| :--- | :--- | :--- |
| **`RippleBatch`** | GPU batched water ripple rendering, impact splash management, native weather sky & volumetric cloud control | [RippleBatch.usf (HLSL)](./Plugins/RippleBatch/Shaders/RippleBatch.usf) · [Source](./Plugins/RippleBatch/Source) |
| **`RainDepthCaptureTools`** | Top-down orthographic depth tiling for roofs, eaves, and translucent glass canopy occlusion | [Source](./Plugins/RainDepthCaptureTools/Source) |
| **`PuddleMaskTools`** | In-editor per-object UV water-depth puddle mask painting panel (`RWS 水坑遮罩绘制`) & pixel I/O | [Source](./Plugins/PuddleMaskTools/Source) |
| **`SurfaceMaterialTools`** | Batch material integration toolset for injecting wetness, puddles, and ripple layers | [Source](./Plugins/SurfaceMaterialTools/Source) |
| **`NormalHeightTools`** | Normal-map-to-height-map generation for realistic crevice pooling and wet/dry edge masks | [Source](./Plugins/NormalHeightTools/Source) |
| **`MaterialShaderMapping`** | Custom virtual shader path registration and material shader mapping helpers | [Source](./Plugins/MaterialShaderMapping/Source) |

---

## Core Blueprints & Parameter Tuning

Open `L_WeatherShowcase`, select the corresponding Blueprint Actor in the **World Outliner**, and search for the parameters below in the **Details** panel. Press **Play (PIE)** to preview live rain streaks, splashes, and water ripples.

### `BP_WeatherController` · Weather Controller

- **Scrub clear-to-rain transitions manually:** Enable `Use Manual Weather Scrub` and drag `Manual Weather Time`. `0` is clear/sunny, and moving toward `1` smoothly transitions into heavy rain.
- **Make rain build up or clear more slowly:** Increase `Rain Rise Seconds` or `Rain Fall Seconds` to lengthen the ramp-up or ramp-down duration.
- **Adjust surface wetting and drying speeds:** Increase `Wet Build Rate` for faster surface wetting; increase `Wet Dry Rate` for faster drying after rain stops.
- **Control when and how fast puddles form:** A higher `Puddle Start Wetness` requires wetter surfaces before puddles begin to accumulate. `Puddle Build Rate` and `Puddle Drain Rate` control puddle growth and evaporation speeds respectively.
- **Make rainy fog denser:** Set `Rainy Fog Density` higher than `Sunny Fog Density`. These two values control Exponential Height Fog density in rainy vs. sunny conditions.

> [!TIP]
> To reduce puddle accumulation on a single surface, lower its material instance parameter `PuddleAmountMax`. To control exactly where puddles pool or stay shallow on a specific mesh, use **RWS Puddle Mask Paint (`RWS 水坑遮罩绘制`)**. When both global puddle amount and the material cap are `1`, a mask grayscale value of `0.2` corresponds to a normalized local water level of `0.2`. Actual visible puddles are also affected by surface height and rain occlusion.

### `BP_RainSystem` · Rain Streaks & Wind

- **Make rain fall at an angle:** Enable `Rain Wind Enabled`, set horizontal wind direction with `Rain Wind Direction Degrees`, and adjust rain streak slant with `Rain Wind Tilt Degrees`.
- **Add dynamic wind sway and gusts:** Use `Rain Wind Jitter Degrees` for sway amplitude and `Rain Wind Jitter Period Seconds` for sway cycle. `Rain Gust Blend` and `Rain Gust Period Seconds` adjust gust strength and period.
- **Adjust rain particle follow height:** `Follow Height` controls the vertical offset (in cm) of the rain emitter as it follows the camera/player.

### `BP_RainDepthCapture` · Roof, Eave & Glass Rain Occlusion

- **Cover a target area with rain occlusion:** Adjust the top-down capture width via `Coverage Width Cm` and enable `Show Coverage Grid` to visualize bounds. Re-run the capture after moving the Actor or changing the coverage width.
- **Soften dry/wet edges under eaves:** Increase `Edge Feather Cm` to widen the transition band along occlusion boundaries.
- **Include glass canopies in rain occlusion:** Select the `Rain Depth Tiling` component, enable `Include Translucent Glass Shelter`, and re-run the capture so supported translucent shelter materials block rain properly.

### `BP_RippleManager` · Ground Ripples & Impact Splashes

- **Set the active ripple area:** Adjust `Coverage Size Cm` to cover the horizontal ground area where ripples should appear.
- **Make ripples more prominent and longer-lasting:** Increase `Ripple Amplitude` and `Ripple Lifetime`.
- **Make ripples expand faster and wider:** Increase `Speed Cm Per Sec` and `Max Radius Cm`.
- **Control splash and ripple density:** `Splash Particles Per Impact` sets the particle count spawned per raindrop impact, and `Max Active Ripples` caps concurrent active ripples. Raising these values increases runtime cost.

> [!NOTE]
> When integrating into your own scene, verify both coverage areas separately: use `BP_RainDepthCapture` to cover zones requiring rain occlusion, and `BP_RippleManager` to cover ground areas where ripples should be visible.
