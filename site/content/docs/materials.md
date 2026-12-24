---
title: Material previews
seo: PBR material previews on a sphere or cloth
description: Render standalone PBR materials or texture folders on a sphere, tabletop, or draped cloth.
---

`--material` renders a material onto built-in preview geometry instead of the model's own meshes. Pass either a `.gltf`/`.glb` file or a folder of PBR texture maps:

```sh
frame3d render oak_wood_planks_4k.gltf --material sphere --size 720 -o oak.webp
frame3d render velour_velvet_4k.gltf --material drape --size 720 -o velvet.webp
frame3d render dark_rock_4k.gltf --material table --preset surface --size 1520x760 -o rock.webp
```

Browse rendered samples and their commands in the [presets gallery](/presets/#materials).

## Preview shapes

- **`sphere`**: highlights roughness, specular reflections, and normal detail across curved surfaces.
- **`table`**: lays the material flat for wood planks, stone, tiles, and repeating seams.
- **`drape`**: hangs cloth over a ball with a natural hem.
- **`folds`**: twists cloth across a tabletop to show patterns and sheen across creases.

Both cloth shapes use fixed pre-simulated geometry so every fabric sample is framed identically.

Without `--preset`, material previews default to `swatch` lighting (a broad overhead softbox with a cool rim light). `--preset surface` provides a close framing tailored for `table` and `folds`. Try `--lighting raking` to bring out stone or plaster relief, or `--lighting neutral` for flat, even color inspection.

## Choosing a material

When a glTF/GLB file contains multiple materials, select one by zero-based index with `--material-index`. Run `frame3d inspect file.gltf --json` to list available materials.

A glTF/GLB file that contains a single material and no mesh geometry renders automatically as a sphere, both from the CLI and in desktop file manager thumbnails.

## Texture folders

Pass a directory containing a single set of PNG or JPEG maps. Frame3D matches maps by tokens in the filename separated by `_`, `-`, or `.` (for example `oak_diff_4k.jpg`):

| Map | Recognized filename tokens |
| --- | --- |
| Base color (required) | `basecolor`, `base_color`, `diff`, `diffuse`, `albedo`, `color`, `col` |
| Normal (OpenGL) | `nor_gl`, `normalgl`, `normal` |
| Roughness | `rough`, `roughness` |
| Ambient occlusion | `ao` |
| Packed ORM / ARM | `arm`, `orm` (R = occlusion, G = roughness, B = metallic) |

Keep one resolution per folder. When a `.gltf` material file is available, prefer it over a raw folder so scalar factors and UV transforms are preserved.

## Tiling and displacement

`--tiles` controls UV repetition from just above `0` up to `128` (default `1`; on a sphere, one tile wraps twice around the circumference).

For `sphere` and `table`, `--height-map` displaces actual mesh geometry using a grayscale image. `--displacement` sets the elevation scale from `-1` to `1` (defaults to `0.1` when a height map is supplied; the sphere has radius `1` and the table is `2` units wide):

```sh
frame3d render dark_rock_4k.gltf --material table --height-map dark_rock_disp_1k.jpg --displacement 0.08 --tiles 2 -o rock.png
```

If you pass a nonzero `--displacement` without `--height-map`, Frame3D estimates relief from the normal map. Supply an actual height map when accurate silhouette displacement matters.

## Turntables, batch, and APIs

Multi-angle renders of the same material reuse the generated mesh and decoded textures:

```sh
frame3d render oak_wood_planks_4k.gltf --material sphere --motion turntable --frames 24 --fps 24 --max-texture-size 1024 --size 256 -o spin.webp
```

- **Batch and Node.js:** pass `material`, `material_index`, `tiles`, `height_map`, and `displacement`.
- **HTTP server:** pass `material`, `material_index`, `tiles`, and `displacement` as query parameters with a `.glb` or `.zip` texture bundle.
- **Python:** `frame3d.Asset.load_material(path, "drape", tiles=1.5)`
- **C:** `frame3d_asset_load_material(...)`
- **Convert to GLB:** `frame3d convert oak_wood.gltf --material sphere -o oak-sphere.glb`
