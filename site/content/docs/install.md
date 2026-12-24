---
title: Install
seo: Install on Windows, Linux, macOS, or Docker
description: Install Frame3D on Windows, Linux, macOS, or Docker, or build from source.
---

Release archives, installers, Python wheels, and `SHA256SUMS.txt` are published on [GitHub Releases]({{releases}}).

## Windows

**Installer (recommended).** Download and run [`Frame3D-Setup-windows-x64.exe`]({{download:Frame3D-Setup-windows-x64.exe}}). It installs:

- `frame3d.exe` (optionally added to `PATH`)
- `frame3d.dll` and C headers
- Windows File Explorer 3D thumbnails and five sortable metadata columns

The installer requests administrator privileges once so Windows can register the Explorer column definitions system-wide.

**Portable ZIP.** Download and extract [`frame3d-windows-x64.zip`]({{download:frame3d-windows-x64.zip}}) to any folder. Run `frame3d.exe` directly from there. To enable per-user Explorer thumbnails without administrator rights, double-click `Install-Thumbnails.bat`. See [Desktop thumbnails](/docs/desktop/) for configuration options.

## Linux

Download the archive for your architecture ([`frame3d-linux-x64.tar.gz`]({{download:frame3d-linux-x64.tar.gz}}) or [`frame3d-linux-arm64.tar.gz`]({{download:frame3d-linux-arm64.tar.gz}})) and extract it:

```sh
tar -xzf frame3d-linux-x64.tar.gz
cd frame3d-linux-x64
sudo ln -s "$PWD/bin/frame3d" /usr/local/bin/frame3d
frame3d --version
```

The archive contains `bin/frame3d`, `lib/libframe3d.so`, `include/frame3d/frame3d_c.h`, preset data in `share/frame3d/`, and `install-thumbnailer.sh` for desktop file managers.

Frame3D uses the system Vulkan loader. On headless machines without a GPU, install Mesa's software Vulkan driver (`mesa-vulkan-drivers` on Debian and Ubuntu) or use the `cpu` Docker image.

## macOS

Download [`frame3d-macos-arm64.tar.gz`]({{download:frame3d-macos-arm64.tar.gz}}) for Apple Silicon Macs. It uses Apple Metal natively and requires no Vulkan SDK:

```sh
tar -xzf frame3d-macos-arm64.tar.gz
cd frame3d-macos-arm64
sudo ln -s "$PWD/bin/frame3d" /usr/local/bin/frame3d
frame3d --version
```

The archive includes `bin/frame3d`, `lib/libframe3d.dylib`, `include/frame3d/frame3d_c.h`, and `share/frame3d/`. A `frame3d.rb` Homebrew formula is also attached to each GitHub Release. If macOS Gatekeeper blocks a browser-downloaded archive, remove the quarantine attribute on the extracted folder:

```sh
xattr -dr com.apple.quarantine ./frame3d-macos-arm64
```

On Intel Macs, or if you prefer containers, run the CPU Docker images.

## Docker

Mount the folder containing your models and pass any `frame3d` command:

```sh
docker run --rm -v "$PWD:/work" -w /work {{image}}:cpu render model.glb -o model.webp
```

Five container variants are published: GPU, CPU (llvmpipe or SwiftShader), and ready-to-run HTTP servers. See [Docker](/docs/docker/) for details.

## Verify downloads

```sh
sha256sum -c SHA256SUMS.txt --ignore-missing
```

In Windows PowerShell:

```powershell
Get-FileHash .\Frame3D-Setup-windows-x64.exe -Algorithm SHA256
```

## Build from source

Building natively requires CMake, a C++20 compiler, Filament 1.81.1, and Vulkan headers/loader (Windows and Linux) or Xcode/Metal (macOS). Exact build commands for all three platforms are in [`.github/workflows/ci.yml`]({{github}}/blob/main/.github/workflows/ci.yml) and [`Dockerfile`]({{github}}/blob/main/Dockerfile).

To build and run the full Linux test suite inside Docker:

```sh
docker build --target test -t frame3d:test .
```

On Windows, pass `-DFRAME3D_BUILD_WIN_THUMBNAILER=ON` to build the File Explorer shell extension (`frame3d_thumb.dll`).
