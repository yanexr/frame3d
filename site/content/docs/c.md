---
title: C and C++
seo: C and C++ library for rendering 3D models
description: Embed Frame3D with the stable C99 ABI or link the C++20 core library directly.
---

## C99 ABI

`frame3d_c.h` provides a stable C99 interface to `libframe3d` (`frame3d.dll` on Windows, `libframe3d.so` on Linux, `libframe3d.dylib` on macOS). All desktop release archives include the header and shared library.

Handles are opaque, returned buffers have explicit free functions, and options structs include a `struct_size` field initialized by helper functions so fields can be added safely across releases.

```c
#include <frame3d/frame3d_c.h>
#include <stdio.h>

int main(void) {
    frame3d_asset_t* asset = NULL;
    if (frame3d_asset_load_file("chair.glb", &asset) != FRAME3D_OK) {
        fprintf(stderr, "%s\n", frame3d_last_error());
        return 1;
    }

    frame3d_renderer_options_t ropts = frame3d_renderer_options_default();
    frame3d_renderer_t* renderer = NULL;
    frame3d_renderer_create(&ropts, &renderer);

    frame3d_render_options_t opts = frame3d_render_options_default();
    opts.width = opts.height = 512;
    opts.preset = "gallery";
    opts.azimuth_degrees = 30;

    frame3d_buffer_t webp = {0};
    if (frame3d_renderer_render_encoded(renderer, asset, &opts, FRAME3D_FORMAT_WEBP, 85.0f, &webp) == FRAME3D_OK) {
        FILE* f = fopen("chair.webp", "wb");
        fwrite(webp.data, 1, webp.size, f);
        fclose(f);
    }

    frame3d_buffer_free(&webp);
    frame3d_renderer_destroy(renderer);
    frame3d_asset_destroy(asset);
    return 0;
}
```

On Windows, define `FRAME3D_C_USE_DLL` before including `frame3d_c.h` when linking dynamically against `frame3d.dll`.

### API overview

| Function | Purpose |
| --- | --- |
| `frame3d_asset_load_file`, `frame3d_asset_load_memory` | Load a 3D model from disk or memory |
| `frame3d_asset_load_material` | Build a material preview asset (`sphere`, `table`, `drape`, `folds`) |
| `frame3d_asset_info_json`, `frame3d_asset_to_glb` | Serialize metadata as JSON or export a self-contained GLB |
| `frame3d_inspect_file_json` | Header-first JSON metadata without GPU initialization |
| `frame3d_inspect_file_quick`, `frame3d_inspect_memory_quick` | Fast counts and bounds in a C struct without JSON |
| `frame3d_renderer_create`, `frame3d_renderer_adapter_info` | Create a renderer and query the selected GPU/CPU adapter |
| `frame3d_renderer_render_rgba` | Render to tightly packed straight-alpha RGBA8 sRGB pixels |
| `frame3d_renderer_render_encoded` | Render directly to PNG, WebP, JPEG, or GIF bytes |
| `frame3d_encode_image`, `frame3d_encode_animation` | Encode RGBA8 frames to still images or animated WebP/GIF |
| `frame3d_image_free`, `frame3d_buffer_free` | Free library-allocated buffers |
| `frame3d_renderer_destroy`, `frame3d_asset_destroy` | Destroy opaque handles |
| `frame3d_version`, `frame3d_c_api_version`, `frame3d_last_error` | Version queries and thread-local error messages |

All functions return a `frame3d_status_t` (`FRAME3D_OK` on success; call `frame3d_last_error()` on failure). Create, use, and destroy a `frame3d_renderer_t` on the same thread.

Always initialize `frame3d_render_options_t` with `frame3d_render_options_default()`. It supports scene/lighting/view presets (`preset`, `lighting`, `view`) as well as direct overrides for camera, style, floor, backdrop, environment, directional/spot lights, and post-processing.

## C++20 core

The C++20 core (`include/frame3d/frame3d.hpp`, CMake target `frame3d_core`) backs the CLI, HTTP server, and C library. Link it directly when building Frame3D inside a CMake project:

```cpp
#include <frame3d/frame3d.hpp>
#include <fstream>

int main() {
    auto asset = frame3d::Asset::load("chair.glb");
    frame3d::Renderer renderer;

    frame3d::RenderRequest request;
    request.size = {512, 512};
    request.shots[0].orbit.azimuth_degrees = 30;
    request.style.style = frame3d::Style::clay;

    auto image = renderer.render(asset, request);
    auto bytes = frame3d::encode(image, frame3d::ImageFormat::webp);
    std::ofstream("chair.webp", std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
```

A `RenderRequest` can contain multiple shots. Call `renderer.render(asset, request, on_frame)` to stream rendered frames while reusing the uploaded model, shaders, and lights. Unlike the C ABI, the C++ API may change between minor releases.
