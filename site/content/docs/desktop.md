---
title: Desktop thumbnails
seo: 3D file thumbnails for Windows Explorer and Linux
description: Show thumbnails for GLB, glTF, STL, OBJ, FBX, PLY, 3MF, and USD files in Windows File Explorer, GNOME Files, Dolphin, Nemo, and Thunar.
---

Frame3D generates thumbnail previews for 3D models directly inside your file manager. On Windows, it also adds five metadata columns so you can inspect and sort asset folders by triangle count, dimensions, textures, or animations.

Supported formats: `.glb`, `.gltf`, `.obj`, `.fbx`, `.stl`, `.ply`, `.3mf`, `.usd`, `.usda`, `.usdc`, `.usdz`.

A `.gltf` or `.glb` file containing a single material and no meshes renders automatically as a [material sphere](/docs/materials/).

## Windows

1. Download and run [`Frame3D-Setup-windows-x64.exe`]({{download:Frame3D-Setup-windows-x64.exe}}).
2. Keep **Enable Windows File Explorer 3D thumbnails** checked.
3. Open any folder of 3D files and switch to **View → Large icons** (or **Extra large icons**).

Thumbnails render with a transparent background and a soft contact shadow so they stay readable in both light and dark Explorer themes. Everything runs locally on your computer.

### Sortable metadata columns

The installer registers five columns in File Explorer:

| Column | Shows |
| --- | --- |
| Triangles | Total triangle count |
| Vertices | Total vertex count |
| 3D Dimensions | Bounding box size (width × height × depth) |
| Textures | Number of textures |
| Animations | Number of animation clips |

To enable them, switch to **View → Details**, right-click any column header, choose **More…**, and check the columns you want. Click a header to sort.

For `.glb`, `.gltf`, and binary `.stl` files, Frame3D reads counts and bounds directly from the file header without decoding geometry or textures, so sorting large folders remains fast. Hovering over a file displays its type, triangle count, 3D dimensions (with `m` units for glTF/GLB), and size, while the Details pane and Properties dialog show all five fields.

### Install without administrator rights

If you cannot run the installer, use the portable ZIP:

1. Download and extract [`frame3d-windows-x64.zip`]({{download:frame3d-windows-x64.zip}}).
2. Double-click `Install-Thumbnails.bat`.

This registers thumbnails for your current user account without administrator rights. Because Windows only loads custom column definitions from the system registry, enabling the five sortable columns later requires one-time elevation:

```powershell
.\install-windows-thumbnails.ps1 -WithProperties
```

Keep the extracted folder in place, as File Explorer loads `frame3d_thumb.dll` from it. Run `Uninstall-Thumbnails.bat` to remove the registration.

### Customize thumbnail appearance

Create a `thumbnail.json` file at `%LOCALAPPDATA%\Frame3D\thumbnail.json` (no administrator rights needed), or next to `frame3d_thumb.dll` (typically `C:\Program Files\Frame3D\thumbnail.json`). Frame3D reloads the file automatically when it changes:

```json
{
  "style": "clay",
  "shadow": false,
  "azimuth": 32,
  "elevation": 16,
  "max_file_mb": 256
}
```

| Key | Default | Values |
| --- | --- | --- |
| `style` | `"pbr"` | Any of the 17 built-in [surface styles](/docs/presets/#surface-styles) (such as `pbr`, `clay`, `clay-wire`, `wireframe`, `normals`, `matcap`, `toon`) |
| `shadow` | `true` | `true` or `false` |
| `azimuth` | `32` | Horizontal camera angle in degrees (-360 to 360) |
| `elevation` | `16` | Vertical camera angle in degrees (-85 to 85) |
| `max_file_mb` | `256` | Skip files larger than this size in MB (16 to 1024) |

Windows caches previously generated thumbnails. To force Explorer to re-render existing files after changing settings, clear the thumbnail cache via **Disk Cleanup → Thumbnails**.

## Linux

Frame3D works with file managers that follow the Freedesktop thumbnailer specification, including GNOME Files (Nautilus), Dolphin, Nemo, and Thunar.

```sh
tar -xzf frame3d-linux-x64.tar.gz
cd frame3d-linux-x64
sudo ln -s "$PWD/bin/frame3d" /usr/local/bin/frame3d
./install-thumbnailer.sh
```

Run `./install-thumbnailer.sh` as your user to install for your account, or with `sudo` to install system-wide. If your file manager previously failed to thumbnail 3D files, clear its failure cache and reopen the folder:

```sh
rm -rf ~/.cache/thumbnails/fail
```

You can test the exact command the thumbnailer runs by hand:

```sh
frame3d render model.glb --transparent --size 256 --max-texture-size 512 --format png --force -o thumb.png
```

## macOS

A Finder thumbnail extension is not currently included. macOS Quick Look previews `.usdz` files natively; for rendering `.glb`, `.fbx`, `.obj`, `.stl`, and other formats on Apple Silicon Macs, use the native macOS CLI bundle.

## Notes

- Thumbnails render in the background and are cached by the OS.
- Files larger than `max_file_mb` (default 256 MB on Windows) or unsupported formats such as `.blend` are skipped.
