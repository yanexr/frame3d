---
name: frame3d
description: Renders 3D models (GLB, glTF, OBJ, FBX, STL, PLY, 3MF, USD/USDZ) to images, turntable animations, and depth, normal, or mask passes, reads their metadata, and converts them to GLB with the frame3d CLI. Use when a task involves viewing, checking, screenshotting, thumbnailing, comparing, or converting a 3D file, or verifying a generated 3D model visually.
license: MIT
compatibility: Needs the frame3d binary on PATH, or Docker. Works without a display or GPU.
---

# Frame3D

Check with `frame3d --version`. If it is missing, use Docker with the same arguments, or see https://frame3d.dev/docs/install.md:

```sh
docker run --rm -v "$PWD:/work" -w /work ghcr.io/yanexr/frame3d:cpu render model.glb -o out.png
```

## Look at a model

```sh
frame3d inspect model.glb                                  # counts, size, clips
frame3d render model.glb --inspect-sheet --size 512 -o check.png    # materials, clay, wireframe, normals in one image
frame3d render model.glb --contact-sheet --size 512 -o views.png    # the model from several sides
```

Open the images and look at them. Clay shows the shape without textures. `inspect --json` adds node, material, and variant names, and gets long for rigged models.

## Render

```sh
frame3d render model.glb --size 1024 -o out.png                     # transparent background, neutral light
frame3d render model.glb --preset gallery --size 1024 -o out.webp   # studio scene
frame3d render model.glb --motion turntable --frames 24 -o spin.webp
frame3d render model.glb --data-pack --size 512 --output-dir pack   # RGB, depth, normals, part masks, camera.json
frame3d convert model.fbx -o model.glb
```

- The default size is 256. Set `--size EDGE` or `--size WxH`.
- Existing files are not replaced without `--force`.
- The output extension picks the format: png, webp, jpg, gif. mp4 and webm need ffmpeg on PATH.
- Angle: `--azimuth 90 --elevation 20`, or `--view front`.
- Parts and animation: `--node NAME`, `--variant NAME`, `--clip NAME --time 0.5`, with names from `inspect --json`.
- Valid preset, style, view, and motion names: `frame3d presets --json`. Do not guess them.
- Failures exit with code 1 and print one `frame3d: ...` line to stderr.

## More than a few renders

Send one JSON job per line to a single process, which keeps the model and renderer loaded:

```sh
frame3d batch <<'EOF'
{"id":1,"input":"a.glb","output":"front.webp","size":512,"azimuth":0}
{"id":2,"input":"a.glb","output":"side.webp","size":512,"azimuth":90}
{"id":3,"op":"inspect","input":"b.glb","fast":true}
{"id":4,"op":"convert","input":"c.fbx","output":"c.glb"}
EOF
```

Each job answers with one JSON line. Check `ok` on every line: failed jobs have `error`, renders `outputs`, conversions `output`, and inspections `info`.

## Details

Read only the page you need:

- Every flag: https://frame3d.dev/docs/cli-reference.md
- Job fields: https://frame3d.dev/docs/batch.md
- HTTP server: https://frame3d.dev/docs/http.md
- Python, Node.js, C: https://frame3d.dev/docs/python.md, https://frame3d.dev/docs/node.md, https://frame3d.dev/docs/c.md
- Material previews: https://frame3d.dev/docs/materials.md
- All pages: https://frame3d.dev/llms.txt
