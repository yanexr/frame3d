---
title: 360° image viewer
seo: 360° product viewer from rendered images
description: Pre-render a grid of angles and build a lightweight drag-to-rotate viewer with no browser 3D engine.
---

If you want an interactive 360° product spin on a web page without shipping a WebGL engine or exposing the source 3D file, pre-render a grid of images with Frame3D and swap frames as the user drags. The interactive camera at the top of the [home page](/) uses this approach (36 angles across 4 elevations, 144 WebP frames).

## 1. Render the frame grid

Use a single `orbit-grid` command so every angle and elevation shares the same 3D center, camera distance, and lens. Rendering angles as separate commands fits each silhouette independently and can cause slight scale shifts between frames.

```sh
frame3d render camera.glb \
  --projection perspective --fov 28 \
  --motion orbit-grid --frames 36 --elevations 0,15,30,45 \
  --size 960 --format webp --webp-quality 84 --output-dir spin
```

Frames are written in ring order: `frame-0000.webp` through `frame-0035.webp` cover 0° elevation (0° to 350° azimuth), the next 36 cover 15°, and so on. The file index is `ring_index * frames_per_ring + azimuth_index`.

You can supply up to 64 elevations (between `-90` and `90`) and up to 360 frames per ring. For a single horizontal ring, use `--motion turntable --azimuth 0 --elevation 15 --frames 36`. When rendering an animated model, pass `--clip` and `--time` to hold one pose across the entire grid.

## 2. Wire up the viewer

```html
<img id="spin" src="spin/frame-0036.webp" width="960" height="960" alt="Camera, drag to rotate" draggable="false" style="touch-action: none">
<script>
  const img = document.getElementById("spin");
  const els = [0, 15, 30, 45];
  let az = 0, el = 1, start = null;

  const show = () => (img.src = `spin/frame-${String(el * 36 + az).padStart(4, "0")}.webp`);
  img.addEventListener("pointerdown", (e) => { start = [e.clientX, e.clientY, az, el]; img.setPointerCapture(e.pointerId); });
  img.addEventListener("pointerup", () => (start = null));
  img.addEventListener("pointermove", (e) => {
    if (!start) return;
    az = (((start[2] - Math.round((e.clientX - start[0]) / 12)) % 36) + 36) % 36;
    el = Math.min(els.length - 1, Math.max(0, start[3] + Math.round((e.clientY - start[1]) / 40)));
    show();
  });

  // Preload the starting elevation ring.
  for (let i = 36; i < 72; i++) new Image().src = `spin/frame-${String(i).padStart(4, "0")}.webp`;
</script>
```

Setting `touch-action: none` (or `pan-y` for horizontal-only spins) prevents touch drags from scrolling the page on mobile.

## Asset size tips

At 960 × 960, a transparent WebP of a detailed model is typically 30–60 KB, or ~1.5 MB for a 36-frame ring. Preload the starting ring first and fetch additional elevations only when the user tilts vertically. Render a second set at 480 × 480 for smaller viewports.

## Automation

Because the entire grid is a single `render` or `batch` request (`"motion": "orbit-grid", "elevations": [0, 15, 30, 45]`), you can regenerate spins automatically whenever source models change in CI or an asset pipeline.
