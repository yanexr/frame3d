---
title: Lighting, environments, and backdrops
seo: HDRI lighting, backdrops, and studio floors
short: Lighting and backdrops
description: Set custom HDRI lighting, show a visible skybox, configure solid or gradient backdrops, and add studio floors.
---

Frame3D lights models with physically based image-based lighting (IBL) plus optional directional and spot lights. By default, the environment lights and reflects on the model while the background stays transparent. You can swap the environment image, display it behind the model as a skybox, or pair it with a solid color, studio gradient, and floor.

## Lighting presets

`--lighting <name>` sets the environment, intensity, and directional or spot lights. When combined with `--preset`, it replaces only the preset's lighting while keeping the floor, backdrop, and camera.

```sh
frame3d render bust.glb --preset sculpt --lighting backlit -o bust.webp
```

Built-in lighting presets: `neutral` (default), `studio`, `showroom`, `museum`, `rim`, `limelight`, `gallery-dark`, `studio-sweep`, `swatch`, `raking`, `paper`, `warm`, `pastel`, `dramatic`, `backlit`, `split`, `outdoor`, `neon`, `cad`, `blueprint`.

You can also pass a custom lighting JSON file: `--lighting ./my-lights.json`.

## Environment maps (HDRI)

`--environment` sets the image-based light source. It accepts:

- **HDRI files:** Radiance `.hdr`, OpenEXR `.exr`, UltraHDR `.jpg` (with HDR gain map), standard equirectangular `.jpg`/`.png`, or prefiltered Filament `.ktx` cubemaps (with an optional `.sh.txt` spherical harmonics sidecar).
- **Bundled image environments:** `photo-studio`, `overcast`, `warm-loft`.
- **Built-in procedural studios:** `neutral`, `swatch`, `softbox`, `low-key`, `color-gels`, `studio`, `gallery`, `showroom`, `pastel`, `dramatic`, `warm`, `editorial`, `cad` (all work as bare names or with a `procedural:` prefix).

```sh
# Light a model with a custom HDRI file
frame3d render car.glb --environment ./studio.hdr -o car.webp

# Rotate the lighting and adjust brightness (in lux)
frame3d render car.glb --environment ./studio.exr --env-rotation 120 --env-intensity 45000 -o car.webp

# Use a bundled environment
frame3d render car.glb --environment warm-loft -o car.webp
```

In `frame3d batch`, `frame3d serve`, and the SDKs, prefiltered environments are cached in memory (up to 8 environments) so repeated renders reuse the same cubemap without re-filtering.

## Visible skybox

By default, an environment map illuminates the model without appearing behind it. Pass `--backdrop environment` to render the environment map as a visible 360° skybox behind the subject:

```sh
frame3d render car.glb --environment ./parking_lot.hdr --backdrop environment --env-rotation 90 -o car-skybox.webp
frame3d render car.glb --environment warm-loft --backdrop environment -o car-loft.webp
```

`--env-rotation` rotates both the indirect reflections and the visible skybox together, so the background stays aligned with the lighting on the model. If you want HDRI lighting on a transparent cutout instead, leave `--backdrop` unset (or pass `--transparent`).

## Solid colors and studio backdrops

Use `--background` for a solid background color (sRGB hex `#RRGGBB`, `#RRGGBBAA`, or linear `R,G,B[,A]` in `[0, 1]`):

```sh
frame3d render chair.glb --background "#f4f4f2" -o chair.png
frame3d render chair.glb --background "#14161a" --floor shadow-catcher -o chair-dark.png
```

Use `--backdrop` to pick how the background is drawn:

| Mode | Appearance |
| --- | --- |
| `solid` | Flat color from `--background` (transparent when alpha is 0) |
| `radial` | Center-to-edge studio vignette gradient |
| `vertical` | Top-to-bottom studio gradient |
| `smoke` | Mottled dark studio backdrop |
| `slit` | Subtle vertical light band backdrop |
| `environment` | Visible 360° skybox from `--environment` |

Set custom gradient colors directly on the command line with `--backdrop-colors TOP_OR_CENTER,BOTTOM_OR_EDGE` (defaults `--backdrop` to `radial` if unset):

```sh
frame3d render chair.glb --backdrop-colors "#5f5f5f,#141414" -o radial.webp
frame3d render chair.glb --backdrop vertical --backdrop-colors "#e8ecf2,#9aa3b2" -o vertical.webp
```

To customize gradient `falloff` as well, edit a [custom scene preset](/docs/presets/#custom-json-presets) or use the C/Python APIs.

## Floors and reflections

`--floor` places a ground plane under the model's lowest point:

| Mode | Appearance |
| --- | --- |
| `none` | No ground plane (default) |
| `shadow-catcher` | Invisible floor that receives only soft contact shadows (ideal for transparent cutouts) |
| `matte` | Diffuse non-reflective studio floor |
| `satin` | Semi-reflective floor (default planar reflection `0.28`) |
| `glossy` | Reflective floor (default planar reflection `0.58`) |

```sh
# Transparent cutout with a soft contact shadow
frame3d render chair.glb --lighting showroom --floor shadow-catcher --transparent -o cutout.png

# Adjust shadow darkness (0–1) and softness (0 = crisp PCF, default 0.06 PCSS)
frame3d render chair.glb --lighting showroom --floor shadow-catcher --transparent --shadow-opacity 0.5 --shadow-softness 0.12 -o soft-shadow.png

# Reflective floor with custom reflection strength or tiled floor texture
frame3d render chair.glb --preset gallery --floor glossy --floor-reflection 0.5 -o glossy.webp
frame3d render chair.glb --preset gallery --floor matte --floor-texture ./concrete.jpg -o concrete.webp
```

## Custom lights in JSON

For direct control over key, fill, rim, and spot lights, create a lighting JSON file and pass it to `--lighting ./custom-light.json`:

```json
{
  "version": 1,
  "environment": "procedural:neutral",
  "intensity": 25000,
  "rotation_degrees": 0,
  "background": [0, 0, 0, 0],
  "shadow_map_size": 1024,
  "shadow_softness": 0.06,
  "lights": [
    {
      "direction": [-0.5, -0.85, -0.45],
      "color": [1.0, 0.98, 0.95],
      "intensity": 80000,
      "cast_shadows": true
    }
  ]
}
```

A lighting preset supports up to 5 directional lights (the strongest shadow-casting light casts soft PCSS shadows) and up to 8 spot lights.
