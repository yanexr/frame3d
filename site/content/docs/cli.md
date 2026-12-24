---
title: Command line
seo: Render 3D models from the command line
description: Render images and animations, inspect metadata, convert formats, and list presets with frame3d.
---

The `frame3d` CLI has six subcommands:

- `render`: render a still image, contact sheet, animation, frame sequence, or multi-pass data pack.
- `inspect`: print model metadata without initializing a GPU.
- `convert`: convert any supported 3D format or material preview into a self-contained `.glb`.
- `batch`: process streaming JSONL render, inspect, and convert jobs in a single warm session.
- `serve`: run the built-in stateless HTTP/1.1 API server.
- `presets`: list installed scene presets, lighting, styles, views, motions, and environments.

Every subcommand accepts `--help`. See the [CLI reference](/docs/cli-reference/) for every flag.

## Render

```sh
frame3d render model.glb -o model.webp
```

The output file extension picks the format: `.png`, `.webp`, `.jpg`/`.jpeg`, `.gif`, or `.mp4`/`.webm` (when rendering a motion or animation clip with `ffmpeg` on `PATH`). Use `-o -` with `--format` to write directly to stdout.

The default size is 256 × 256. Pass `--size` as a single square edge or any `WIDTHxHEIGHT` from `1` to `8192` pixels per edge (any aspect ratio; auto-framing fits the model cleanly inside the frame):

```sh
frame3d render model.glb --size 1024 -o model.png
frame3d render model.glb --size 1920x1080 -o banner.webp
```

Existing files are not overwritten unless you pass `-f` or `--force`.

### Presets and overrides

A scene preset configures lighting, floor, backdrop, camera, and post-processing in one flag:

```sh
frame3d render model.glb --preset gallery -o gallery.webp
frame3d render model.glb --preset blueprint -o blueprint.webp
```

Override any individual setting on top of a preset:

```sh
frame3d render model.glb --preset gallery --style clay --lighting warm -o clay.webp
```

See [Presets and styles](/docs/presets/) and [Lighting and backdrops](/docs/lighting/) for all available options.

### Transparent cutouts

```sh
frame3d render model.glb --preset product --transparent -o cutout.png
```

`--transparent` clears the backdrop to transparent alpha and turns opaque studio floors into a shadow catcher so only the contact shadow remains. Output uses straight (unpremultiplied) alpha.

### Camera angles

```sh
frame3d render model.glb --azimuth 90 --elevation 30 -o side.webp
frame3d render model.glb --view isometric -o iso.webp
```

See [Camera and framing](/docs/camera/) for named views, projection, and exact camera placement.

### JSON output

Pass `--json` to print output paths, shot count, and the selected graphics adapter as JSON:

```sh
frame3d render model.glb -o model.webp --json
```

```json
{"adapter":"llvmpipe (LLVM 19.1.7, 256 bits)","device":"cpu","outputs":["model.webp"],"shots":1}
```

Pass `-q` or `--quiet` to suppress stdout path output.

## Inspect

```sh
frame3d inspect model.glb
```

```text
lubricant_spray_4k.gltf (gltf)
1 scene(s), 3 node(s), 3 mesh(es), 1 material(s), 3 texture(s), 0 variant(s)
3712 vertices, 5476 triangles
Bounds size: 0.0669858 x 0.164881 x 0.064591
No animation clips
```

Pass `--json` for structured metadata (`format`, `bounds`, `stats`, `scenes`, `nodes`, `meshes`, `materials`, `textures`, `variants`, `clips`, `extensions_used`). Add `--fast` for header-first inspection that skips decoding binary buffers and textures on `.glb`, `.gltf`, and binary `.stl` files.

```sh
frame3d inspect model.glb --fast --json
```

Use node, clip, and variant names from `inspect` with `--node`, `--clip`, and `--variant`.

## Convert

Convert any supported input format, including `.fbx`, `.obj` (with `.mtl` and textures), `.usd`/`.usdz`, `.stl`, `.ply`, `.3mf`, or loose `.gltf` files, into a single self-contained `.glb` without initializing a GPU:

```sh
frame3d convert model.fbx -o model.glb
frame3d convert scene.usdz -o scene.glb --json
```

See [Convert to GLB](/docs/convert/) for folders, servers, and code.

You can also pack a [material preview](/docs/materials/) into a `.glb`:

```sh
frame3d convert oak_wood.gltf --material sphere -o oak-sphere.glb
```

## Presets

```sh
frame3d presets
frame3d presets --json
```

The JSON output lists `scenes`, `lighting`, `motion`, `views`, `styles`, `environments`, `material_shapes`, `input_formats`, `output_formats`, and `animated_formats`.

## Exit codes and errors

`frame3d` exits with `0` on success and `1` on failure. Error messages are written to stderr with a `frame3d:` prefix:

```text
frame3d: unknown animation clip Run; run frame3d inspect to list clips
```
