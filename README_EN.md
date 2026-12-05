[简体中文](./README.md) | English

# Rainy Weather System

A real-time rainy weather system built for **Unreal Engine 5.8**, featuring dynamic clear-to-rain transitions, surface wetness, per-object UV puddle painting, roof/eave rain occlusion, real-time ripples, and Niagara rain streaks & splashes.

## Download & Quick Start

Download the standalone project ZIP from [Releases](https://github.com/eason7467-sys/RainyWeatherSystem/releases). Extract it, open `RainyWeatherSystem.uproject` with **Unreal Engine 5.8**, load `L_WeatherShowcase`, and click **Play**.

## Showcase Video

- Bilibili: https://www.bilibili.com/video/BV1AWkyz9EfX/

## Core Blueprints & Parameter Tuning

Open `L_WeatherShowcase`, select the corresponding Blueprint Actor in the **World Outliner**, and search for the parameters below in the **Details** panel. Press **Play (PIE)** to preview live rain streaks, splashes, and water ripples.

### BP_WeatherController · Weather Controller

- **Scrub clear-to-rain transitions manually:** Enable `Use Manual Weather Scrub` and drag `Manual Weather Time`. `0` is clear/sunny, and moving toward `1` smoothly transitions into heavy rain.
- **Make rain build up or clear more slowly:** Increase `Rain Rise Seconds` or `Rain Fall Seconds` to lengthen the ramp-up or ramp-down duration.
- **Adjust surface wetting and drying speeds:** Increase `Wet Build Rate` for faster surface wetting; increase `Wet Dry Rate` for faster drying after rain stops.
- **Control when and how fast puddles form:** A higher `Puddle Start Wetness` requires wetter surfaces before puddles begin to accumulate. `Puddle Build Rate` and `Puddle Drain Rate` control puddle growth and evaporation speeds respectively.
- **Make rainy fog denser:** Set `Rainy Fog Density` higher than `Sunny Fog Density`. These two values control Exponential Height Fog density in rainy vs. sunny conditions.

> To reduce puddle accumulation on a single surface, lower its material instance parameter `PuddleAmountMax`. To control exactly where puddles pool or stay shallow on a specific mesh, use **RWS Puddle Mask Paint (RWS 水坑遮罩绘制)**. When both global puddle amount and the material cap are `1`, a mask grayscale value of `0.2` corresponds to a normalized local water level of `0.2`. Actual visible puddles are also affected by surface height and rain occlusion.

### BP_RainSystem · Rain Streaks & Wind

- **Make rain fall at an angle:** Enable `Rain Wind Enabled`, set horizontal wind direction with `Rain Wind Direction Degrees`, and adjust rain streak slant with `Rain Wind Tilt Degrees`.
- **Add dynamic wind sway and gusts:** Use `Rain Wind Jitter Degrees` for sway amplitude and `Rain Wind Jitter Period Seconds` for sway cycle. `Rain Gust Blend` and `Rain Gust Period Seconds` adjust gust strength and period.
- **Adjust rain particle follow height:** `Follow Height` controls the vertical offset (in cm) of the rain emitter as it follows the camera/player.

### BP_RainDepthCapture · Roof, Eave & Glass Rain Occlusion

- **Cover a target area with rain occlusion:** Adjust the top-down capture width via `Coverage Width Cm` and enable `Show Coverage Grid` to visualize bounds. Re-run the capture after moving the Actor or changing the coverage width.
- **Soften dry/wet edges under eaves:** Increase `Edge Feather Cm` to widen the transition band along occlusion boundaries.
- **Include glass canopies in rain occlusion:** Select the `Rain Depth Tiling` component, enable `Include Translucent Glass Shelter`, and re-run the capture so supported translucent shelter materials block rain properly.

### BP_RippleManager · Ground Ripples & Impact Splashes

- **Set the active ripple area:** Adjust `Coverage Size Cm` to cover the horizontal ground area where ripples should appear.
- **Make ripples more prominent and longer-lasting:** Increase `Ripple Amplitude` and `Ripple Lifetime`.
- **Make ripples expand faster and wider:** Increase `Speed Cm Per Sec` and `Max Radius Cm`.
- **Control splash and ripple density:** `Splash Particles Per Impact` sets the particle count spawned per raindrop impact, and `Max Active Ripples` caps concurrent active ripples. Raising these values increases runtime cost.

> When integrating into your own scene, verify both coverage areas separately: use `BP_RainDepthCapture` to cover zones requiring rain occlusion, and `BP_RippleManager` to cover ground areas where ripples should be visible.
