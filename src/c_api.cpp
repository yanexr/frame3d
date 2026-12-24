#include <frame3d/frame3d.hpp>
#include <frame3d/frame3d_c.h>

#include "detail.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <system_error>

#ifndef FRAME3D_VERSION
#define FRAME3D_VERSION "2.0.0"
#endif

struct frame3d_asset {
    frame3d::Asset value;
    explicit frame3d_asset(frame3d::Asset a) : value(std::move(a)) {}
};

struct frame3d_renderer {
    frame3d::Renderer value;
    explicit frame3d_renderer(const frame3d::RendererOptions& opts) : value(opts) {}
};

namespace {

thread_local std::string g_last_error;

void clear_error() noexcept {
    g_last_error.clear();
}

frame3d_status_t set_error(frame3d_status_t code, std::string message) noexcept {
    try {
        g_last_error = std::move(message);
    } catch (...) {
        // Ignore allocation failure when storing error text.
    }
    return code;
}

template <typename Fn>
frame3d_status_t guard(Fn&& fn) noexcept {
    clear_error();
    try {
        return fn();
    } catch (const std::invalid_argument& e) {
        return set_error(FRAME3D_ERR_INVALID_ARGUMENT, e.what());
    } catch (const std::system_error& e) {
        return set_error(FRAME3D_ERR_IO, e.what());
    } catch (const std::bad_alloc&) {
        return set_error(FRAME3D_ERR_OUT_OF_MEMORY, "out of memory");
    } catch (const std::exception& e) {
        return set_error(FRAME3D_ERR_RUNTIME, e.what());
    } catch (...) {
        return set_error(FRAME3D_ERR_RUNTIME, "unknown internal error");
    }
}

frame3d::Device to_device(frame3d_device_t d) {
    switch (d) {
        case FRAME3D_DEVICE_AUTO: return frame3d::Device::automatic;
        case FRAME3D_DEVICE_GPU: return frame3d::Device::hardware;
        case FRAME3D_DEVICE_CPU: return frame3d::Device::software;
    }
    throw std::invalid_argument("invalid frame3d_device_t value");
}

frame3d_device_t from_device(frame3d::Device d) noexcept {
    switch (d) {
        case frame3d::Device::hardware: return FRAME3D_DEVICE_GPU;
        case frame3d::Device::software: return FRAME3D_DEVICE_CPU;
        case frame3d::Device::automatic:
        default: return FRAME3D_DEVICE_AUTO;
    }
}

frame3d::ImageFormat to_format(frame3d_image_format_t f) {
    switch (f) {
        case FRAME3D_FORMAT_PNG: return frame3d::ImageFormat::png;
        case FRAME3D_FORMAT_WEBP: return frame3d::ImageFormat::webp;
        case FRAME3D_FORMAT_JPEG: return frame3d::ImageFormat::jpeg;
        case FRAME3D_FORMAT_GIF: return frame3d::ImageFormat::gif;
    }
    throw std::invalid_argument("invalid frame3d_image_format_t value");
}

frame3d::Projection to_projection(frame3d_projection_t p) {
    switch (p) {
        case FRAME3D_PROJECTION_ORTHOGRAPHIC: return frame3d::Projection::orthographic;
        case FRAME3D_PROJECTION_PERSPECTIVE: return frame3d::Projection::perspective;
    }
    throw std::invalid_argument("invalid frame3d_projection_t value");
}

frame3d::Style to_style(frame3d_style_t s) {
    switch (s) {
        case FRAME3D_STYLE_PBR: return frame3d::Style::pbr;
        case FRAME3D_STYLE_CLAY: return frame3d::Style::clay;
        case FRAME3D_STYLE_WIREFRAME: return frame3d::Style::wireframe;
        case FRAME3D_STYLE_CLAY_WIRE: return frame3d::Style::clay_wire;
        case FRAME3D_STYLE_NORMALS: return frame3d::Style::normals;
        case FRAME3D_STYLE_TOON: return frame3d::Style::toon;
        case FRAME3D_STYLE_UV_CHECKER: return frame3d::Style::uv_checker;
        case FRAME3D_STYLE_PARTS: return frame3d::Style::parts;
        case FRAME3D_STYLE_PART_ID: return frame3d::Style::part_id;
        case FRAME3D_STYLE_XRAY: return frame3d::Style::xray;
        case FRAME3D_STYLE_ZEBRA: return frame3d::Style::zebra;
        case FRAME3D_STYLE_MATCAP: return frame3d::Style::matcap;
        case FRAME3D_STYLE_DEPTH_COLOR: return frame3d::Style::depth_color;
        case FRAME3D_STYLE_SILHOUETTE: return frame3d::Style::silhouette;
        case FRAME3D_STYLE_DEPTH: return frame3d::Style::depth;
        case FRAME3D_STYLE_LINEWORK: return frame3d::Style::linework;
        case FRAME3D_STYLE_BLUEPRINT: return frame3d::Style::blueprint;
    }
    throw std::invalid_argument("invalid frame3d_style_t value");
}

frame3d::FloorMode to_floor_mode(frame3d_floor_mode_t m) {
    switch (m) {
        case FRAME3D_FLOOR_NONE: return frame3d::FloorMode::none;
        case FRAME3D_FLOOR_SHADOW_CATCHER: return frame3d::FloorMode::shadow_catcher;
        case FRAME3D_FLOOR_MATTE: return frame3d::FloorMode::matte;
        case FRAME3D_FLOOR_SATIN: return frame3d::FloorMode::satin;
        case FRAME3D_FLOOR_GLOSSY: return frame3d::FloorMode::glossy;
    }
    throw std::invalid_argument("invalid frame3d_floor_mode_t value");
}

frame3d::BackdropMode to_backdrop_mode(frame3d_backdrop_mode_t m) {
    switch (m) {
        case FRAME3D_BACKDROP_SOLID: return frame3d::BackdropMode::solid;
        case FRAME3D_BACKDROP_RADIAL: return frame3d::BackdropMode::radial;
        case FRAME3D_BACKDROP_VERTICAL: return frame3d::BackdropMode::vertical;
        case FRAME3D_BACKDROP_SMOKE: return frame3d::BackdropMode::smoke;
        case FRAME3D_BACKDROP_SLIT: return frame3d::BackdropMode::slit;
        case FRAME3D_BACKDROP_ENVIRONMENT: return frame3d::BackdropMode::environment;
    }
    throw std::invalid_argument("invalid frame3d_backdrop_mode_t value");
}

frame3d::ToneMapper to_tone_mapper(frame3d_tone_mapper_t t) {
    switch (t) {
        case FRAME3D_TONE_MAPPER_ACES: return frame3d::ToneMapper::aces;
        case FRAME3D_TONE_MAPPER_AGX: return frame3d::ToneMapper::agx;
        case FRAME3D_TONE_MAPPER_PBR_NEUTRAL: return frame3d::ToneMapper::pbr_neutral;
        case FRAME3D_TONE_MAPPER_LINEAR: return frame3d::ToneMapper::linear;
    }
    throw std::invalid_argument("invalid frame3d_tone_mapper_t value");
}

frame3d::ExplodeMode to_explode_mode(frame3d_explode_mode_t m) {
    switch (m) {
        case FRAME3D_EXPLODE_RADIAL: return frame3d::ExplodeMode::radial;
        case FRAME3D_EXPLODE_AXIAL: return frame3d::ExplodeMode::axial;
        case FRAME3D_EXPLODE_VERTICAL: return frame3d::ExplodeMode::vertical;
        case FRAME3D_EXPLODE_HORIZONTAL: return frame3d::ExplodeMode::horizontal;
    }
    throw std::invalid_argument("invalid frame3d_explode_mode_t value");
}

frame3d::RenderRequest build_request(const frame3d_render_options_t* opts) {
    const frame3d_render_options_t defaults = frame3d_render_options_default();
    const frame3d_render_options_t& o = opts ? *opts : defaults;
    if (opts && opts->struct_size != sizeof(frame3d_render_options_t)) {
        throw std::invalid_argument("frame3d_render_options_t.struct_size mismatch; initialize with frame3d_render_options_default()");
    }
    const bool has_preset = o.preset && o.preset[0] != '\0';
    const bool has_lighting = o.lighting && o.lighting[0] != '\0';
    const bool has_view = o.view && o.view[0] != '\0';
    const bool using_preset = has_preset || has_lighting;

    auto same3f = [](const float a[3], const float b[3]) {
        return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
    };
    auto same4f = [](const float a[4], const float b[4]) {
        return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
    };

    frame3d::RenderRequest req;
    frame3d::Orbit base_orbit;
    double base_explode = 0.0;
    frame3d::ExplodeMode base_explode_mode = frame3d::ExplodeMode::radial;

    if (has_preset) {
        const auto data = frame3d::data_directory();
        const auto sp = frame3d::scene_preset(data, o.preset);
        req.lighting = sp.lighting;
        req.style = sp.style;
        req.floor = sp.floor;
        req.backdrop = sp.backdrop;
        req.post = sp.post;
        base_orbit = sp.orbit;
        base_explode = sp.explode;
        base_explode_mode = sp.explode_mode;
    }
    if (has_lighting) {
        const auto bg = req.lighting.background;
        req.lighting = frame3d::lighting_preset(frame3d::data_directory(), o.lighting);
        if (has_preset) req.lighting.background = bg;
    }
    if (has_view) {
        base_orbit = frame3d::resolve_view(o.view, base_orbit);
    }

    req.size = {o.width, o.height};
    req.lock_camera_pivot = o.lock_camera_pivot != 0;

    if (o.has_scene) req.scene = o.scene;
    if (o.has_clip) req.clip = o.clip;
    if (o.has_variant) req.variant = o.variant;
    if (o.node_count > 0) {
        if (!o.nodes) throw std::invalid_argument("nodes pointer is null while node_count > 0");
        req.nodes.assign(o.nodes, o.nodes + o.node_count);
    }

    auto has_ov = [&](uint64_t flag) { return (o.override_mask & flag) != 0; };

    frame3d::Shot shot;
    shot.time_seconds = o.time_seconds;
    shot.object_rotation_degrees = {o.object_rotation_degrees[0], o.object_rotation_degrees[1], o.object_rotation_degrees[2]};
    shot.explode = (has_preset && !has_ov(FRAME3D_OVERRIDE_EXPLODE) && o.explode == defaults.explode) ? base_explode : o.explode;
    shot.explode_mode = (has_preset && !has_ov(FRAME3D_OVERRIDE_EXPLODE_MODE) && o.explode_mode == defaults.explode_mode)
        ? base_explode_mode : to_explode_mode(o.explode_mode);
    if (o.use_camera) {
        frame3d::Camera cam;
        cam.position = {o.camera.position[0], o.camera.position[1], o.camera.position[2]};
        cam.target = {o.camera.target[0], o.camera.target[1], o.camera.target[2]};
        cam.up = {o.camera.up[0], o.camera.up[1], o.camera.up[2]};
        cam.projection = to_projection(o.camera.projection);
        cam.vertical_fov_degrees = o.camera.vertical_fov_degrees;
        cam.orthographic_height = o.camera.orthographic_height;
        cam.near_plane = o.camera.near_plane;
        cam.far_plane = o.camera.far_plane;
        shot.camera = cam;
    } else {
        shot.orbit = base_orbit;
        if (!(has_preset || has_view) || has_ov(FRAME3D_OVERRIDE_AZIMUTH) || o.azimuth_degrees != defaults.azimuth_degrees) shot.orbit.azimuth_degrees = o.azimuth_degrees;
        if (!(has_preset || has_view) || has_ov(FRAME3D_OVERRIDE_ELEVATION) || o.elevation_degrees != defaults.elevation_degrees) shot.orbit.elevation_degrees = o.elevation_degrees;
        if (!has_preset || has_ov(FRAME3D_OVERRIDE_ZOOM) || o.zoom != defaults.zoom) shot.orbit.zoom = (has_preset ? base_orbit.zoom * o.zoom : o.zoom);
        if (!has_preset || has_ov(FRAME3D_OVERRIDE_PADDING) || o.padding != defaults.padding) shot.orbit.padding = o.padding;
        if (!(has_preset || has_view) || has_ov(FRAME3D_OVERRIDE_PROJECTION) || o.projection != defaults.projection) shot.orbit.projection = to_projection(o.projection);
        if (!(has_preset || has_view) || has_ov(FRAME3D_OVERRIDE_FOV) || o.vertical_fov_degrees != defaults.vertical_fov_degrees) shot.orbit.vertical_fov_degrees = o.vertical_fov_degrees;
    }
    req.shots = {shot};

    if (!has_preset || has_ov(FRAME3D_OVERRIDE_STYLE) || o.style != defaults.style) req.style.style = to_style(o.style);
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_STYLE_BASE_COLOR) || !same3f(o.style_base_color, defaults.style_base_color)) {
        req.style.base_color = {o.style_base_color[0], o.style_base_color[1], o.style_base_color[2]};
    }
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_STYLE_ROUGHNESS) || o.style_roughness != defaults.style_roughness) req.style.roughness = o.style_roughness;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_STYLE_METALLIC) || o.style_metallic != defaults.style_metallic) req.style.metallic = o.style_metallic;
    if (o.has_style_wire_color) {
        req.style.wire_color = frame3d::Color{
            o.style_wire_color[0], o.style_wire_color[1], o.style_wire_color[2], o.style_wire_color[3]};
    }
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_STYLE_RIM_COLOR) || !same3f(o.style_rim_color, defaults.style_rim_color)) {
        req.style.rim_color = {o.style_rim_color[0], o.style_rim_color[1], o.style_rim_color[2]};
    }

    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_MODE) || o.floor_mode != defaults.floor_mode) req.floor.mode = to_floor_mode(o.floor_mode);
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_COLOR) || !same3f(o.floor_color, defaults.floor_color)) {
        req.floor.color = {o.floor_color[0], o.floor_color[1], o.floor_color[2]};
    }
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_ROUGHNESS) || o.floor_roughness != defaults.floor_roughness) req.floor.roughness = o.floor_roughness;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_CLEAR_COAT) || o.floor_clear_coat != defaults.floor_clear_coat) req.floor.clear_coat = o.floor_clear_coat;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_REFLECTION) || o.floor_reflection != defaults.floor_reflection) req.floor.reflection = o.floor_reflection;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_SHADOW_OPACITY) || o.floor_shadow_opacity != defaults.floor_shadow_opacity) req.floor.shadow_opacity = o.floor_shadow_opacity;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_SCALE) || o.floor_scale != defaults.floor_scale) req.floor.scale = o.floor_scale;
    if (o.floor_texture && o.floor_texture[0] != '\0') req.floor.texture = frame3d::detail::path_from_utf8(o.floor_texture);
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_TEXTURE_REPEAT) || o.floor_texture_repeat != defaults.floor_texture_repeat) req.floor.texture_repeat = o.floor_texture_repeat;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_STRIP_COLOR) || !same3f(o.floor_strip_color, defaults.floor_strip_color)) {
        req.floor.strip_color = {o.floor_strip_color[0], o.floor_strip_color[1], o.floor_strip_color[2]};
    }
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_FLOOR_STRIP_RECT) || !same4f(o.floor_strip_rect, defaults.floor_strip_rect)) {
        req.floor.strip_rect = {o.floor_strip_rect[0], o.floor_strip_rect[1], o.floor_strip_rect[2], o.floor_strip_rect[3]};
    }

    if (!has_preset || has_ov(FRAME3D_OVERRIDE_BACKDROP_MODE) || o.backdrop_mode != defaults.backdrop_mode) req.backdrop.mode = to_backdrop_mode(o.backdrop_mode);
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_BACKDROP_TOP) || !same4f(o.backdrop_top_or_center, defaults.backdrop_top_or_center)) {
        req.backdrop.top_or_center = {
            o.backdrop_top_or_center[0], o.backdrop_top_or_center[1],
            o.backdrop_top_or_center[2], o.backdrop_top_or_center[3]};
    }
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_BACKDROP_BOTTOM) || !same4f(o.backdrop_bottom_or_edge, defaults.backdrop_bottom_or_edge)) {
        req.backdrop.bottom_or_edge = {
            o.backdrop_bottom_or_edge[0], o.backdrop_bottom_or_edge[1],
            o.backdrop_bottom_or_edge[2], o.backdrop_bottom_or_edge[3]};
    }
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_BACKDROP_FALLOFF) || o.backdrop_falloff != defaults.backdrop_falloff) req.backdrop.falloff = o.backdrop_falloff;

    const bool env_overridden = !using_preset || has_ov(FRAME3D_OVERRIDE_ENVIRONMENT) ||
        (!o.environment || std::strcmp(o.environment, defaults.environment) != 0);
    if (env_overridden) {
        req.lighting.indirect_light = o.environment ? frame3d::detail::path_from_utf8(o.environment) : std::filesystem::path{};
    }
    if (!using_preset || has_ov(FRAME3D_OVERRIDE_INDIRECT_INTENSITY) || o.indirect_intensity != defaults.indirect_intensity) req.lighting.indirect_intensity = o.indirect_intensity;
    if (!using_preset || has_ov(FRAME3D_OVERRIDE_INDIRECT_ROTATION) || o.indirect_rotation_degrees != defaults.indirect_rotation_degrees) req.lighting.indirect_rotation_degrees = o.indirect_rotation_degrees;
    if (!using_preset || has_ov(FRAME3D_OVERRIDE_BACKGROUND) || !same4f(o.background, defaults.background)) {
        req.lighting.background = {o.background[0], o.background[1], o.background[2], o.background[3]};
    }
    if (o.transparent) {
        req.backdrop.mode = frame3d::BackdropMode::solid;
        req.lighting.background = {0.0f, 0.0f, 0.0f, 0.0f};
        if (!has_ov(FRAME3D_OVERRIDE_FLOOR_MODE) && o.floor_mode == defaults.floor_mode &&
            (req.floor.mode == frame3d::FloorMode::matte ||
             req.floor.mode == frame3d::FloorMode::satin ||
             req.floor.mode == frame3d::FloorMode::glossy)) {
            req.floor.mode = frame3d::FloorMode::shadow_catcher;
        }
    }
    if (!using_preset || has_ov(FRAME3D_OVERRIDE_SHADOW_MAP_SIZE) || o.shadow_map_size != defaults.shadow_map_size) req.lighting.shadow_map_size = o.shadow_map_size;
    if (!using_preset || has_ov(FRAME3D_OVERRIDE_SHADOW_SOFTNESS) || o.shadow_softness != defaults.shadow_softness) req.lighting.shadow_softness = o.shadow_softness;

    if (o.directional_light_count > 0) {
        if (!o.directional_lights) throw std::invalid_argument("directional_lights is null while directional_light_count > 0");
        req.lighting.lights.clear();
        req.lighting.lights.reserve(o.directional_light_count);
        for (std::size_t i = 0; i < o.directional_light_count; ++i) {
            const auto& dl = o.directional_lights[i];
            req.lighting.lights.push_back({
                {dl.direction[0], dl.direction[1], dl.direction[2]},
                {dl.color[0], dl.color[1], dl.color[2]},
                dl.intensity,
                dl.cast_shadows != 0,
            });
        }
    }
    if (o.spot_light_count > 0) {
        if (!o.spot_lights) throw std::invalid_argument("spot_lights is null while spot_light_count > 0");
        req.lighting.spot_lights.clear();
        req.lighting.spot_lights.reserve(o.spot_light_count);
        for (std::size_t i = 0; i < o.spot_light_count; ++i) {
            const auto& sl = o.spot_lights[i];
            req.lighting.spot_lights.push_back({
                {sl.position[0], sl.position[1], sl.position[2]},
                {sl.target[0], sl.target[1], sl.target[2]},
                {sl.color[0], sl.color[1], sl.color[2]},
                sl.intensity,
                sl.falloff,
                sl.inner_cone_degrees,
                sl.outer_cone_degrees,
                sl.cast_shadows != 0,
            });
        }
    }

    if (!has_preset || has_ov(FRAME3D_OVERRIDE_TONE_MAPPER) || o.tone_mapper != defaults.tone_mapper) req.post.tone_mapper = to_tone_mapper(o.tone_mapper);
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_EXPOSURE) || o.exposure != defaults.exposure) req.post.exposure = o.exposure;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_CONTRAST) || o.contrast != defaults.contrast) req.post.contrast = o.contrast;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_SATURATION) || o.saturation != defaults.saturation) req.post.saturation = o.saturation;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_MSAA) || o.msaa != defaults.msaa) req.post.msaa = o.msaa;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_SSAO) || o.ssao != defaults.ssao) req.post.ssao = o.ssao != 0;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_SSAO_INTENSITY) || o.ssao_intensity != defaults.ssao_intensity) req.post.ssao_intensity = o.ssao_intensity;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_SSAO_RADIUS) || o.ssao_radius != defaults.ssao_radius) req.post.ssao_radius = o.ssao_radius;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_BLOOM) || o.bloom != defaults.bloom) req.post.bloom = o.bloom != 0;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_BLOOM_STRENGTH) || o.bloom_strength != defaults.bloom_strength) req.post.bloom_strength = o.bloom_strength;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_VIGNETTE) || o.vignette != defaults.vignette) req.post.vignette = o.vignette != 0;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_VIGNETTE_STRENGTH) || o.vignette_strength != defaults.vignette_strength) req.post.vignette_strength = o.vignette_strength;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_DOF) || o.dof != defaults.dof) req.post.dof = o.dof != 0;
    if (!has_preset || has_ov(FRAME3D_OVERRIDE_DOF_STRENGTH) || o.dof_strength != defaults.dof_strength) req.post.dof_strength = o.dof_strength;
    return req;
}

