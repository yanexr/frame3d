#include "detail.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>
#else
#include <dlfcn.h>
#endif

namespace frame3d {
namespace fs = std::filesystem;

namespace {

fs::path executable_directory() {
#if defined(_WIN32)
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size()) {
            buf.resize(len);
            return fs::path(buf).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    std::error_code ec;
    const auto canon = fs::canonical(fs::path(buf.c_str()), ec);
    return ec ? fs::path(buf.c_str()).parent_path() : canon.parent_path();
#else
    std::error_code ec;
    const auto self = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : self.parent_path();
#endif
}

fs::path module_directory() {
#if defined(_WIN32)
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&data_directory), &mod) || !mod) {
        return {};
    }
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size()) {
            buf.resize(len);
            return fs::path(buf).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&data_directory), &info) && info.dli_fname) {
        std::error_code ec;
        const auto canon = fs::canonical(fs::path(info.dli_fname), ec);
        return ec ? fs::path(info.dli_fname).parent_path() : canon.parent_path();
    }
    return {};
#endif
}

bool looks_like_custom_preset_path(std::string_view name) {
    return name.ends_with(".json") || name.find('/') != std::string_view::npos ||
           name.find('\\') != std::string_view::npos;
}

nlohmann::json load_preset_json(const fs::path& data, std::string_view category, std::string_view name) {
    if (name.empty()) {
        throw std::invalid_argument("empty " + std::string(category) + " preset name");
    }
    const bool is_custom = looks_like_custom_preset_path(name);
    fs::path path;
    if (is_custom) {
        path = detail::path_from_utf8(name);
    } else {
        if (!std::all_of(name.begin(), name.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            })) {
            throw std::invalid_argument("invalid preset name " + std::string(name));
        }
        path = data / "presets" / category / (std::string(name) + ".json");
        static std::mutex cache_mu;
        static std::unordered_map<std::string, nlohmann::json> builtin_cache;
        const std::string key = detail::path_to_utf8(path);
        {
            std::lock_guard<std::mutex> lk(cache_mu);
            if (auto it = builtin_cache.find(key); it != builtin_cache.end()) {
                return it->second;
            }
        }
        std::ifstream input(path);
        if (!input) {
            throw std::invalid_argument("unknown " + std::string(category) + " preset " + std::string(name));
        }
        auto content = nlohmann::json::parse(input);
        if (!content.contains("version") || content.at("version") != 1) {
            throw std::runtime_error("unsupported preset version in " + key);
        }
        {
            std::lock_guard<std::mutex> lk(cache_mu);
            builtin_cache.emplace(key, content);
        }
        return content;
    }
    std::ifstream input(path);
    if (!input) {
        throw std::invalid_argument("unknown " + std::string(category) + " preset " + std::string(name));
    }
    auto content = nlohmann::json::parse(input);
    if (!content.contains("version") || content.at("version") != 1) {
        throw std::runtime_error("unsupported preset version in " + detail::path_to_utf8(path));
    }
    return content;
}

} // namespace

fs::path data_directory() {
    std::error_code ec;
    if (const char* env_dir = std::getenv("FRAME3D_DATA_DIR"); env_dir && env_dir[0] != '\0') {
        const fs::path candidate = detail::path_from_utf8(env_dir);
        if (fs::is_directory(candidate / "presets", ec)) return candidate;
    }
    std::vector<fs::path> roots;
    if (const auto mod = module_directory(); !mod.empty()) roots.push_back(mod);
    if (const auto exe = executable_directory(); !exe.empty()) roots.push_back(exe);
    for (const auto& base : roots) {
        for (const auto& candidate : {
                 base / "share/frame3d",
                 base.parent_path() / "share/frame3d",
                 base / "frame3d_data",
             }) {
            if (fs::is_directory(candidate / "presets", ec)) return candidate;
        }
    }
#if !defined(_WIN32)
    for (const auto& candidate : {fs::path("/usr/local/share/frame3d"), fs::path("/usr/share/frame3d")}) {
        if (fs::is_directory(candidate / "presets", ec)) return candidate;
    }
#endif
    throw std::runtime_error("cannot find the installed Frame3D preset data");
}

