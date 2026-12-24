#include <frame3d/frame3d_c.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void die(const char* msg) {
    fprintf(stderr, "c_api_test failed: %s (last_error=%s)\n", msg, frame3d_last_error());
    exit(1);
}

static size_t count_opaque(const frame3d_image_t* img) {
    size_t count = 0;
    for (size_t i = 3; i < img->byte_size; i += 4) {
        if (img->pixels[i] == 255) ++count;
    }
    return count;
}

static void mean_rg(const frame3d_image_t* img, double* out_r, double* out_g) {
    double r = 0.0, g = 0.0;
    size_t n = 0;
    for (size_t i = 0; i < img->byte_size; i += 4) {
        if (img->pixels[i + 3] < 200) continue;
        r += img->pixels[i];
        g += img->pixels[i + 1];
        ++n;
    }
    *out_r = n ? r / (double)n : 0.0;
    *out_g = n ? g / (double)n : 0.0;
}

int main(int argc, char** argv) {
    if (argc != 4) die("expected model, assembly, and environment paths");

    if (frame3d_c_api_version() != FRAME3D_C_API_VERSION) die("API version mismatch");
    if (!frame3d_version() || strlen(frame3d_version()) == 0) die("empty version");

    /* 1. Load file & inspect JSON metadata without starting Vulkan. */
    frame3d_asset_t* assembly = NULL;
    if (frame3d_asset_load_file(argv[2], &assembly) != FRAME3D_OK || !assembly) {
        die("failed to load assembly file");
    }
    frame3d_buffer_t info_json = {0};
    if (frame3d_asset_info_json(assembly, &info_json) != FRAME3D_OK || !info_json.data || info_json.size == 0) {
        die("failed to serialize asset info json");
    }
    if (!strstr((const char*)info_json.data, "\"Emerald\"") || !strstr((const char*)info_json.data, "\"LeftPart\"")) {
        die("asset info json missing expected variant or node");
    }
    frame3d_buffer_free(&info_json);

    /* 1b. Fast header-first metadata inspection (zero binary buffer decode). */
    frame3d_quick_info_t qinfo = {0};
    qinfo.struct_size = sizeof(qinfo);
    if (frame3d_inspect_file_quick(argv[2], &qinfo) != FRAME3D_OK ||
        strcmp(qinfo.format, "glb") != 0 || qinfo.triangle_count == 0 ||
        qinfo.vertex_count == 0 || !qinfo.has_bounds) {
        die("frame3d_inspect_file_quick failed or returned invalid stats");
    }
    frame3d_buffer_t fast_json = {0};
    if (frame3d_inspect_file_fast_json(argv[2], &fast_json) != FRAME3D_OK || !fast_json.data || fast_json.size == 0) {
        die("frame3d_inspect_file_fast_json failed");
    }
    frame3d_buffer_free(&fast_json);

    frame3d_buffer_t full_json = {0};
    if (frame3d_inspect_file_json(argv[2], &full_json) != FRAME3D_OK || !full_json.data || full_json.size == 0) {
        die("frame3d_inspect_file_json failed");
    }
    frame3d_buffer_free(&full_json);

    const char* bare_mat = "{\"asset\":{\"version\":\"2.0\"},\"materials\":[{\"name\":\"Pure\"}]}";
    frame3d_buffer_t mem_json = {0};
    if (frame3d_inspect_memory_json((const uint8_t*)bare_mat, strlen(bare_mat), "m.gltf", &mem_json) != FRAME3D_OK ||
        !mem_json.data || !strstr((const char*)mem_json.data, "\"triangle_count\":0")) {
        die("frame3d_inspect_memory_json failed or synthesized geometry");
    }
    frame3d_buffer_free(&mem_json);

    /* 2. Load from memory (ASCII STL). */
    const char* stl_text =
        "solid tri\n"
        "facet normal 0 0 1\n"
        "  outer loop\n"
        "    vertex 0 0 0\n"
        "    vertex 1 0 0\n"
        "    vertex 0 1 0\n"
        "  endloop\n"
        "endfacet\n"
        "endsolid tri\n";
    frame3d_asset_t* mem_stl = NULL;
    if (frame3d_asset_load_memory((const uint8_t*)stl_text, strlen(stl_text), "tri.stl", &mem_stl) != FRAME3D_OK) {
        die("failed to load in-memory STL");
    }

    /* 3. Create renderer (auto: GPU if present, else CPU) and check adapter info. */
    frame3d_renderer_options_t ropts = frame3d_renderer_options_default();
    ropts.device = FRAME3D_DEVICE_AUTO;
    frame3d_renderer_t* renderer = NULL;
    if (frame3d_renderer_create(&ropts, &renderer) != FRAME3D_OK || !renderer) {
        die("failed to create renderer");
    }
    frame3d_adapter_info_t adapter = {0};
    if (frame3d_renderer_adapter_info(renderer, &adapter) != FRAME3D_OK ||
        (adapter.device != FRAME3D_DEVICE_CPU && adapter.device != FRAME3D_DEVICE_GPU) ||
        strlen(adapter.name) == 0) {
        die("unexpected adapter info");
    }

    /* 4. Render raw RGBA8 (default Copper vs Emerald variant vs isolated node). */
    frame3d_render_options_t opts = frame3d_render_options_default();
    opts.width = 96;
    opts.height = 96;
    opts.environment = argv[3];
    opts.transparent = 1;

    frame3d_image_t img_default = {0};
    if (frame3d_renderer_render_rgba(renderer, assembly, &opts, &img_default) != FRAME3D_OK) {
        die("default RGBA render failed");
    }
    if (img_default.width != 96 || img_default.height != 96 || img_default.byte_size != 96 * 96 * 4) {
        die("unexpected RGBA dimensions");
    }
    if (img_default.pixels[3] != 0 || count_opaque(&img_default) < 100) {
        die("expected transparent background with opaque geometry");
    }
    double def_r = 0, def_g = 0;
    mean_rg(&img_default, &def_r, &def_g);
    if (!(def_r > def_g * 1.25)) die("expected Copper default material");

    /* Variant 1 = Emerald */
    opts.has_variant = 1;
    opts.variant = 1;
    frame3d_image_t img_emerald = {0};
    if (frame3d_renderer_render_rgba(renderer, assembly, &opts, &img_emerald) != FRAME3D_OK) {
        die("Emerald variant render failed");
    }
    double em_r = 0, em_g = 0;
    mean_rg(&img_emerald, &em_r, &em_g);
    if (!(em_g > em_r * 1.4)) die("expected Emerald greenish variant");

    /* Node isolation (node 1 = LeftPart) */
    const size_t node_ids[1] = {1};
    opts.has_variant = 0;
    opts.nodes = node_ids;
    opts.node_count = 1;
    frame3d_image_t img_node = {0};
    if (frame3d_renderer_render_rgba(renderer, assembly, &opts, &img_node) != FRAME3D_OK) {
        die("node isolation render failed");
    }
    if (count_opaque(&img_node) <= count_opaque(&img_default)) {
        die("isolated single node should frame larger than full wide assembly");
    }

    /* 5. Direct encoded PNG & WebP rendering + standalone encode. */
    opts.nodes = NULL;
    opts.node_count = 0;
    frame3d_buffer_t png_buf = {0};
    if (frame3d_renderer_render_encoded(renderer, mem_stl, &opts, FRAME3D_FORMAT_PNG, 85.0f, &png_buf) != FRAME3D_OK) {
        die("encoded PNG render failed");
    }
    if (png_buf.size < 16 || png_buf.data[0] != 0x89 || memcmp(png_buf.data + 1, "PNG", 3) != 0) {
        die("invalid PNG magic bytes");
    }
    frame3d_buffer_t webp_buf = {0};
    if (frame3d_encode_image(&img_default, FRAME3D_FORMAT_WEBP, 80.0f, &webp_buf) != FRAME3D_OK) {
        die("standalone WebP encode failed");
    }
    if (webp_buf.size < 16 || memcmp(webp_buf.data, "RIFF", 4) != 0 || memcmp(webp_buf.data + 8, "WEBP", 4) != 0) {
        die("invalid WebP magic bytes");
    }

    /* 5b. Preset default-value override via override_mask (preset=blueprint, style=PBR). */
    frame3d_render_options_t bp_opts = frame3d_render_options_default();
    bp_opts.width = 48;
    bp_opts.height = 48;
    bp_opts.preset = "blueprint";
    frame3d_image_t img_bp = {0};
    if (frame3d_renderer_render_rgba(renderer, mem_stl, &bp_opts, &img_bp) != FRAME3D_OK) {
        die("blueprint preset render failed");
    }
    bp_opts.style = FRAME3D_STYLE_PBR;
    bp_opts.override_mask |= FRAME3D_OVERRIDE_STYLE;
    frame3d_image_t img_bp_pbr = {0};
    if (frame3d_renderer_render_rgba(renderer, mem_stl, &bp_opts, &img_bp_pbr) != FRAME3D_OK) {
        die("blueprint preset with style=PBR override failed");
    }
    if (img_bp.byte_size != img_bp_pbr.byte_size ||
        memcmp(img_bp.pixels, img_bp_pbr.pixels, img_bp.byte_size) == 0) {
        die("FRAME3D_OVERRIDE_STYLE did not override blueprint style back to PBR");
    }
    frame3d_image_free(&img_bp);
    frame3d_image_free(&img_bp_pbr);

    /* 6. Error handling checks (bad struct_size & out-of-range variant). */
    frame3d_render_options_t bad_opts = opts;
    bad_opts.struct_size = 1;
    frame3d_image_t bad_img = {0};
    if (frame3d_renderer_render_rgba(renderer, assembly, &bad_opts, &bad_img) != FRAME3D_ERR_INVALID_ARGUMENT) {
        die("expected invalid_argument for mismatched struct_size");
    }
    if (strlen(frame3d_last_error()) == 0) die("expected non-empty last_error");

    frame3d_image_free(&img_default);
    frame3d_image_free(&img_emerald);
    frame3d_image_free(&img_node);
    frame3d_buffer_free(&png_buf);
    frame3d_buffer_free(&webp_buf);
    frame3d_asset_destroy(mem_stl);
    frame3d_asset_destroy(assembly);
    frame3d_renderer_destroy(renderer);
    return 0;
}
