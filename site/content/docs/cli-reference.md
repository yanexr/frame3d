---
title: CLI reference
seo: CLI reference: every command and flag
description: Complete flag reference for frame3d render, inspect, convert, batch, serve, and presets.
---

```text
frame3d render <model> [options]
frame3d inspect <model> [--fast] [--json]
frame3d convert <model> -o <file.glb> [--material <shape>] [--force] [--json]
frame3d batch [--device auto|gpu|cpu] [--max-texture-size N] [--fail-fast]
frame3d serve [--host 0.0.0.0] [--port 8080] [--device auto|gpu|cpu] [--max-upload-mb 128] [--cache-mb 64] [--cors ORIGIN]
frame3d presets [--json]
frame3d --version
```

## render: output

| Flag | Default | Description |
| --- | --- | --- |
| `-o, --output <file>` | | Output path (`.png`, `.webp`, `.jpg`, `.gif`, `.mp4`, `.webm`, or `-` for stdout) |
| `--output-dir <dir>` | | Directory for individual frames, views, or a `--data-pack` |
| `--format <fmt>` | from extension (or `png`) | `png`, `webp`, `jpg`, `jpeg`, `gif`, `rgba`, `mp4`, `webm` |
| `--size <edge or WxH>` | `256` | Pixels per view, `1` to `8192` |
| `--webp-quality <0-100>` | `85` | WebP compression quality |
| `--jpeg-quality <1-100>` | `90` | JPEG compression quality |
| `--fps <1-120>` | `24` | Frame rate for animated WebP, GIF, MP4, or WebM |
| `--depth-format <fmt>` | `pfm` | Depth file format for `--data-pack`: `pfm`, `exr`, or `both` |
| `--transparent` | | Transparent background; opaque floors become a shadow catcher |
| `-f, --force` | | Overwrite existing output files |
| `-q, --quiet` | | Suppress stdout output path listing |
| `--json` | | Print output paths, shot count, adapter, and device as JSON |

## render: look and lighting

| Flag | Description |
| --- | --- |
| `--preset <name or file>` | Scene preset name or path to a custom `.json` file |
| `--lighting <name or file>` | Lighting preset (default `neutral`) or path to a custom `.json` file |
| `--style <name>` | `pbr`, `clay`, `wireframe`, `clay-wire`, `normals`, `toon`, `uv-checker`, `parts`, `part-id`, `xray`, `zebra`, `matcap`, `depth`, `depth-color`, `silhouette`, `linework`, `blueprint` |
| `--environment <name or file>` | Bundled (`photo-studio`, `overcast`, `warm-loft`), procedural (`neutral`, `swatch`, `softbox`, `low-key`, `color-gels`, `studio`, `gallery`, `showroom`, `pastel`, `dramatic`, `warm`, `editorial`, `cad`), `procedural:<name>`, or a `.ktx`/`.hdr`/`.exr`/`.jpg`/`.png` file |
| `--env-rotation <deg>` | Rotate environment lighting and visible skybox around Y in degrees |
| `--env-intensity <lux>` | Environment brightness in lux (default `30000`) |
| `--background <color>` | Solid background color: `#RRGGBB`, `#RRGGBBAA`, or linear `R,G,B[,A]` |
| `--backdrop <mode>` | `solid`, `radial`, `vertical`, `smoke`, `slit`, `environment` (visible skybox) |
| `--backdrop-colors <A,B>` | Two gradient hex colors as `TOP_OR_CENTER,BOTTOM_OR_EDGE` (e.g. `#5f5f5f,#141414`); defaults `--backdrop` to `radial` if unset |
| `--floor <mode>` | `none`, `shadow-catcher`, `matte`, `satin`, `glossy` |
| `--floor-reflection <0-1>` | Planar floor reflection strength |
| `--shadow-opacity <0-1>` | Floor shadow-catcher opacity (default `0.65`) |
| `--shadow-softness <0-1>` | Directional shadow softness (`0` = crisp PCF, default `0.06` PCSS) |
| `--floor-texture <file>` | PNG, JPEG, or WebP albedo texture tiled on the floor |
| `--tone-mapper <name>` | `pbr-neutral` (default), `aces`, `agx`, `linear` |
| `--exposure <ev>` | Exposure offset in EV (`-8` to `8`) |
| `--msaa <1\|2\|4>` | Anti-aliasing sample count (default `4`) |
| `--ssao` / `--no-ssao` | Toggle screen-space ambient occlusion (perspective views only) |
| `--bloom` / `--no-bloom` | Toggle bloom |
| `--vignette` / `--no-vignette` | Toggle vignette |
| `--dof` / `--no-dof` | Toggle depth of field |

## render: material previews