Style parse_style(std::string_view name) {
    if (name == "pbr") return Style::pbr;
    if (name == "clay") return Style::clay;
    if (name == "wireframe") return Style::wireframe;
    if (name == "clay-wire") return Style::clay_wire;
    if (name == "normals") return Style::normals;
    if (name == "toon") return Style::toon;
    if (name == "uv-checker") return Style::uv_checker;
    if (name == "parts") return Style::parts;
    if (name == "part-id") return Style::part_id;
    if (name == "xray") return Style::xray;
    if (name == "zebra") return Style::zebra;
    if (name == "matcap") return Style::matcap;
    if (name == "depth-color") return Style::depth_color;
    if (name == "silhouette") return Style::silhouette;
    if (name == "depth") return Style::depth;
    if (name == "linework") return Style::linework;
    if (name == "blueprint") return Style::blueprint;
    throw std::invalid_argument("unknown style '" + std::string(name) +
                                "'; choose pbr, clay, wireframe, clay-wire, normals, toon, uv-checker, parts, part-id, xray, zebra, matcap, depth, depth-color, silhouette, linework, or blueprint");
}

FloorMode parse_floor_mode(std::string_view name) {
    if (name == "none") return FloorMode::none;
    if (name == "shadow-catcher") return FloorMode::shadow_catcher;
    if (name == "matte") return FloorMode::matte;
    if (name == "satin") return FloorMode::satin;
    if (name == "glossy") return FloorMode::glossy;
    throw std::invalid_argument("unknown floor mode '" + std::string(name) +
                                "'; choose none, shadow-catcher, matte, satin, or glossy");
}

BackdropMode parse_backdrop_mode(std::string_view name) {
    if (name == "solid") return BackdropMode::solid;
    if (name == "radial") return BackdropMode::radial;
    if (name == "vertical") return BackdropMode::vertical;
    if (name == "smoke") return BackdropMode::smoke;
    if (name == "slit") return BackdropMode::slit;
    if (name == "environment") return BackdropMode::environment;
    throw std::invalid_argument("unknown backdrop mode '" + std::string(name) +
                                "'; choose solid, radial, vertical, smoke, slit, or environment");
}

ExplodeMode parse_explode_mode(std::string_view name) {
    if (name == "radial") return ExplodeMode::radial;
    if (name == "axial") return ExplodeMode::axial;
    if (name == "vertical") return ExplodeMode::vertical;
    if (name == "horizontal") return ExplodeMode::horizontal;
    throw std::invalid_argument("unknown explode mode '" + std::string(name) +
                                "'; choose radial, axial, vertical, or horizontal");
}

ToneMapper parse_tone_mapper(std::string_view name) {
    if (name == "aces") return ToneMapper::aces;
    if (name == "agx") return ToneMapper::agx;
    if (name == "pbr-neutral") return ToneMapper::pbr_neutral;
    if (name == "linear") return ToneMapper::linear;
    throw std::invalid_argument("unknown tone mapper '" + std::string(name) + "'");
}

Projection parse_projection(std::string_view name) {
    if (name == "ortho" || name == "orthographic") return Projection::orthographic;
    if (name == "persp" || name == "perspective") return Projection::perspective;
    throw std::invalid_argument("unknown projection '" + std::string(name) + "'; choose ortho or perspective");
}

Orbit resolve_view(std::string_view name, const Orbit& base) {
    Orbit o = base;
    if (name == "front") { o.azimuth_degrees = 0; o.elevation_degrees = 0; return o; }
    if (name == "right") { o.azimuth_degrees = 90; o.elevation_degrees = 0; return o; }
    if (name == "back") { o.azimuth_degrees = 180; o.elevation_degrees = 0; return o; }
    if (name == "left") { o.azimuth_degrees = -90; o.elevation_degrees = 0; return o; }
    if (name == "top") { o.azimuth_degrees = 0; o.elevation_degrees = 90; return o; }
    if (name == "bottom") { o.azimuth_degrees = 0; o.elevation_degrees = -90; return o; }
    if (name == "three-quarter") { o.azimuth_degrees = 35; o.elevation_degrees = 22; return o; }
    if (name == "hero") { o.azimuth_degrees = 32; o.elevation_degrees = 18; o.projection = Projection::perspective; return o; }
    if (name == "portrait") { o.azimuth_degrees = 18; o.elevation_degrees = 8; o.projection = Projection::perspective; o.vertical_fov_degrees = 32; return o; }
    if (name == "rear-quarter") { o.azimuth_degrees = 145; o.elevation_degrees = 18; return o; }
    if (name == "low-angle") { o.azimuth_degrees = 28; o.elevation_degrees = 3; o.projection = Projection::perspective; o.vertical_fov_degrees = 42; return o; }
    if (name == "high-angle") { o.azimuth_degrees = 30; o.elevation_degrees = 60; o.projection = Projection::perspective; o.vertical_fov_degrees = 28; return o; }
    if (name == "isometric") { o.azimuth_degrees = 45; o.elevation_degrees = 35.264; o.projection = Projection::orthographic; return o; }
    throw std::invalid_argument("unknown view " + std::string(name) +
        "; choose hero, front, right, back, left, top, bottom, three-quarter, isometric, rear-quarter, high-angle, low-angle, or portrait");
}