uint8_t* alloc_copy(const uint8_t* src, std::size_t size, bool nul_terminate = false) {
    const std::size_t alloc_size = size + (nul_terminate ? 1 : 0);
    auto* buf = static_cast<uint8_t*>(std::malloc(alloc_size > 0 ? alloc_size : 1));
    if (!buf) throw std::bad_alloc();
    if (size > 0 && src) std::memcpy(buf, src, size);
    if (nul_terminate) buf[size] = 0;
    return buf;
}

} // namespace

extern "C" {

const char* frame3d_version(void) {
    return FRAME3D_VERSION;
}

uint32_t frame3d_c_api_version(void) {
    return FRAME3D_C_API_VERSION;
}

const char* frame3d_last_error(void) {
    return g_last_error.c_str();
}

frame3d_renderer_options_t frame3d_renderer_options_default(void) {
    frame3d_renderer_options_t o{};
    o.struct_size = sizeof(frame3d_renderer_options_t);
    o.device = FRAME3D_DEVICE_AUTO;
    o.max_texture_size = 0;
    return o;
}

frame3d_render_options_t frame3d_render_options_default(void) {
    frame3d_render_options_t o{};
    o.struct_size = sizeof(frame3d_render_options_t);
    o.width = 256;
    o.height = 256;
    o.azimuth_degrees = 35.0;
    o.elevation_degrees = 22.0;
    o.zoom = 1.0;
    o.padding = 1.12;
    o.projection = FRAME3D_PROJECTION_ORTHOGRAPHIC;
    o.vertical_fov_degrees = 35.0;
    o.use_camera = 0;
    o.camera.up[1] = 1.0;
    o.camera.projection = FRAME3D_PROJECTION_PERSPECTIVE;
    o.camera.vertical_fov_degrees = 45.0;
    o.camera.orthographic_height = 2.0;
    o.camera.near_plane = 0.01;
    o.camera.far_plane = 100.0;
    o.explode_mode = FRAME3D_EXPLODE_RADIAL;
    o.style = FRAME3D_STYLE_PBR;
    o.style_base_color[0] = 0.68f;
    o.style_base_color[1] = 0.66f;
    o.style_base_color[2] = 0.63f;
    o.style_roughness = 0.76f;
    o.style_metallic = 0.0f;
    o.floor_mode = FRAME3D_FLOOR_NONE;
    o.floor_color[0] = 0.06f;
    o.floor_color[1] = 0.065f;
    o.floor_color[2] = 0.075f;
    o.floor_roughness = 0.32f;
    o.floor_clear_coat = 0.0f;
    o.floor_reflection = -1.0f;
    o.floor_shadow_opacity = 0.65f;
    o.floor_scale = 16.0f;
    o.floor_texture_repeat = 4.0f;
    o.backdrop_mode = FRAME3D_BACKDROP_SOLID;
    o.backdrop_top_or_center[0] = 0.08f;
    o.backdrop_top_or_center[1] = 0.085f;
    o.backdrop_top_or_center[2] = 0.10f;
    o.backdrop_top_or_center[3] = 1.0f;
    o.backdrop_bottom_or_edge[0] = 0.012f;
    o.backdrop_bottom_or_edge[1] = 0.013f;
    o.backdrop_bottom_or_edge[2] = 0.016f;
    o.backdrop_bottom_or_edge[3] = 1.0f;
    o.backdrop_falloff = 1.2f;
    o.indirect_intensity = 30000.0f;
    o.indirect_rotation_degrees = 0.0f;
    o.environment = "procedural:neutral";
    o.background[3] = 0.0f;
    o.transparent = 0;
    o.shadow_map_size = 1024;
    o.shadow_softness = 0.06f;
    o.tone_mapper = FRAME3D_TONE_MAPPER_PBR_NEUTRAL;
    o.exposure = 0.0f;
    o.contrast = 1.0f;
    o.saturation = 1.0f;
    o.msaa = 4;
    o.ssao = 0;
    o.ssao_intensity = 1.15f;
    o.ssao_radius = 0.22f;
    o.bloom = 0;
    o.bloom_strength = 0.12f;
    o.vignette = 0;
    o.vignette_strength = 0.35f;
    o.dof = 0;
    o.dof_strength = 0.35f;
    o.preset = nullptr;
    o.lighting = nullptr;
    o.view = nullptr;
    o.has_style_wire_color = 0;
    o.style_rim_color[0] = 0.95f;
    o.style_rim_color[1] = 0.96f;
    o.style_rim_color[2] = 1.0f;
    o.floor_strip_rect[0] = 0.0f;
    o.floor_strip_rect[1] = 0.0f;
    o.floor_strip_rect[2] = 0.4f;
    o.floor_strip_rect[3] = 2.0f;
    o.override_mask = 0;
    return o;
}

frame3d_status_t frame3d_asset_load_file(const char* path, frame3d_asset_t** out_asset) {
    return guard([&] {
        if (!path || !out_asset) throw std::invalid_argument("path and out_asset must not be null");
        *out_asset = nullptr;
        auto loaded = frame3d::Asset::load(frame3d::detail::path_from_utf8(path));
        *out_asset = new frame3d_asset(std::move(loaded));
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_asset_load_material(
    const char* path, const char* shape, size_t material_index, float tiles,
    const char* height_map, float displacement, frame3d_asset_t** out_asset) {
    return guard([&] {
        if (!path || !out_asset) throw std::invalid_argument("path and out_asset must not be null");
        *out_asset = nullptr;
        frame3d::MaterialPreview preview{
            frame3d::material_shape(shape ? shape : "sphere"), material_index, tiles,
            (height_map && height_map[0] != '\0') ? frame3d::detail::path_from_utf8(height_map) : std::filesystem::path{},
            displacement};
        *out_asset = new frame3d_asset(frame3d::Asset::load_material(frame3d::detail::path_from_utf8(path), preview));
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_asset_load_memory(
    const uint8_t* bytes,
    size_t byte_size,
    const char* label,
    frame3d_asset_t** out_asset) {
    return guard([&] {
        if (!bytes || byte_size == 0 || !out_asset) {
            throw std::invalid_argument("bytes, byte_size, and out_asset must be valid");
        }
        *out_asset = nullptr;
        auto loaded = frame3d::Asset::load_memory({bytes, byte_size}, label ? label : "<memory>");
        *out_asset = new frame3d_asset(std::move(loaded));
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_asset_info_json(const frame3d_asset_t* asset, frame3d_buffer_t* out_json) {
    return guard([&] {
        if (!asset || !out_json) throw std::invalid_argument("asset and out_json must not be null");
        *out_json = {};
        const std::string text = frame3d::detail::serialize_asset_info_json(asset->value.info(), -1);
        out_json->data = alloc_copy(reinterpret_cast<const uint8_t*>(text.data()), text.size(), true);
        out_json->size = text.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_asset_to_glb(const frame3d_asset_t* asset, frame3d_buffer_t* out_glb) {
    return guard([&] {
        if (!asset || !out_glb) throw std::invalid_argument("asset and out_glb must not be null");
        *out_glb = {};
        const auto glb = asset->value.to_glb();
        out_glb->data = alloc_copy(glb.data(), glb.size(), false);
        out_glb->size = glb.size();
        return FRAME3D_OK;
    });
}

static void fill_quick_info(const frame3d::AssetInfo& src, frame3d_quick_info_t* out) {
    const uint32_t expected = sizeof(frame3d_quick_info_t);
    std::memset(out, 0, sizeof(*out));
    out->struct_size = expected;
    const std::size_t n = std::min(src.format.size(), sizeof(out->format) - 1);
    std::memcpy(out->format, src.format.data(), n);
    out->format[n] = '\0';
    out->vertex_count = src.stats.vertex_count;
    out->triangle_count = src.stats.triangle_count;
    out->mesh_count = src.stats.mesh_count;
    out->material_count = src.materials.size();
    out->texture_count = src.stats.texture_count;
    out->animation_count = src.clips.size();
    if (src.bounds) {
        out->has_bounds = 1;
        out->bounds_size[0] = src.bounds->size[0];
        out->bounds_size[1] = src.bounds->size[1];
        out->bounds_size[2] = src.bounds->size[2];
    }
}

frame3d_status_t frame3d_inspect_file_json(const char* path, frame3d_buffer_t* out_json) {
    return guard([&] {
        if (!path || !out_json) throw std::invalid_argument("path and out_json must not be null");
        *out_json = {};
        const auto info = frame3d::Asset::inspect(frame3d::detail::path_from_utf8(path));
        const std::string text = frame3d::detail::serialize_asset_info_json(info, -1);
        out_json->data = alloc_copy(reinterpret_cast<const uint8_t*>(text.data()), text.size(), true);
        out_json->size = text.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_inspect_file_fast_json(const char* path, frame3d_buffer_t* out_json) {
    return guard([&] {
        if (!path || !out_json) throw std::invalid_argument("path and out_json must not be null");
        *out_json = {};
        const auto info = frame3d::Asset::inspect_fast(frame3d::detail::path_from_utf8(path));
        const std::string text = frame3d::detail::serialize_asset_info_json(info, -1);
        out_json->data = alloc_copy(reinterpret_cast<const uint8_t*>(text.data()), text.size(), true);
        out_json->size = text.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_inspect_memory_json(
    const uint8_t* bytes,
    size_t byte_size,
    const char* label,
    frame3d_buffer_t* out_json) {
    return guard([&] {
        if (!bytes || byte_size == 0 || !out_json) {
            throw std::invalid_argument("bytes, byte_size, and out_json must be valid");
        }
        *out_json = {};
        const auto info = frame3d::Asset::inspect_memory({bytes, byte_size}, label ? label : "<memory>");
        const std::string text = frame3d::detail::serialize_asset_info_json(info, -1);
        out_json->data = alloc_copy(reinterpret_cast<const uint8_t*>(text.data()), text.size(), true);
        out_json->size = text.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_inspect_file_quick(const char* path, frame3d_quick_info_t* out_info) {
    return guard([&] {
        if (!path || !out_info) throw std::invalid_argument("path and out_info must not be null");
        if (out_info->struct_size != 0 && out_info->struct_size != sizeof(frame3d_quick_info_t)) {
            throw std::invalid_argument("frame3d_quick_info_t.struct_size mismatch");
        }
        const auto info = frame3d::Asset::inspect_fast(frame3d::detail::path_from_utf8(path));
        fill_quick_info(info, out_info);
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_inspect_memory_quick(
    const uint8_t* bytes,
    size_t byte_size,
    const char* label,
    frame3d_quick_info_t* out_info) {
    return guard([&] {
        if (!bytes || byte_size == 0 || !out_info) {
            throw std::invalid_argument("bytes, byte_size, and out_info must be valid");
        }
        if (out_info->struct_size != 0 && out_info->struct_size != sizeof(frame3d_quick_info_t)) {
            throw std::invalid_argument("frame3d_quick_info_t.struct_size mismatch");
        }
        const auto info = frame3d::Asset::inspect_memory_fast({bytes, byte_size}, label ? label : "<memory>");
        fill_quick_info(info, out_info);
        return FRAME3D_OK;
    });
}

void frame3d_asset_destroy(frame3d_asset_t* asset) {
    delete asset;
}

frame3d_status_t frame3d_renderer_create(
    const frame3d_renderer_options_t* options,
    frame3d_renderer_t** out_renderer) {
    return guard([&] {
        if (!out_renderer) throw std::invalid_argument("out_renderer must not be null");
        *out_renderer = nullptr;
        frame3d::RendererOptions cpp_opts;
        if (options) {
            if (options->struct_size != sizeof(frame3d_renderer_options_t)) {
                throw std::invalid_argument("frame3d_renderer_options_t.struct_size mismatch; initialize with frame3d_renderer_options_default()");
            }
            cpp_opts.device = to_device(options->device);
            cpp_opts.max_texture_size = options->max_texture_size;
        }
        frame3d::detail::send_renderer_logs_to_stderr();
        *out_renderer = new frame3d_renderer(cpp_opts);
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_renderer_adapter_info(
    const frame3d_renderer_t* renderer,
    frame3d_adapter_info_t* out_info) {
    return guard([&] {
        if (!renderer || !out_info) throw std::invalid_argument("renderer and out_info must not be null");
        *out_info = {};
        const auto& adapter = renderer->value.adapter();
        const std::size_t n = std::min(adapter.name.size(), sizeof(out_info->name) - 1);
        std::memcpy(out_info->name, adapter.name.data(), n);
        out_info->name[n] = '\0';
        out_info->device = from_device(adapter.device);
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_renderer_render_rgba(
    frame3d_renderer_t* renderer,
    const frame3d_asset_t* asset,
    const frame3d_render_options_t* options,
    frame3d_image_t* out_image) {
    return guard([&] {
        if (!renderer || !asset || !out_image) {
            throw std::invalid_argument("renderer, asset, and out_image must not be null");
        }
        *out_image = {};
        const auto req = build_request(options);
        const auto img = renderer->value.render(asset->value, req);
        out_image->pixels = alloc_copy(img.pixels.data(), img.pixels.size(), false);
        out_image->width = img.size.width;
        out_image->height = img.size.height;
        out_image->byte_size = img.pixels.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_renderer_render_encoded(
    frame3d_renderer_t* renderer,
    const frame3d_asset_t* asset,
    const frame3d_render_options_t* options,
    frame3d_image_format_t format,
    float webp_quality,
    frame3d_buffer_t* out_bytes) {
    return guard([&] {
        if (!renderer || !asset || !out_bytes) {
            throw std::invalid_argument("renderer, asset, and out_bytes must not be null");
        }
        *out_bytes = {};
        const auto req = build_request(options);
        const auto img = renderer->value.render(asset->value, req);
        const auto encoded = frame3d::encode(img, to_format(format), webp_quality);
        out_bytes->data = alloc_copy(encoded.data(), encoded.size(), false);
        out_bytes->size = encoded.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_encode_image(
    const frame3d_image_t* image,
    frame3d_image_format_t format,
    float quality,
    frame3d_buffer_t* out_bytes) {
    return guard([&] {
        if (!image || !image->pixels || !out_bytes) {
            throw std::invalid_argument("image, image->pixels, and out_bytes must not be null");
        }
        *out_bytes = {};
        frame3d::Image cpp_img;
        cpp_img.size = {image->width, image->height};
        cpp_img.pixels.assign(image->pixels, image->pixels + image->byte_size);
        const auto encoded = frame3d::encode(cpp_img, to_format(format), quality);
        out_bytes->data = alloc_copy(encoded.data(), encoded.size(), false);
        out_bytes->size = encoded.size();
        return FRAME3D_OK;
    });
}

frame3d_status_t frame3d_encode_animation(
    const frame3d_image_t* frames,
    size_t frame_count,
    frame3d_image_format_t format,
    float fps,
    float quality,
    uint16_t loop_count,
    frame3d_buffer_t* out_bytes) {
    return guard([&] {
        if (!frames || frame_count == 0 || !out_bytes) {
            throw std::invalid_argument("frames, frame_count, and out_bytes must be valid");
        }
        *out_bytes = {};
        std::vector<frame3d::Image> cpp_frames;
        cpp_frames.reserve(frame_count);
        for (std::size_t i = 0; i < frame_count; ++i) {
            if (!frames[i].pixels) throw std::invalid_argument("animation frame pixels pointer is null");
            frame3d::Image img;
            img.size = {frames[i].width, frames[i].height};
            img.pixels.assign(frames[i].pixels, frames[i].pixels + frames[i].byte_size);
            cpp_frames.push_back(std::move(img));
        }
        const auto encoded = frame3d::encode_animation(cpp_frames, to_format(format), fps, quality, loop_count);
        out_bytes->data = alloc_copy(encoded.data(), encoded.size(), false);
        out_bytes->size = encoded.size();
        return FRAME3D_OK;
    });
}

void frame3d_image_free(frame3d_image_t* image) {
    if (!image) return;
    std::free(image->pixels);
    image->pixels = nullptr;
    image->width = 0;
    image->height = 0;
    image->byte_size = 0;
}

void frame3d_buffer_free(frame3d_buffer_t* buffer) {
    if (!buffer) return;
    std::free(buffer->data);
    buffer->data = nullptr;
    buffer->size = 0;
}

void frame3d_renderer_destroy(frame3d_renderer_t* renderer) {
    delete renderer;
}

} // extern "C"