| Flag | Description |
| --- | --- |
| `--material <shape>` | Preview a glTF/GLB material or texture folder on `sphere`, `table`, `drape`, or `folds` |
| `--material-index <n>` | Zero-based material index (default `0`) |
| `--tiles <n>` | UV repeat count, `> 0` up to `128` (default `1`) |
| `--height-map <path>` | Grayscale height map for `sphere` or `table` displacement |
| `--displacement <n>` | Relief scale in `[-1, 1]` (estimates from normals if no height map is given) |

## render: camera

| Flag | Default | Description |
| --- | --- | --- |
| `--azimuth <deg>` | `35` | Horizontal angle around the model |
| `--elevation <deg>` | `22` | Vertical angle above the model (`-90` to `90`) |
| `--zoom <factor>` | `1` | Framing zoom multiplier |
| `--padding <factor>` | `1.12` | Orbit framing margin multiplier (positive number) |
| `--projection ortho\|perspective` | | Override camera projection |
| `--fov <deg>` | `35` | Vertical field of view for perspective cameras |
| `--view <name>` | | Repeatable named view: `hero`, `front`, `right`, `back`, `left`, `top`, `bottom`, `three-quarter`, `isometric`, `portrait`, `low-angle`, `high-angle`, `rear-quarter` |
| `--camera-pos X,Y,Z` | | Explicit camera position (alias `--camera-position`; requires `--camera-target`) |
| `--camera-target X,Y,Z` | | Explicit look-at target |
| `--camera-up X,Y,Z` | `0,1,0` | Explicit camera up vector |
| `--ortho-height <h>` | `2` | Visible height for an explicit orthographic camera |
| `--near`, `--far` | `0.01`, `100` | Near and far clip planes for an explicit camera |
| `--object-rotation X,Y,Z` | | Rotate the model in Euler degrees before framing |

## render: sheets, sequences, and passes

| Flag | Description |
| --- | --- |
| `--contact-sheet` | Combine labeled views into one image (default: `front`, `three-quarter`, `right`, `back`) |
| `--inspect-sheet` | 2 × 2 diagnostic sheet: PBR, clay, clay-wire, normals |
| `--ortho-sheet` | 6-view orthographic sheet: front, right, back, left, top, bottom |
| `--motion <name>` | `turntable`, `spin`, `orbit-grid`, `crane`, `push-in`, `pendulum`, `showcase`, `explode`, `reveal` |
| `--frames <1-360>` | Total frames for a motion or clip, or frames per ring for `orbit-grid` |
| `--elevations <list>` | 1–64 comma-separated elevation angles for `orbit-grid` (e.g. `0,15,30,45`) |
| `--data-pack` | Write RGB, depth (PNG + PFM/EXR), normals, part-id masks, and `camera.json` into `--output-dir` |

## render: model and device

| Flag | Description |
| --- | --- |
| `--scene <i>` | Zero-based glTF scene index |
| `--clip <name>`, `--clip-index <i>` | Authored animation clip |
| `--time <s>` | Timestamp in seconds within the selected clip |
| `--start-time <s>`, `--end-time <s>` | Time range in seconds for clip frame sequences (`--frames`) |
| `--variant <name or i>`, `--variant-index <i>` | glTF material variant |
| `--node <name or i>`, `--node-index <i>` | Isolate a node subtree (repeatable) |
| `--explode <factor>` | Separate multi-part assemblies by this factor |
| `--explode-mode <mode>` | `radial`, `axial`, `vertical`, `horizontal` |
| `--max-texture-size <px>` | Cap decoded texture resolution (`0` = adapter default) |
| `--device auto\|gpu\|cpu` | Adapter selection policy |

## convert

| Flag | Description |
| --- | --- |
| `-o, --output <file.glb>` | Output `.glb` path or `-` for stdout (required) |
| `--material <shape>` | Optional material preview geometry (`sphere`, `table`, `drape`, `folds`) |
| `--material-index`, `--tiles`, `--height-map`, `--displacement` | Material preview options (require `--material`) |
| `-f, --force` | Overwrite existing output file |
| `--json` | Print output path, byte size, and source format as JSON |

## Environment variables

| Variable | Description |
| --- | --- |
| `FRAME3D_DATA_DIR` | Directory containing `presets/` and `environments/` when not adjacent to the binary |
| `FRAME3D_VERBOSE` | Set to `1` to print Filament/renderer diagnostic logs to stderr |
| `FRAME3D_HOST`, `FRAME3D_PORT`, `FRAME3D_DEVICE`, `FRAME3D_MAX_UPLOAD_MB`, `FRAME3D_CACHE_MB`, `FRAME3D_MAX_TEXTURE_SIZE`, `FRAME3D_CORS` | Default configuration for `frame3d serve` |
| `VK_DRIVER_FILES` | Select a specific Vulkan ICD JSON (e.g. Mesa llvmpipe) |
| `LP_NUM_THREADS` | Worker thread count for Mesa llvmpipe |