Lighting lighting_preset(const fs::path& data, std::string_view name) {
    const auto p = load_preset_json(data, "lighting", name);
    Lighting l;
    const std::string env = p.at("environment").get<std::string>();
    if (env.empty() || env.starts_with("procedural:")) l.indirect_light = env;
    else if (env.find('/') != std::string::npos || env.find('\\') != std::string::npos) {
        l.indirect_light = detail::path_from_utf8(env);
    } else {
        l.indirect_light = data / "environments" / env;
    }
    l.indirect_intensity = p.at("intensity").get<float>();
    l.background = p.at("background").get<Color>();
    if (p.contains("rotation_degrees")) l.indirect_rotation_degrees = p.at("rotation_degrees").get<float>();
    if (p.contains("shadow_map_size")) l.shadow_map_size = p.at("shadow_map_size").get<std::uint32_t>();
    if (p.contains("shadow_softness")) l.shadow_softness = p.at("shadow_softness").get<float>();
    if (p.contains("lights")) {
        for (const auto& item : p.at("lights")) {
            DirectionalLight dl;
            dl.direction = item.at("direction").get<Vec3>();
            if (item.contains("color")) dl.color = item.at("color").get<std::array<float, 3>>();
            if (item.contains("intensity")) dl.intensity = item.at("intensity").get<float>();
            if (item.contains("cast_shadows")) dl.cast_shadows = item.at("cast_shadows").get<bool>();
            l.lights.push_back(dl);
        }
    }
    if (p.contains("spot_lights")) {
        for (const auto& item : p.at("spot_lights")) {
            SpotLight sl;
            sl.position = item.at("position").get<Vec3>();
            if (item.contains("target")) sl.target = item.at("target").get<Vec3>();
            if (item.contains("color")) sl.color = item.at("color").get<std::array<float, 3>>();
            if (item.contains("intensity")) sl.intensity = item.at("intensity").get<float>();
            if (item.contains("falloff")) sl.falloff = item.at("falloff").get<float>();
            if (item.contains("inner_cone_degrees")) sl.inner_cone_degrees = item.at("inner_cone_degrees").get<float>();
            if (item.contains("outer_cone_degrees")) sl.outer_cone_degrees = item.at("outer_cone_degrees").get<float>();
            if (item.contains("cast_shadows")) sl.cast_shadows = item.at("cast_shadows").get<bool>();
            l.spot_lights.push_back(sl);
        }
    }
    return l;
}

MotionPreset motion_preset(const fs::path& data, std::string_view name) {
    const auto p = load_preset_json(data, "motion", name);
    MotionPreset m;
    if (p.contains("mode")) m.mode = p.at("mode").get<std::string>();
    m.start.azimuth_degrees = p.at("start_azimuth").get<double>();
    m.start.elevation_degrees = p.at("elevation").get<double>();
    m.elevations = p.value("elevations", std::vector<double>{});
    m.sweep_degrees = p.value("sweep_degrees", 0.0);
    m.elevation_swing = p.value("elevation_swing", 0.0);
    m.end_elevation = p.value("end_elevation", m.start.elevation_degrees);
    m.start_zoom = p.value("start_zoom", 1.0);
    m.end_zoom = p.value("end_zoom", 1.0);
    m.explode_max = p.value("explode_max", 0.0);
    if (p.contains("explode_mode")) m.explode_mode = parse_explode_mode(p.at("explode_mode").get<std::string>());
    m.frames = p.at("frames").get<unsigned>();
    return m;
}

