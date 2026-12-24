---
title: Presets and styles
seo: Scene presets and surface styles
description: Scene presets, surface styles, post-processing, and custom JSON presets.
---

Frame3D splits visual configuration into composable parts. A **scene preset** (`--preset`) sets lighting, surface style, floor, backdrop, camera, and post-processing all at once; individual flags override any single part.

Run `frame3d presets` to list everything installed, or browse visual examples in the [presets gallery](/presets/). For HDRI environments, skyboxes, backdrops, and floors, see [Lighting and backdrops](/docs/lighting/).

Without a preset, Frame3D renders a transparent cutout with neutral lighting, PBR Neutral tone mapping, and no floor.

## Scene presets

Pass `--preset <name>` to apply a built-in scene, or pass a path to your own `.json` file (`--preset ./my-scene.json`).

| Preset | Description |
| --- | --- |
| `catalog` | Transparent cutout with a longer perspective lens |
| `gallery` | Bright studio room with a soft satin floor reflection |
| `gallery-dark` | Dark studio with a glossy reflective floor |
| `product` | Soft showroom lighting on a gray gradient with a satin floor |
| `studio-sweep` | Seamless gray studio sweep with a soft ground shadow |
| `museum` | Warm overhead key against a dark umber backdrop |
| `limelight` | Warm light strip across a dark floor with a cool key |
| `editorial` | Warm key light on a dark brown backdrop with a contact shadow |
| `pastel` | Soft lilac gradient with a gentle shadow |
| `dramatic` | Low-key side lighting on a dark glossy floor |
| `backlit` | Strong rim light from behind on a glossy floor |
| `rim` | Opposing amber and blue edge lights on dark gray |
| `split` | Cool and warm lighting from opposite sides |
| `neon` | Colored rim lights on a dark satin floor |
| `outdoor` | Overcast daylight on a matte ground plane |
| `sculpt` | Matte clay shading under dramatic side lighting |
| `maquette` | Warm white architectural study finish |
| `cad` | Isometric orthographic camera on a light gray gradient |
| `blueprint` | White technical line drawing on blueprint blue |
| `drawing` | Isometric black-and-white line drawing |
| `elevation` | Front orthographic line drawing on white |
| `surface` | Close crop for [material tabletop and fabric previews](/docs/materials/) |
| `exploded` | Showroom lighting with multi-part assemblies pulled apart |

## Surface styles

`--style <name>` replaces the model's materials for the render without modifying the source file.

| Style | Purpose |
| --- | --- |
| `pbr` | Original model materials and textures (default) |
| `clay` | Uniform matte surface for checking form without textures |
| `wireframe` | Triangle edges on a transparent background |
| `clay-wire` | Matte clay surface with wireframe overlay |
| `normals` | World-space surface normals mapped to RGB |
| `toon` | Flat cel-shaded lighting |
| `matcap` | Sculpting-style lit sphere shading |
| `zebra` | Reflection stripes for inspecting surface curvature |
| `xray` | Translucent shading for inspecting internal geometry |
| `uv-checker` | Checkerboard pattern for spotting UV stretching and seams |
| `parts` | Shaded color per mesh part |
| `part-id` | Exact flat RGB color per mesh part (no anti-aliasing) for masks |
| `depth` | Linear camera-forward depth (white near, dark far) |
| `depth-color` | False-color depth (yellow near, violet far) |
| `silhouette` | Solid white foreground mask |
| `linework` | Dark outlines and visible creases on white faces |
| `blueprint` | Visible depth contours and creases on blue |

Note that `wireframe` and `clay-wire` skip primitives compressed with Draco.

## Post-processing

| Flag | Values / Default | Effect |
| --- | --- | --- |
| `--tone-mapper` | `pbr-neutral` (default), `aces`, `agx`, `linear` | HDR tone mapping curve |
| `--exposure` | `-8` to `8` (default `0`) | Exposure adjustment in EV stops |
| `--msaa` | `1`, `2`, or `4` (default `4`) | Anti-aliasing sample count |
| `--ssao` / `--no-ssao` | off by default | Screen-space ambient occlusion (perspective cameras only) |
| `--bloom` / `--no-bloom` | off by default | Soft glow around bright highlights |
| `--vignette` / `--no-vignette` | off by default | Subtle corner darkening |
| `--dof` / `--no-dof` | off by default | Depth of field |

## Custom JSON presets

Built-in presets live in `share/frame3d/presets/` (`scenes/`, `lighting/`, and `motion/`). Each file is plain JSON with `"version": 1`.

You can copy an existing preset, edit it, and pass the file path directly to `--preset` or `--lighting`:

```sh
frame3d render model.glb --preset ./studio-custom.json -o render.webp
```

A minimal custom scene preset looks like this:

```json
{
  "version": 1,
  "lighting": "showroom",
  "style": { "name": "pbr" },
  "floor": {
    "mode": "satin",
    "color": [0.12, 0.12, 0.13],
    "roughness": 0.35,
    "reflection": 0.25
  },
  "backdrop": {
    "mode": "radial",
    "top_or_center": [0.22, 0.23, 0.25, 1.0],
    "bottom_or_edge": [0.08, 0.085, 0.095, 1.0],
    "falloff": 1.2
  },
  "orbit": {
    "azimuth": 35,
    "elevation": 18,
    "projection": "perspective",
    "fov": 32
  },
  "post": {
    "tone_mapper": "agx",
    "exposure": 0.1,
    "ssao": true
  }
}
```

For an emissive floor light strip like the `limelight` preset, add `floor.strip_color` (linear RGB) and `floor.strip_rect` (`[center_x, center_z, half_width, half_depth]` in multiples of the model's bounding radius) alongside a spotlight in the lighting preset.
