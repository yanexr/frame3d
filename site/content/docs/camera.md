---
title: Camera and framing
seo: Camera angles, views, and framing
description: Orbit angles, named views, projection, zoom, and explicit camera coordinates.
---

By default, Frame3D fits the whole model cleanly inside the frame from a three-quarter angle (azimuth 35°, elevation 22°). You can adjust the orbit angle, pick a named view, switch projection, or place the camera manually.

## Orbit camera

```sh
frame3d render model.glb --azimuth 90 --elevation 20 -o side.webp
```

- `--azimuth` rotates around the model in degrees (`0` is front, `90` is right, `180` is back).
- `--elevation` tilts the camera above or below the horizon in degrees (`0` is level, `90` looks straight down, `-90` looks straight up).
- `--zoom` scales the framing (`1.2` moves closer, `0.8` leaves more margin).
- `--padding` sets the framing margin multiplier around the model (default `1.12`; larger values leave more breathing room around the silhouette).

Auto-framing recalculates camera distance automatically so the model stays centered at any angle or aspect ratio.

## Output size and aspect ratio

`--size` accepts any square dimension or explicit `WIDTHxHEIGHT` from `1` to `8192` pixels per edge, at any aspect ratio:

```sh
frame3d render model.glb --size 1024 -o square.webp          # 1024 × 1024
frame3d render model.glb --size 1920x1080 -o banner.webp     # 16:9 widescreen
frame3d render model.glb --size 1200x630 -o og-card.webp     # social card
frame3d render model.glb --size 800x1200 -o portrait.webp    # vertical portrait
```

Auto-framing fits the model against both horizontal and vertical bounds, so wide banners and tall portraits stay cleanly framed without clipping.

## Named views

```sh
frame3d render model.glb --view front -o front.webp
```

| View | Azimuth | Elevation | Projection |
| --- | ---: | ---: | --- |
| `hero` | 32° | 18° | perspective |
| `three-quarter` | 35° | 22° | |
| `front` | 0° | 0° | |
| `right` | 90° | 0° | |
| `back` | 180° | 0° | |
| `left` | -90° | 0° | |
| `top` | 0° | 90° | |
| `bottom` | 0° | -90° | |
| `isometric` | 45° | 35.264° | orthographic |
| `rear-quarter` | 145° | 18° | |
| `low-angle` | 28° | 3° | perspective, 42° FOV |
| `high-angle` | 30° | 60° | perspective, 28° FOV |
| `portrait` | 18° | 8° | perspective, 32° FOV |

Repeat `--view` to render multiple views in one command, either into a directory or onto a [contact sheet](/docs/output/):

```sh
frame3d render model.glb --view front --view right --view top --output-dir views
```

## Projection and field of view

```sh
frame3d render model.glb --projection perspective --fov 28 -o tele.webp
frame3d render model.glb --projection ortho -o flat.webp
```

`--fov` sets the vertical field of view in degrees. Without a preset, Frame3D uses orthographic projection; scene presets choose whichever projection fits the look, and these flags override it.

## Exact camera placement

To match an external camera rig or render from fixed world coordinates, pass `--camera-pos` and `--camera-target` in model units:

```sh
frame3d render model.glb --camera-pos 0,0.6,3.2 --camera-target 0,0,0 --fov 35 -o shot.webp
```

| Flag | Description |
| --- | --- |
| `--camera-pos X,Y,Z` | Camera position (alias `--camera-position`) |
| `--camera-target X,Y,Z` | Look-at target |
| `--camera-up X,Y,Z` | Up vector (default `0,1,0`) |
| `--ortho-height` | Visible vertical span for an orthographic camera (default `2`) |
| `--near`, `--far` | Near and far clip planes (defaults `0.01`, `100`) |

`--camera-pos` and `--camera-target` must be provided together and cannot be combined with `--view`, `--azimuth`, or `--elevation`.

## Rotate the model

Use `--object-rotation X,Y,Z` to rotate the model in degrees before framing. This helps with files exported with Z-up instead of Y-up:

```sh
frame3d render part.stl --object-rotation -90,0,0 -o part.webp
```