ScenePreset scene_preset(const fs::path& data, std::string_view name, std::string_view material) {
    auto p = load_preset_json(data, "scenes", name);
    if (!material.empty() && p.contains("material_overrides")) {
        const auto& shapes = p.at("material_overrides");
        if (shapes.contains(material)) {
            const auto overrides = shapes.at(material);
            p.merge_patch(overrides);
        }
    }
    ScenePreset sc;
    sc.lighting = lighting_preset(data, p.at("lighting").get<std::string>());

    if (p.contains("style")) {
        const auto& s = p.at("style");
        if (s.contains("name")) sc.style.style = parse_style(s.at("name").get<std::string>());
        if (s.contains("base_color")) sc.style.base_color = s.at("base_color").get<std::array<float, 3>>();
        if (s.contains("roughness")) sc.style.roughness = s.at("roughness").get<float>();
        if (s.contains("metallic")) sc.style.metallic = s.at("metallic").get<float>();
        if (s.contains("wire_color")) sc.style.wire_color = s.at("wire_color").get<Color>();
        if (s.contains("rim_color")) sc.style.rim_color = s.at("rim_color").get<std::array<float, 3>>();
    }
    if (p.contains("floor")) {
        const auto& fl = p.at("floor");
        if (fl.contains("mode")) sc.floor.mode = parse_floor_mode(fl.at("mode").get<std::string>());
        if (fl.contains("color")) sc.floor.color = fl.at("color").get<std::array<float, 3>>();
        if (fl.contains("roughness")) sc.floor.roughness = fl.at("roughness").get<float>();
        if (fl.contains("clear_coat")) sc.floor.clear_coat = fl.at("clear_coat").get<float>();
        if (fl.contains("reflection")) sc.floor.reflection = fl.at("reflection").get<float>();
        if (fl.contains("shadow_opacity")) sc.floor.shadow_opacity = fl.at("shadow_opacity").get<float>();
        if (fl.contains("scale")) sc.floor.scale = fl.at("scale").get<float>();
        if (fl.contains("texture")) sc.floor.texture = detail::path_from_utf8(fl.at("texture").get<std::string>());
        if (fl.contains("strip_color")) sc.floor.strip_color = fl.at("strip_color").get<std::array<float, 3>>();
        if (fl.contains("strip_rect")) sc.floor.strip_rect = fl.at("strip_rect").get<std::array<float, 4>>();
        if (fl.contains("texture_repeat")) sc.floor.texture_repeat = fl.at("texture_repeat").get<float>();
    }
    if (p.contains("backdrop")) {
        const auto& bd = p.at("backdrop");
        if (bd.contains("mode")) sc.backdrop.mode = parse_backdrop_mode(bd.at("mode").get<std::string>());
        if (bd.contains("top_or_center")) sc.backdrop.top_or_center = bd.at("top_or_center").get<Color>();
        if (bd.contains("bottom_or_edge")) sc.backdrop.bottom_or_edge = bd.at("bottom_or_edge").get<Color>();
        if (bd.contains("falloff")) sc.backdrop.falloff = bd.at("falloff").get<float>();
    }
    if (p.contains("orbit")) {
        const auto& o = p.at("orbit");
        if (o.contains("azimuth")) sc.orbit.azimuth_degrees = o.at("azimuth").get<double>();
        if (o.contains("elevation")) sc.orbit.elevation_degrees = o.at("elevation").get<double>();
        if (o.contains("zoom")) sc.orbit.zoom = o.at("zoom").get<double>();
        if (o.contains("projection")) sc.orbit.projection = parse_projection(o.at("projection").get<std::string>());
        if (o.contains("fov")) sc.orbit.vertical_fov_degrees = o.at("fov").get<double>();
        if (o.contains("padding")) sc.orbit.padding = o.at("padding").get<double>();
    }
    if (p.contains("post")) {
        const auto& pp = p.at("post");
        if (pp.contains("tone_mapper")) sc.post.tone_mapper = parse_tone_mapper(pp.at("tone_mapper").get<std::string>());
        if (pp.contains("exposure")) sc.post.exposure = pp.at("exposure").get<float>();
        if (pp.contains("contrast")) sc.post.contrast = pp.at("contrast").get<float>();
        if (pp.contains("saturation")) sc.post.saturation = pp.at("saturation").get<float>();
        if (pp.contains("msaa")) sc.post.msaa = pp.at("msaa").get<std::uint8_t>();
        if (pp.contains("ssao")) sc.post.ssao = pp.at("ssao").get<bool>();
        if (pp.contains("ssao_intensity")) sc.post.ssao_intensity = pp.at("ssao_intensity").get<float>();
        if (pp.contains("ssao_radius")) sc.post.ssao_radius = pp.at("ssao_radius").get<float>();
        if (pp.contains("bloom")) sc.post.bloom = pp.at("bloom").get<bool>();
        if (pp.contains("bloom_strength")) sc.post.bloom_strength = pp.at("bloom_strength").get<float>();
        if (pp.contains("vignette")) sc.post.vignette = pp.at("vignette").get<bool>();
        if (pp.contains("vignette_strength")) sc.post.vignette_strength = pp.at("vignette_strength").get<float>();
        if (pp.contains("dof")) sc.post.dof = pp.at("dof").get<bool>();
        if (pp.contains("dof_strength")) sc.post.dof_strength = pp.at("dof_strength").get<float>();
    }
    if (p.contains("explode")) sc.explode = p.at("explode").get<double>();
    if (p.contains("explode_mode")) sc.explode_mode = parse_explode_mode(p.at("explode_mode").get<std::string>());
    return sc;
}

} // namespace frame3d
