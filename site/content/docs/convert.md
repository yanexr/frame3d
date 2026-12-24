---
title: Convert to GLB
seo: Convert FBX, OBJ, STL, and USDZ to GLB
description: Convert FBX, OBJ, STL, PLY, 3MF, USD, and glTF files to a single self-contained GLB from the command line, over HTTP, or in Python and Node.js.
---

`frame3d convert` writes any [supported 3D format](/docs/formats/) to one binary `.glb` with its textures and buffers inside. It runs on the CPU and does not start the renderer.

```sh
frame3d convert model.fbx -o model.glb
frame3d convert model.obj -o model.glb
frame3d convert scene.usdz -o scene.glb
frame3d convert scene.gltf -o scene.glb
```

For `.obj` and `.gltf`, keep the `.mtl`, `.bin`, and texture files at the paths the model refers to. They are read from there and packed into the output.

Existing files are kept unless you pass `--force`. Use `-o -` to write the file to stdout, or `--json` to print the output path and size in bytes.

## Check the result

```sh
frame3d inspect model.glb
frame3d render model.glb --inspect-sheet --size 512 -o check.png
```

`inspect` lists the bounds, materials, textures, and animation clips. The sheet shows the model with its materials, as clay, as wireframe, and as normals.

Animation clips in glTF and FBX files are kept. STL and PLY files do not record which way is up, so if one lies on its side, turn it when rendering with [`--object-rotation`](/docs/camera/#rotate-the-model).

## Convert a folder

```sh
for f in *.fbx; do frame3d convert "$f" -o "${f%.fbx}.glb"; done
```

In PowerShell:

```powershell
Get-ChildItem *.fbx | ForEach-Object { frame3d convert $_.Name -o "$($_.BaseName).glb" }
```

[Batch processing](/docs/batch/) also accepts `convert` jobs, next to render and inspect jobs.

## From a server or code

```sh
curl --data-binary @part.fbx "http://localhost:8080/convert?filename=part.fbx" -o part.glb
```

The [HTTP server](/docs/http/) takes a `.zip` for models with separate texture files. The same conversion is available in [Python](/docs/python/), [Node.js](/docs/node/), and [C](/docs/c/).
