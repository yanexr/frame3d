#include <frame3d/frame3d.hpp>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace f = frame3d;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<typename Fn>
void expect_invalid(Fn&& fn, const char* message) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

std::size_t opaque_pixels(const f::Image& image) {
    std::size_t count = 0;
    for (std::size_t i = 3; i < image.pixels.size(); i += 4) {
        if (image.pixels[i] == 255) ++count;
    }
    return count;
}

std::pair<double, double> mean_rg_opaque(const f::Image& image) {
    double r = 0, g = 0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        if (image.pixels[i + 3] < 200) continue;
        r += image.pixels[i];
        g += image.pixels[i + 1];
        ++count;
    }
    return count ? std::pair{r / count, g / count} : std::pair{0.0, 0.0};
}

int main(int argc, char** argv) try {
    if (argc != 4) throw std::invalid_argument("expected model, assembly, and environment paths");
    const auto model = f::Asset::load(argv[1]);
    check(model.info().format == "glb", "unexpected asset format");
    check(model.info().scenes.size() == 2 && model.info().clips.size() == 2, "missing scene or clip metadata");
    check(model.info().clips[1].name == "Grow" && model.info().clips[1].duration_seconds == 1, "incorrect clip metadata");
    check(model.info().nodes.size() == 2 && model.info().nodes[0].has_mesh && model.info().nodes[0].mesh == 0 && !model.info().nodes[0].parent, "incorrect node metadata");
    check(model.info().bounds.has_value() && model.info().bounds->size[0] > 0.5, "missing CPU asset bounds");
    check(model.info().stats.vertex_count > 0 && model.info().stats.triangle_count > 0, "missing geometry stats");
    check(model.info().textures.empty() && !model.info().stats.has_textures, "unexpected texture metadata on untextured glb");

    // Verify in-memory loading matches on-disk loading.
    std::ifstream raw_stream(argv[1], std::ios::binary);
    const std::vector<std::uint8_t> raw_bytes((std::istreambuf_iterator<char>(raw_stream)), {});
    const auto from_memory = f::Asset::load_memory(raw_bytes, "wedge.glb");
    check(from_memory.info().clips.size() == model.info().clips.size(), "in-memory load metadata mismatch");

    f::Renderer renderer({f::Device::automatic});
    check(!renderer.adapter().name.empty(), "missing Vulkan adapter name");
    f::RenderRequest request;
    check(request.lighting.background[3] == 0 && request.floor.mode == f::FloorMode::none &&
          request.lighting.indirect_light == "procedural:neutral" &&
          request.post.tone_mapper == f::ToneMapper::pbr_neutral, "expected neutral cutout defaults");
    request.lighting.indirect_light = argv[3];
    request.lighting.background = {};
    request.size = {128, 96};
    request.shots[0].camera = f::Camera{
        .position = {2, 1, 4}, .target = {0, 0, 0}, .projection = f::Projection::orthographic,
        .orthographic_height = 2.8,
    };
    const auto rest = renderer.render(model, request);
    check(rest.pixels.size() == 128 * 96 * 4 && rest.pixels[3] == 0, "invalid rectangular transparency output");
    check(opaque_pixels(rest) > 0, "the frame has no rendered geometry");
    check(renderer.render(from_memory, request).pixels == rest.pixels, "in-memory render differed from file render");

    request.clip = 1;
    request.shots[0].time_seconds = 0.73;
    const auto grow = renderer.render(model, request);
    check(grow.pixels != rest.pixels, "the second animation did not change the pose");
    request.clip = 0;
    request.shots[0].time_seconds = 0.8;
    const auto slide = renderer.render(model, request);
    check(slide.pixels != grow.pixels, "selecting a different clip returned the same pose");
    request.clip = 1;
    request.shots[0].time_seconds = 0.73;
    check(renderer.render(model, request).pixels == grow.pixels, "switching clips leaked the previous pose");

    request.shots.push_back(request.shots.front());
    request.shots.back().time_seconds = 0.25;
    std::size_t count = 0;
    renderer.render(model, request, [&](std::size_t index, f::Image&& frame) {
        check(index == count++, "frames arrived out of order");
        check((frame.pixels == grow.pixels) == (index == 0), "unexpected batch pose");
    });
    check(count == 2, "expected two frames");
    request.clip.reset();
    request.shots.resize(1);
    request.shots[0].time_seconds = 0;
    check(renderer.render(model, request).pixels == rest.pixels, "animation leaked into the rest pose");

    // Multi-part assembly tests: hierarchy, variants, node isolation, perspective orbit, object rotation, explode, direct lights.
    const auto assembly = f::Asset::load(argv[2]);
    check(assembly.info().nodes.size() == 3, "assembly should have 3 nodes");
    check(!assembly.info().nodes[0].has_mesh && !assembly.info().nodes[0].parent, "root node metadata mismatch");
    check(assembly.info().nodes[1].has_mesh && assembly.info().nodes[1].parent == 0, "child node parent mismatch");
    check(assembly.info().variants.size() == 2 && assembly.info().variants[1].name == "Emerald", "missing material variants");
    check(std::find(assembly.info().extensions_used.begin(), assembly.info().extensions_used.end(),
                    "KHR_materials_variants") != assembly.info().extensions_used.end(), "missing extension metadata");

    f::RenderRequest asm_req;
    asm_req.lighting.indirect_light = argv[3];
    asm_req.lighting.background = {};
    asm_req.size = {128, 128};
    const auto asm_default = renderer.render(assembly, asm_req);
    check(opaque_pixels(asm_default) > 200, "assembly default render is blank");
    const auto [def_r, def_g] = mean_rg_opaque(asm_default);
    check(def_r > def_g * 1.3, "default Copper material should be reddish");

    // Material variant selection + clean restore to default.
    asm_req.variant = 1;
    const auto asm_emerald = renderer.render(assembly, asm_req);
    const auto [em_r, em_g] = mean_rg_opaque(asm_emerald);
    check(em_g > em_r * 1.5, "Emerald variant should be greenish");
    asm_req.variant.reset();
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "variant leaked after reset");

    // Node subtree isolation with automatic selection-scoped framing + clean restore.
    asm_req.nodes = {1};
    const auto asm_left = renderer.render(assembly, asm_req);
    check(asm_left.pixels != asm_default.pixels, "node isolation did not change image");
    check(opaque_pixels(asm_left) > opaque_pixels(asm_default), "isolated single part should auto-frame larger than whole wide assembly");
    asm_req.nodes.clear();
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "node isolation leaked after clear");

    // Perspective orbit & padding control.
    asm_req.shots[0].orbit.projection = f::Projection::perspective;
    asm_req.shots[0].orbit.vertical_fov_degrees = 35;
    const auto asm_persp = renderer.render(assembly, asm_req);
    check(opaque_pixels(asm_persp) > 200 && asm_persp.pixels != asm_default.pixels, "perspective orbit did not differ from ortho");
    asm_req.shots[0].orbit.padding = 1.6;
    const auto asm_padded = renderer.render(assembly, asm_req);
    check(opaque_pixels(asm_padded) < opaque_pixels(asm_persp), "increasing padding should shrink subject in frame");
    asm_req.shots[0].orbit = f::Orbit{};

    // Object rotation + clean restore.
    asm_req.shots[0].object_rotation_degrees = {0, 75, 0};
    const auto asm_rot = renderer.render(assembly, asm_req);
    check(asm_rot.pixels != asm_default.pixels, "object rotation did not change image");
    asm_req.shots[0].object_rotation_degrees = {0, 0, 0};
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "object rotation leaked after reset");

    // Exploded view + clean restore.
    asm_req.shots[0].explode = 0.55;
    const auto asm_exploded = renderer.render(assembly, asm_req);
    check(opaque_pixels(asm_exploded) > 100 && asm_exploded.pixels != asm_default.pixels, "explode did not separate parts");
    asm_req.shots[0].explode = 0;
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "explode leaked after reset");

    // Custom directional light with shadows + IBL rotation + clean restore.
    asm_req.lighting.indirect_rotation_degrees = 120;
    asm_req.lighting.lights = {
        f::DirectionalLight{.direction = {0.6, -1.0, -0.4}, .color = {1.0f, 0.9f, 0.8f}, .intensity = 90'000, .cast_shadows = true},
    };
    asm_req.lighting.shadow_map_size = 256;
    const auto asm_lit = renderer.render(assembly, asm_req);
    check(asm_lit.pixels != asm_default.pixels, "custom direct lighting + IBL rotation did not change image");
    asm_req.lighting.indirect_rotation_degrees = 0;
    asm_req.lighting.lights.clear();
    asm_req.lighting.shadow_map_size = 512;
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "lighting rig leaked after reset");

    // Validation checks for out-of-range / invalid parameters.
    expect_invalid([&] { auto r = asm_req; r.variant = 99; renderer.render(assembly, r); }, "invalid variant accepted");
    expect_invalid([&] { auto r = asm_req; r.nodes = {99}; renderer.render(assembly, r); }, "invalid node accepted");
    expect_invalid([&] { auto r = asm_req; r.shots[0].explode = -0.1; renderer.render(assembly, r); }, "negative explode accepted");
    expect_invalid([&] { auto r = asm_req; r.lighting.shadow_map_size = 300; renderer.render(assembly, r); }, "non-pot shadow size accepted");
    expect_invalid([&] { auto r = asm_req; r.lighting.lights = {{.direction = {0, 0, 0}}}; renderer.render(assembly, r); }, "zero light dir accepted");

    // In-memory STL and OBJ loading via built-in importers.
    const std::string stl_text =
        "solid mem\n"
        "facet normal 0 0 1\n"
        "  outer loop\n"
        "    vertex 0 0 0\n"
        "    vertex 1 0 0\n"
        "    vertex 0 1 0\n"
        "  endloop\n"
        "endfacet\n"
        "endsolid mem\n";
    const auto stl_asset = f::Asset::load_memory(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(stl_text.data()), stl_text.size()),
        "mem.stl");
    check(stl_asset.info().nodes.size() == 1 && stl_asset.info().nodes[0].has_mesh, "in-memory STL node metadata mismatch");
    check(opaque_pixels(renderer.render(stl_asset, asm_req)) > 100, "in-memory STL render is blank");

    const std::string obj_text =
        "o MemTri\n"
        "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
        "f 1 2 3\n";
    const auto obj_asset = f::Asset::load_memory(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(obj_text.data()), obj_text.size()),
        "mem.obj");
    check(!obj_asset.info().nodes.empty() && obj_asset.info().nodes[0].name == "MemTri", "in-memory OBJ node metadata mismatch");
    check(opaque_pixels(renderer.render(obj_asset, asm_req)) > 100, "in-memory OBJ render is blank");

    const std::string ply_text =
        "ply\nformat ascii 1.0\n"
        "element vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
        "0 0 0\n1 0 0\n0 1 0\n3 0 1 2\n";
    const auto ply_asset = f::Asset::load_memory(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(ply_text.data()), ply_text.size()),
        "");
    check(ply_asset.info().format == "ply" && ply_asset.info().stats.triangle_count == 1, "in-memory PLY metadata mismatch");
    check(opaque_pixels(renderer.render(ply_asset, asm_req)) > 100, "in-memory PLY render is blank");

    // Phase 3 core API tests: styles, floor, backdrop, post-FX, and clean restore to PBR.
    for (const auto st : {f::Style::clay, f::Style::wireframe, f::Style::clay_wire,
                          f::Style::normals, f::Style::toon, f::Style::uv_checker}) {
        auto r = asm_req;
        r.style.style = st;
        const auto styled = renderer.render(assembly, r);
        std::size_t visible = 0;
        for (std::size_t i = 3; i < styled.pixels.size(); i += 4) if (styled.pixels[i] > 0) ++visible;
        check(visible > 10, "styled render was blank");
        check(styled.pixels != asm_default.pixels, "style override did not change render");
    }
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "style leaked after restoring PBR");

    // Floor + radial backdrop + procedural studio IBL + SSAO/AgX post-processing.
    {
        auto r = asm_req;
        r.lighting.indirect_light = "procedural:gallery";
        r.lighting.background = {0.02f, 0.02f, 0.025f, 1.0f};
        r.lighting.lights = {
            f::DirectionalLight{.direction = {-0.55, -0.75, -0.45}, .color = {1.0f, 0.96f, 0.92f}, .intensity = 55'000, .cast_shadows = true},
        };
        r.floor.mode = f::FloorMode::satin;
        r.backdrop.mode = f::BackdropMode::radial;
        r.post.tone_mapper = f::ToneMapper::agx;
        r.post.ssao = true;
        r.post.bloom = true;
        r.post.vignette = true;
        const auto gallery = renderer.render(assembly, r);
        check(gallery.pixels != asm_default.pixels, "gallery stage render did not change image");
    }
    // Verify restoring default request produces exact rest output.
    check(renderer.render(assembly, asm_req).pixels == asm_default.pixels, "stage/post settings leaked after reset");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
