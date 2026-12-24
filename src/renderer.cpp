#include "detail.hpp"
#include "environment.hpp"
#include "materials.hpp"
#include "texture_provider.hpp"

#include <cgltf.h>

#if defined(__APPLE__)
#include <backend/platforms/PlatformMetal.h>
#else
#include <backend/platforms/VulkanPlatform.h>
#include "vulkan.hpp"
#endif
#include <filament/Camera.h>
#include <filament/ColorGrading.h>
#include <filament/Engine.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialInstance.h>
#include <filament/Options.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/Skybox.h>
#include <filament/SwapChain.h>
#include <filament/Texture.h>
#include <filament/TextureSampler.h>
#include <filament/ToneMapper.h>
#include <filament/TransformManager.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>
#include <webp/decode.h>
#include <gltfio/Animator.h>
#include <gltfio/AssetLoader.h>
#include <gltfio/FilamentInstance.h>
#include <gltfio/MaterialProvider.h>
#include <gltfio/ResourceLoader.h>
#include <gltfio/TextureProvider.h>
#include <gltfio/materials/uberarchive.h>
#include <math/mat3.h>
#include <math/mat4.h>
#include <math/vec2.h>
#include <math/vec4.h>
#include <utils/EntityManager.h>
#include <utils/Log.h>
#include <utils/NameComponentManager.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

extern "C" {
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
void stbi_image_free(void* retval_from_stbi_load);
}

// Override Filament's internal PlatformFactory so headless Vulkan builds never pull
// unused OpenGL, EGL, X11, Wayland, or 49 MB WebGPU/Dawn driver code into the binary.
namespace filament::backend {
class PlatformFactory {
public:
    static Platform* create(Backend*) noexcept;
    static void destroy(Platform** platform) noexcept;
};
Platform* PlatformFactory::create(Backend*) noexcept { return nullptr; }
void PlatformFactory::destroy(Platform** platform) noexcept {
    if (platform && *platform) {
        delete *platform;
        *platform = nullptr;
    }
}
} // namespace filament::backend

namespace frame3d {

std::array<std::uint8_t, 3> part_color(std::size_t part_index, bool shaded) noexcept {
    if (!shaded) {
        // Deterministic unique bit-interleaved RGB ID (Pascal VOC style, never 0,0,0).
        const std::uint32_t id = static_cast<std::uint32_t>((part_index % 16'777'214u) + 1u);
        std::uint8_t r = 0, g = 0, b = 0;
        std::uint32_t v = id;
        for (int bit = 7; bit >= 0 && v != 0; --bit) {
            r |= static_cast<std::uint8_t>(((v >> 0) & 1u) << bit);
            g |= static_cast<std::uint8_t>(((v >> 1) & 1u) << bit);
            b |= static_cast<std::uint8_t>(((v >> 2) & 1u) << bit);
            v >>= 3;
        }
        return {r, g, b};
    }
    // Studio matte palette in perceptual OkLCH space (uniform perceived lightness, harmonious chroma, golden-angle hue).
    const double h_rad = std::fmod(0.55 + static_cast<double>(part_index) * 2.399963229728653, 2.0 * std::numbers::pi);
    static constexpr double kL[3] = {0.72, 0.62, 0.80};
    static constexpr double kC[3] = {0.135, 0.150, 0.105};
    const double L = kL[(part_index / 3) % 3];
    const double C = kC[part_index % 3];
    const double a = C * std::cos(h_rad);
    const double b = C * std::sin(h_rad);
    const double l_ = L + 0.3963377774 * a + 0.2158037573 * b;
    const double m_ = L - 0.1055613458 * a - 0.0638541728 * b;
    const double s_ = L - 0.0894841775 * a - 1.2914855480 * b;
    const double l = l_ * l_ * l_;
    const double m = m_ * m_ * m_;
    const double s = s_ * s_ * s_;
    const double rl =  4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    const double gl = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    const double bl = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    auto to_srgb_u8 = [](double c) {
        c = std::clamp(c, 0.0, 1.0);
        const double sc = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
        return static_cast<std::uint8_t>(std::lround(std::clamp(sc, 0.0, 1.0) * 255.0));
    };
    return {to_srgb_u8(rl), to_srgb_u8(gl), to_srgb_u8(bl)};
}
namespace f = filament;
namespace gltf = filament::gltfio;
using f::math::double3;
using f::math::float3;
using f::math::mat3f;
using f::math::mat4f;

void detail::send_renderer_logs_to_stderr() {
    const char* verbose = std::getenv("FRAME3D_VERBOSE");
    const bool enable_verbose = verbose && verbose[0] != '\0' && verbose[0] != '0';
    const auto write = [](void*, const char* message) { std::fputs(message, stderr); };
    const auto discard = [](void*, const char*) {};
    utils::slog.e.setConsumer(write, nullptr);
    for (auto* stream : {&utils::slog.d, &utils::slog.i, &utils::slog.w, &utils::slog.v}) {
        stream->setConsumer(enable_verbose ? write : discard, nullptr);
    }
}

#if defined(__APPLE__)
namespace detail {
Adapter describe_metal_adapter(Device requested);
} // namespace detail
#endif

namespace {

#if !defined(__APPLE__)
class Platform final : public f::backend::VulkanPlatform {
public:
    explicit Platform(std::string_view name) { settings_.gpu.deviceName = utils::CString(name.data(), name.size()); }

    Customization getCustomization() const noexcept override { return settings_; }

protected:
    ExtensionSet getSwapchainInstanceExtensions() const override { return {}; }
    SurfaceBundle createVkSurfaceKHR(void*, VkInstance, uint64_t) const noexcept override {
        return {VK_NULL_HANDLE, {0, 0}};
    }

private:
    Customization settings_;
};
#endif

double radians(double angle) { return angle * std::numbers::pi / 180; }
double3 math_vector(Vec3 value) { return {value[0], value[1], value[2]}; }

bool finite(Vec3 value) {
    return std::all_of(value.begin(), value.end(), [](double axis) { return std::isfinite(axis); });
}

bool valid_shadow_map_size(std::uint32_t size) {
    return size == 0 || (size >= 64 && size <= 2048 && (size & (size - 1)) == 0);
}

void validate(const AssetInfo& info, const RenderRequest& request) {
    detail::pixel_bytes(request.size);
    if (request.shots.empty()) throw std::invalid_argument("the render request contains no shots");
    if (request.scene && (*request.scene >= info.scenes.size() || *request.scene >= 32)) {
        throw std::invalid_argument("scene index is out of range");
    }
    if (request.clip && *request.clip >= info.clips.size()) {
        throw std::invalid_argument("animation clip index is out of range");
    }
    if (request.variant && *request.variant >= info.variants.size()) {
        throw std::invalid_argument("material variant index is out of range");
    }
    for (const auto node_id : request.nodes) {
        if (node_id >= info.nodes.size()) {
            throw std::invalid_argument("node index is out of range");
        }
    }
    const double duration = request.clip ? info.clips[*request.clip].duration_seconds : 0;
    for (const auto& shot : request.shots) {
        if (!std::isfinite(shot.time_seconds) || shot.time_seconds < 0 || shot.time_seconds > duration) {
            throw std::invalid_argument(request.clip ? "time is outside the selected animation clip"
                                                     : "a nonzero time requires an animation clip");
        }
        if (!finite(shot.object_rotation_degrees)) {
            throw std::invalid_argument("object rotation angles must be finite");
        }
        if (!std::isfinite(shot.explode) || shot.explode < 0) {
            throw std::invalid_argument("explode factor must be finite and non-negative");
        }
        if (shot.camera) {
            const auto& camera = *shot.camera;
            const auto direction = math_vector(camera.target) - math_vector(camera.position);
            if (!finite(camera.position) || !finite(camera.target) || !finite(camera.up) ||
                length(cross(direction, math_vector(camera.up))) < 1e-12 ||
                !std::isfinite(camera.near_plane) || !std::isfinite(camera.far_plane) ||
                camera.near_plane <= 0 || camera.far_plane <= camera.near_plane ||
                (camera.projection == Projection::perspective &&
                 !(camera.vertical_fov_degrees > 0 && camera.vertical_fov_degrees < 180)) ||
                (camera.projection == Projection::orthographic &&
                 (!std::isfinite(camera.orthographic_height) || camera.orthographic_height <= 0))) {
                throw std::invalid_argument("invalid camera position, projection, or clipping planes");
            }
        } else if (!std::isfinite(shot.orbit.azimuth_degrees) ||
                   !(shot.orbit.elevation_degrees >= -90 && shot.orbit.elevation_degrees <= 90) ||
                   !std::isfinite(shot.orbit.zoom) || shot.orbit.zoom <= 0 ||
                   !std::isfinite(shot.orbit.padding) || shot.orbit.padding <= 0 ||
                   (shot.orbit.projection == Projection::perspective &&
                    !(shot.orbit.vertical_fov_degrees > 0 && shot.orbit.vertical_fov_degrees < 180))) {
            throw std::invalid_argument("orbit requires finite angles, elevation in [-90, 90], positive zoom/padding, and valid FOV");
        }
    }
    if (!std::isfinite(request.lighting.indirect_intensity) || request.lighting.indirect_intensity < 0 ||
        !std::isfinite(request.lighting.indirect_rotation_degrees) ||
        !valid_shadow_map_size(request.lighting.shadow_map_size) ||
        !std::isfinite(request.lighting.shadow_softness) || request.lighting.shadow_softness < 0.0f || request.lighting.shadow_softness > 1.0f ||
        std::any_of(request.lighting.background.begin(), request.lighting.background.end(),
                    [](float value) { return !(value >= 0 && value <= 1); })) {
        throw std::invalid_argument("invalid lighting intensity, rotation, shadow map size, or background color");
    }
    if (request.lighting.lights.size() > 5 || request.lighting.spot_lights.size() > 8) {
        throw std::invalid_argument("at most 5 directional and 8 spot lights are supported");
    }
    for (const auto& dl : request.lighting.lights) {
        if (!finite(dl.direction) || length(math_vector(dl.direction)) < 1e-12 ||
            !std::isfinite(dl.intensity) || dl.intensity < 0 ||
            std::any_of(dl.color.begin(), dl.color.end(), [](float c) { return !std::isfinite(c) || c < 0; })) {
            throw std::invalid_argument("invalid directional light direction, color, or intensity");
        }
    }
    for (const auto& sl : request.lighting.spot_lights) {
        if (!finite(sl.position) || !finite(sl.target) ||
            length(math_vector(sl.target) - math_vector(sl.position)) < 1e-12 ||
            !std::isfinite(sl.intensity) || sl.intensity < 0 ||
            !std::isfinite(sl.falloff) || sl.falloff <= 0 ||
            !std::isfinite(sl.inner_cone_degrees) || !std::isfinite(sl.outer_cone_degrees) ||
            sl.inner_cone_degrees <= 0 || sl.outer_cone_degrees <= sl.inner_cone_degrees || sl.outer_cone_degrees >= 90.0f ||
            std::any_of(sl.color.begin(), sl.color.end(), [](float c) { return !std::isfinite(c) || c < 0; })) {
            throw std::invalid_argument("invalid spot light parameters");
        }
    }
    if (!std::isfinite(request.floor.scale) || request.floor.scale <= 0 ||
        !std::isfinite(request.floor.roughness) || request.floor.roughness < 0.04f || request.floor.roughness > 1.0f ||
        !std::isfinite(request.floor.clear_coat) || request.floor.clear_coat < 0.0f || request.floor.clear_coat > 1.0f ||
        !std::isfinite(request.floor.reflection) || request.floor.reflection < -1.0f || request.floor.reflection > 1.0f ||
        std::any_of(request.floor.strip_rect.begin(), request.floor.strip_rect.end(), [](float v) { return !std::isfinite(v); }) ||
        std::any_of(request.floor.strip_color.begin(), request.floor.strip_color.end(), [](float v) { return !std::isfinite(v) || v < 0; }) ||
        request.floor.strip_rect[2] <= 0 || request.floor.strip_rect[3] <= 0 ||
        !std::isfinite(request.floor.texture_repeat) || request.floor.texture_repeat <= 0.0f ||
        !std::isfinite(request.floor.shadow_opacity) || request.floor.shadow_opacity < 0.0f || request.floor.shadow_opacity > 1.0f) {
        throw std::invalid_argument("invalid floor parameters");
    }
    if (!std::isfinite(request.backdrop.falloff) || request.backdrop.falloff <= 0.0f) {
        throw std::invalid_argument("invalid backdrop falloff");
    }
    if (!std::isfinite(request.post.exposure) || request.post.exposure < -8.0f || request.post.exposure > 8.0f ||
        !std::isfinite(request.post.contrast) || request.post.contrast < 0.1f || request.post.contrast > 3.0f ||
        !std::isfinite(request.post.saturation) || request.post.saturation < 0.0f || request.post.saturation > 3.0f ||
        (request.post.msaa != 0 && request.post.msaa != 1 && request.post.msaa != 2 && request.post.msaa != 4) ||
        !std::isfinite(request.post.ssao_radius) || request.post.ssao_radius <= 0.0f ||
        !std::isfinite(request.post.ssao_intensity) || request.post.ssao_intensity < 0.0f ||
        !std::isfinite(request.post.bloom_strength) || request.post.bloom_strength < 0.0f || request.post.bloom_strength > 1.0f ||
        !std::isfinite(request.post.vignette_strength) || request.post.vignette_strength < 0.0f || request.post.vignette_strength > 1.0f ||
        !std::isfinite(request.post.dof_strength) || request.post.dof_strength < 0.0f || request.post.dof_strength > 4.0f) {
        throw std::invalid_argument("invalid post-processing parameters");
    }
}

struct CameraFrame {
    double3 position;
    double3 target;
    double3 up_hint{0, 1, 0};
    double3 forward;
    double3 right;
    double3 up;
    double near_plane = 0.01;
    double far_plane = 100.0;
    bool perspective = true;
    double fov_rad = 0.6;
    double ortho_half_h = 1.0;
    double aspect = 1.0;
};

double3 direction(const Orbit& orbit) {
    const auto yaw = radians(orbit.azimuth_degrees);
    if (std::abs(orbit.elevation_degrees) == 90) return {0, std::copysign(1., orbit.elevation_degrees), 0};
    const auto pitch = radians(orbit.elevation_degrees);
    return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
}

// Defined at both poles, where world-up is parallel to the viewing direction.
double3 orbit_right(const Orbit& orbit) {
    const auto yaw = radians(orbit.azimuth_degrees);
    return {std::cos(yaw), 0, -std::sin(yaw)};
}

double3 rotate_euler(double3 v, Vec3 degrees) {
    if (degrees[0] == 0 && degrees[1] == 0 && degrees[2] == 0) return v;
    const auto rx = f::math::mat3::rotation(radians(degrees[0]), double3{1, 0, 0});
    const auto ry = f::math::mat3::rotation(radians(degrees[1]), double3{0, 1, 0});
    const auto rz = f::math::mat3::rotation(radians(degrees[2]), double3{0, 0, 1});
    return (rz * ry * rx) * v;
}

double3 rotate_euler_inv(double3 v, Vec3 degrees) {
    if (degrees[0] == 0 && degrees[1] == 0 && degrees[2] == 0) return v;
    const auto rx = f::math::mat3::rotation(radians(degrees[0]), double3{1, 0, 0});
    const auto ry = f::math::mat3::rotation(radians(degrees[1]), double3{0, 1, 0});
    const auto rz = f::math::mat3::rotation(radians(degrees[2]), double3{0, 0, 1});
    return transpose(rz * ry * rx) * v;
}

// Compact directional hull accumulator: tracks exact AABB and exact extremal world points
// along cardinal, diagonal, and requested-shot camera frustum directions in O(1) memory.
struct DirectionalHull {
    std::vector<double3> dirs;
    std::vector<double> max_proj;
    std::vector<double3> best_pt;
    float3 bmin{std::numeric_limits<float>::infinity()};
    float3 bmax{-std::numeric_limits<float>::infinity()};
    bool has_points = false;

    DirectionalHull(double aspect, const std::vector<Shot>& shots) {
        dirs.reserve(64);
        // 26 cardinal + face-diagonal + space-diagonal directions (covers all 3D angles tightly).
        for (int x = -1; x <= 1; ++x) {
            for (int y = -1; y <= 1; ++y) {
                for (int z = -1; z <= 1; ++z) {
                    if (x == 0 && y == 0 && z == 0) continue;
                    dirs.push_back(normalize(double3{static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)}));
                }
            }
        }
        // Add exact linear constraint normals for up to 32 unique shot orbits so fit_ortho_height
        // and fit_perspective_distance see the exact maximizing hull points at every sampled pose.
        std::vector<std::size_t> orbit_indices;
        orbit_indices.reserve(shots.size());
        for (std::size_t i = 0; i < shots.size(); ++i) {
            if (!shots[i].camera) orbit_indices.push_back(i);
        }
        const std::size_t max_orbits = std::min<std::size_t>(32, orbit_indices.size());
        for (std::size_t k = 0; k < max_orbits; ++k) {
            const std::size_t idx = orbit_indices[k * (orbit_indices.size() - 1) / std::max<std::size_t>(1, max_orbits - 1)];
            const auto& shot = shots[idx];
            const auto dir = direction(shot.orbit);
            const auto right = orbit_right(shot.orbit);
            const auto up = cross(dir, right);
            auto add_dir = [&](double3 v) {
                v = rotate_euler_inv(v, shot.object_rotation_degrees);
                const double len = length(v);
                if (!(len > 1e-12) || !std::isfinite(len)) return;
                const double3 u = v / len;
                for (const auto& existing : dirs) {
                    if (dot(existing, u) > 0.9999) return;
                }
                dirs.push_back(u);
            };
            if (shot.orbit.projection == Projection::orthographic) {
                add_dir(right);
                add_dir(-right);
                add_dir(up);
                add_dir(-up);
            } else {
                const double tan_v = std::tan(radians(shot.orbit.vertical_fov_degrees) * 0.5);
                const double tan_h = tan_v * aspect;
                const double kv = shot.orbit.padding / tan_v;
                const double kh = shot.orbit.padding / tan_h;
                add_dir(dir + up * kv);
                add_dir(dir - up * kv);
                add_dir(dir + right * kh);
                add_dir(dir - right * kh);
            }
        }
        max_proj.assign(dirs.size(), -std::numeric_limits<double>::infinity());
        best_pt.resize(dirs.size());
    }

    void add(const std::vector<double3>& pts) {
        for (const auto& p : pts) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
            const float3 pf(p);
            bmin = min(bmin, pf);
            bmax = max(bmax, pf);
            has_points = true;
            for (std::size_t i = 0; i < dirs.size(); ++i) {
                const double proj = dot(p, dirs[i]);
                if (proj > max_proj[i]) {
                    max_proj[i] = proj;
                    best_pt[i] = p;
                }
            }
        }
    }

    std::vector<double3> points() const {
        std::vector<double3> out;
        if (!has_points) return out;
        out.reserve(best_pt.size());
        for (std::size_t i = 0; i < best_pt.size(); ++i) {
            if (std::isfinite(max_proj[i])) out.push_back(best_pt[i]);
        }
        return out;
    }
};

double fit_ortho_height(const std::vector<double3>& hull, double3 center,
                        double aspect, const std::vector<Shot>& shots) {
    double height = 0;
    for (const auto& shot : shots) {
        if (shot.camera || shot.orbit.projection != Projection::orthographic) continue;
        const auto dir = direction(shot.orbit);
        const double3 right = orbit_right(shot.orbit);
        const double3 up = cross(dir, right);
        double half = 0;
        for (const auto& p : hull) {
            const double3 d = rotate_euler(p - center, shot.object_rotation_degrees);
            half = std::max(half, std::max(std::abs(dot(d, right)) / aspect, std::abs(dot(d, up))));
        }
        height = std::max(height, half * 2.0 * shot.orbit.padding);
    }
    return height;
}

double fit_perspective_distance(const std::vector<double3>& hull, double3 center,
                                double radius, double aspect, const std::vector<Shot>& shots) {
    double dist = 0;
    for (const auto& shot : shots) {
        if (shot.camera || shot.orbit.projection != Projection::perspective) continue;
        const auto dir = direction(shot.orbit);
        const double3 right = orbit_right(shot.orbit);
        const double3 up = cross(dir, right);
        const double tan_half_v = std::tan(radians(shot.orbit.vertical_fov_degrees) * 0.5);
        const double tan_half_h = tan_half_v * aspect;
        double shot_dist = radius * 1.1;
        for (const auto& p : hull) {
            const double3 d = rotate_euler(p - center, shot.object_rotation_degrees);
            const double z = dot(d, dir);
            const double x = std::abs(dot(d, right));
            const double y = std::abs(dot(d, up));
            const double dv = z + (y * shot.orbit.padding) / tan_half_v;
            const double dh = z + (x * shot.orbit.padding) / tan_half_h;
            shot_dist = std::max({shot_dist, dv, dh});
        }
        dist = std::max(dist, shot_dist);
    }
    return dist;
}

void blur_premul_rgba(std::vector<std::uint8_t>& pixels, std::uint32_t w, std::uint32_t h, int radius) {
    if (radius <= 0 || w < 2 || h < 2) return;
    thread_local std::vector<std::uint8_t> tmp;
    if (tmp.size() < pixels.size()) tmp.resize(pixels.size());
    const int wi = static_cast<int>(w);
    const int hi = static_cast<int>(h);
    const int span = 2 * radius + 1;
    const std::uint32_t inv_span = (1u << 16) / static_cast<std::uint32_t>(span);
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < hi; ++y) {
            const std::uint8_t* src = pixels.data() + static_cast<std::size_t>(y) * w * 4;
            std::uint8_t* dst = tmp.data() + static_cast<std::size_t>(y) * w * 4;
            int acc[4] = {0, 0, 0, 0};
            for (int k = -radius; k <= radius; ++k) {
                const int cx = std::clamp(k, 0, wi - 1);
                for (int c = 0; c < 4; ++c) acc[c] += src[cx * 4 + c];
            }
            for (int x = 0; x < wi; ++x) {
                for (int c = 0; c < 4; ++c) dst[x * 4 + c] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(acc[c]) * inv_span + 32768u) >> 16);
                const int add_x = std::clamp(x + radius + 1, 0, wi - 1);
                const int rem_x = std::clamp(x - radius, 0, wi - 1);
                for (int c = 0; c < 4; ++c) acc[c] += src[add_x * 4 + c] - src[rem_x * 4 + c];
            }
        }
        for (int x = 0; x < wi; ++x) {
            int acc[4] = {0, 0, 0, 0};
            for (int k = -radius; k <= radius; ++k) {
                const int cy = std::clamp(k, 0, hi - 1);
                const std::uint8_t* s = tmp.data() + (static_cast<std::size_t>(cy) * w + x) * 4;
                for (int c = 0; c < 4; ++c) acc[c] += s[c];
            }
            for (int y = 0; y < hi; ++y) {
                std::uint8_t* d = pixels.data() + (static_cast<std::size_t>(y) * w + x) * 4;
                for (int c = 0; c < 4; ++c) d[c] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(acc[c]) * inv_span + 32768u) >> 16);
                const int add_y = std::clamp(y + radius + 1, 0, hi - 1);
                const int rem_y = std::clamp(y - radius, 0, hi - 1);
                const std::uint8_t* sa = tmp.data() + (static_cast<std::size_t>(add_y) * w + x) * 4;
                const std::uint8_t* sr = tmp.data() + (static_cast<std::size_t>(rem_y) * w + x) * 4;
                for (int c = 0; c < 4; ++c) acc[c] += sa[c] - sr[c];
            }
        }
    }
}

void straight_alpha(Image& image) {
    static const auto inv_table = [] {
        std::array<std::uint32_t, 256> t{};
        t[0] = 0;
        for (std::uint32_t a = 1; a < 256; ++a) {
            t[a] = (255u * 65536u + a / 2u) / a;
        }
        return t;
    }();
    std::uint8_t* data = image.pixels.data();
    const std::size_t n = image.pixels.size();
    for (std::size_t i = 0; i < n; i += 4) {
        std::uint8_t* pixel = data + i;
        const std::uint32_t alpha = pixel[3];
        if (alpha == 255u) continue;
        if (alpha == 0u) {
            pixel[0] = pixel[1] = pixel[2] = 0;
            continue;
        }
        const std::uint32_t scale = inv_table[alpha];
        pixel[0] = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(pixel[0]) * scale + 32768u) >> 16));
        pixel[1] = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(pixel[1]) * scale + 32768u) >> 16));
        pixel[2] = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(pixel[2]) * scale + 32768u) >> 16));
    }
}

bool depth_style(Style style) {
    return style == Style::depth || style == Style::depth_color;
}

bool uses_z_buffer(Style style) {
    return depth_style(style) || style == Style::blueprint || style == Style::linework || style == Style::silhouette;
}

bool data_style(Style style) {
    return uses_z_buffer(style) || style == Style::part_id || style == Style::normals;
}

// Decode the unfiltered RGB pass. A zero code means no surface hit, even on opaque exports.
void finish_depth(Image& image, const StyleOptions& options, const RenderRequest& request,
                  std::size_t index, const CameraFrame& camera, double near_z, double far_z) {
    using RGB = std::array<std::uint8_t, 3>;
    constexpr RGB ramp[] = {{68, 1, 84}, {71, 45, 123}, {59, 82, 139}, {44, 114, 142},
                            {33, 145, 140}, {40, 174, 128}, {94, 201, 98}, {173, 220, 48}, {253, 231, 37}};
    const auto mix = [](RGB a, RGB b, double t) {
        for (int c = 0; c < 3; ++c) a[c] = static_cast<std::uint8_t>(std::lround(std::lerp(a[c], b[c], t)));
        return a;
    };
    const auto& bg = request.lighting.background;
    const bool solid_background = request.backdrop.mode == BackdropMode::solid;
    const auto byte = [](float v) { return static_cast<std::uint8_t>(std::lround(255 * std::clamp(v, 0.f, 1.f))); };
    const bool paper = options.style == Style::linework;
    const bool contours = paper || options.style == Style::blueprint;
    const auto ink = options.wire_color.value_or(paper ? Color{0.08f, 0.1f, 0.13f, 1.f} : Color{0.87f, 0.96f, 1.f, 1.f});
    const auto width = image.size.width;
    const auto count = image.pixels.size() / 4;
    std::vector<float> z;
    if (depth_style(options.style) && request.on_depth) z.resize(count);
    const double dz = (camera.far_plane - camera.near_plane) / 16777214.0;
    const double pixel_height = camera.perspective ? 2 * std::tan(camera.fov_rad / 2) / image.size.height
                                                   : 2 * camera.ortho_half_h / image.size.height;
    const auto code = [&](std::size_t i) {
        const auto* rgb = image.pixels.data() + 4*i;
        return rgb[0] * 65536 + rgb[1] * 256 + rgb[2];
    };
    // One row and a left sample of original depth suffice for a centered second difference.
    std::vector<int> previous(contours ? width : 0);
    int left = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const int center = code(i);
        const auto x = i % width;
        RGB color{};
        if (center) {
            const double distance = camera.near_plane + (center - 1) * dz;
            const double d = std::clamp((far_z - distance) / (far_z - near_z), 0.0, 1.0);
            if (!z.empty()) z[i] = static_cast<float>(distance);
            if (contours) {
                // A constant slope is a plane. Mark silhouettes, depth jumps and
                // changes in slope, independent of triangulation or vertex seams.
                const auto crease = [&](int a, int b) {
                    if (!a || !b) return 1.0;
                    const double bend = std::abs(a + b - 2*center) * dz;
                    const double slope = bend / (pixel_height * (camera.perspective ? distance : 1.0));
                    return std::clamp((slope - 0.16) / 0.62, 0.0, 1.0);
                };
                const auto h = crease(x ? left : center, x+1 < width ? code(i+1) : center);
                const auto v = crease(i >= width ? previous[x] : center, i+width < count ? code(i+width) : center);
                color = mix(paper ? RGB{255,255,255} : mix({10, 48, 98}, {29, 90, 150}, d),
                            {byte(ink[0]), byte(ink[1]), byte(ink[2])}, std::max(h, v)*ink[3]);
            } else if (options.style == Style::depth_color) {
                const int k = std::min(7, static_cast<int>(8*d));
                color = mix(ramp[k], ramp[k+1], 8*d-k);
            } else {
                color.fill(options.style == Style::silhouette ? 255 : std::max(1, int(std::lround(d*255))));
            }
        } else if (contours) {
            color = {byte(bg[0]), byte(bg[1]), byte(bg[2])};
        }
        if (contours) previous[x] = left = center;
        std::copy(color.begin(), color.end(), image.pixels.begin() + 4*i);
        image.pixels[4*i+3] = center || !solid_background ? 255 : byte(bg[3]);
    }
    if (!z.empty()) request.on_depth(index, z, near_z, far_z);
}

bool valid_aabb(const f::Aabb& box) {
    const auto radius = length(double3(box.extent()));
    return radius > 0 && std::isfinite(radius) &&
           std::isfinite(box.min.x) && std::isfinite(box.min.y) && std::isfinite(box.min.z) &&
           std::isfinite(box.max.x) && std::isfinite(box.max.y) && std::isfinite(box.max.z);
}

std::vector<std::size_t> normalize_selection(const std::vector<std::size_t>& nodes) {
    auto result = nodes;
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

struct LocalHull {
    std::vector<float3> pts;
    std::size_t forced_count = 0;
};

struct MorphHull {
    std::size_t node_index = 0;
    std::vector<float> rest_weights;
    std::vector<std::vector<float3>> target_deltas;
};

struct WeightTrack {
    std::size_t clip = 0;
    std::size_t node = 0;
    cgltf_interpolation_type interpolation = cgltf_interpolation_type_linear;
    std::vector<float> times;
    std::vector<float> values;
    std::size_t stride = 0;
};

} // namespace

class Renderer::Impl {
public:
    void start(const RendererOptions& options) {
        const Device device = options.device;
        // Filament otherwise ignores every directional fill and rim after the key.
        f::Engine::Config config{};
        config.enableMultipleDirectionalLights = true;
#if defined(__APPLE__)
        adapter = detail::describe_metal_adapter(device);
        platform_ = std::make_unique<f::backend::PlatformMetal>();
        engine_ = f::Engine::Builder().config(&config).backend(f::Engine::Backend::METAL).platform(platform_.get()).build();
        if (!engine_) throw std::runtime_error("could not initialize the Filament Metal renderer");
#else
        // For Device::automatic, skip pre-enumerating via a temporary VkInstance (avoids loading/unloading
        // Vulkan ICD DLLs twice on every cold start); Filament selects discrete > integrated > CPU directly.
        const std::string preferred = (device == Device::automatic) ? std::string{} : detail::preferred_device(device);
        platform_ = std::make_unique<Platform>(preferred);
        engine_ = f::Engine::Builder().config(&config).backend(f::Engine::Backend::VULKAN).platform(platform_.get()).build();
        if (!engine_) throw std::runtime_error("could not initialize the Filament Vulkan renderer");
        adapter = detail::describe(platform_->getPhysicalDevice());
        if (device != Device::automatic && device != adapter.device) {
            throw std::runtime_error("the selected Vulkan device could not run Filament");
        }
#endif
        engine_->setAutomaticInstancingEnabled(true);
        renderer_ = engine_->createRenderer();
        scene_ = engine_->createScene();
        view_ = engine_->createView();
        camera_entity_ = utils::EntityManager::get().create();
        camera_ = engine_->createCamera(camera_entity_);
        view_->setScene(scene_);
        view_->setCamera(camera_);
        view_->setRenderQuality({.hdrColorBuffer = f::View::QualityLevel::HIGH});
        view_->setDithering(f::View::Dithering::NONE);
        view_->setShadowingEnabled(false);
        materials_.reset(gltf::createUbershaderProvider(engine_, UBERARCHIVE_DEFAULT_DATA, UBERARCHIVE_DEFAULT_SIZE));
        names_ = std::make_unique<utils::NameComponentManager>(utils::EntityManager::get());
        loader_ = gltf::AssetLoader::create({engine_, materials_.get(), names_.get(), &utils::EntityManager::get()});
        const std::uint32_t texture_limit = options.max_texture_size
            ? options.max_texture_size
            : (adapter.device == Device::software ? 2048u : 4096u);
        images_ = detail::create_bounded_texture_provider(*engine_, texture_limit);
        // ktx2_ provider, built-in materials, and stage meshes are constructed lazily on first use.
    }

    ~Impl() {
        if (!engine_) return;
        drop_direct_lights();
        drop_prepared();
        destroy_stage_meshes();
        destroy_builtin_materials();
        if (floor_albedo_tex_) { engine_->destroy(floor_albedo_tex_); floor_albedo_tex_ = nullptr; }
        if (refl_tex_) { engine_->destroy(refl_tex_); refl_tex_ = nullptr; }
        if (dummy_refl_tex_) { engine_->destroy(dummy_refl_tex_); dummy_refl_tex_ = nullptr; }
        if (dummy_white_tex_) { engine_->destroy(dummy_white_tex_); dummy_white_tex_ = nullptr; }
        if (refl_swap_) { engine_->destroy(refl_swap_); refl_swap_ = nullptr; }
        for (auto& cg : color_grading_cache_) {
            if (cg.grading) engine_->destroy(cg.grading);
        }
        color_grading_cache_.clear();
        active_env_ = nullptr;
        for (auto& entry : env_cache_) entry->destroy(engine_);
        env_cache_.clear();
        prefilter_cache_.reset();
        if (loader_) gltf::AssetLoader::destroy(&loader_);
        names_.reset();
        if (materials_) materials_->destroyMaterials();
        materials_.reset();
        images_.reset();
        ktx2_.reset();
        engine_->destroy(view_);
        engine_->destroy(renderer_);
        engine_->destroy(swap_);
        engine_->destroy(scene_);
        if (camera_entity_) {
            engine_->destroyCameraComponent(camera_entity_);
            utils::EntityManager::get().destroy(camera_entity_);
        }
        f::Engine::destroy(&engine_);
    }

    void run(const std::shared_ptr<const detail::AssetData>& data, const RenderRequest& request,
             const std::function<void(std::size_t, Image&&)>& on_frame) {
        if (active_) throw std::logic_error("a renderer cannot render recursively from its frame callback");
        active_ = true;
        struct RenderScope { bool& active; ~RenderScope() { active = false; } } scope{active_};
        validate(data->info, request);
        prepare(data, request.clip);
        auto* animator = prepared_->getInstance()->getAnimator();
        if (request.clip && *request.clip >= animator->getAnimationCount()) {
            throw std::runtime_error("Filament could not load the requested animation clip");
        }
        reset_root_transform();
        if (explode_dirty_ || pose_dirty_) {
            reset_pose(animator);
            animator->updateBoneMatrices();
        }
        select_entities(*data, request.scene ? request.scene : data->info.default_scene, request.nodes);
        select_variant(request.variant);
        std::vector<double3> rest_hull;
        const double aspect = static_cast<double>(request.size.width) / request.size.height;
        f::Aabb clip_bounds{};
        bool has_clip_bounds = false;
        if (request.clip) {
            // Fit a single camera and ground plane across the clip's animated poses
            // (covering rigid transforms, scale changes, skinning, and morph targets).
            // Sample baseline clip intervals, authored keyframes, AND every requested shot time
            // deduplicated by exact float value so no distinct timestamp is ever dropped.
            const float clip_dur = animator->getAnimationDuration(*request.clip);
            std::vector<float> sample_times;
            const std::size_t key_count = (*request.clip < clip_keyframes_.size()) ? clip_keyframes_[*request.clip].size() : 0;
            sample_times.reserve(12 + key_count + request.shots.size());
            if (clip_dur > 0.0f) {
                constexpr std::size_t kClipSamples = 12;
                for (std::size_t i = 0; i < kClipSamples; ++i) {
                    sample_times.push_back(clip_dur * static_cast<float>(i) / static_cast<float>(kClipSamples - 1));
                }
            }
            if (*request.clip < clip_keyframes_.size()) {
                for (const float kt : clip_keyframes_[*request.clip]) {
                    sample_times.push_back(clip_dur > 0.0f ? std::clamp(kt, 0.0f, clip_dur) : 0.0f);
                }
            }
            for (const auto& shot : request.shots) {
                const float t = clip_dur > 0.0f
                    ? std::min(static_cast<float>(shot.time_seconds), clip_dur)
                    : 0.0f;
                sample_times.push_back(t);
            }
            if (sample_times.empty()) sample_times.push_back(0.0f);
            std::sort(sample_times.begin(), sample_times.end());
            sample_times.erase(std::unique(sample_times.begin(), sample_times.end()), sample_times.end());

            DirectionalHull dir_hull(aspect, request.shots);
            for (const float t : sample_times) {
                animator->applyAnimation(*request.clip, t);
                dir_hull.add(gather_active_hull(std::pair{*request.clip, t}));
            }
            if (dir_hull.has_points) {
                rest_hull = dir_hull.points();
                if (valid_aabb({dir_hull.bmin, dir_hull.bmax})) {
                    clip_bounds = {dir_hull.bmin, dir_hull.bmax};
                    has_clip_bounds = true;
                }
            }
            animated_clip_ = *request.clip;
            pose_dirty_ = true;
            reset_pose(animator);
        } else {
            rest_hull = gather_active_hull(std::nullopt);
        }
        auto bounds = active_bounds_;
        if (has_clip_bounds) {
            bounds = clip_bounds;
        } else if ((request.clip || !skins_.empty() || !morph_hulls_.empty()) && !rest_hull.empty()) {
            float3 lo(rest_hull.front()), hi(lo);
            for (auto p : rest_hull) {
                lo = min(lo, float3(p));
                hi = max(hi, float3(p));
            }
            if (valid_aabb({lo, hi})) bounds = {lo, hi};
        }
        const double3 center(bounds.center());
        const double3 extent(bounds.extent());
        const double radius = length(extent);
        if (!(radius > 0) || !std::isfinite(radius)) throw std::runtime_error("asset has no renderable bounds");
        configure_environment(request.lighting);
        const bool transparent = request.backdrop.mode == BackdropMode::solid && request.lighting.background[3] < 1;
        configure_target(request.size, transparent);

        const double clip_margin = request.clip ? 1.04 : 1.0;
        // Part translations are linear in the explode factor. Fit the union of the
        // assembled and fully separated hulls once, including any floor clearance.
        auto fit_hull = rest_hull;
        double framed_radius = radius;
        for (auto mode : {ExplodeMode::radial, ExplodeMode::axial, ExplodeMode::vertical, ExplodeMode::horizontal}) {
            double peak = 0;
            for (const auto& shot : request.shots) if (shot.explode_mode == mode) peak = std::max(peak, shot.explode);
            if (!peak) continue;
            const auto lift = apply_explode(center, radius, peak, mode, bounds.min.y);
            for (auto p : gather_active_hull(std::nullopt)) {
                if (request.floor.mode != FloorMode::none) p.y += lift;
                fit_hull.push_back(p);
                framed_radius = std::max(framed_radius, length(p - center));
            }
            reset_transforms_only();
        }
        const double fit_ortho = fit_ortho_height(fit_hull, center, aspect, request.shots) * clip_margin;
        const double fit_persp = fit_perspective_distance(fit_hull, center, framed_radius, aspect, request.shots) * clip_margin;
        const double approx_cam_dist = fit_persp > 0.0 ? fit_persp : framed_radius * 3.0;
        const bool stable_shadows = request.lock_camera_pivot || request.shots.size() > 1;
        configure_lights(request.lighting, center, framed_radius, approx_cam_dist, stable_shadows);
        const double floor_y = static_cast<double>(bounds.min.y) - radius * 0.002;

        for (std::size_t index = 0; index < request.shots.size(); ++index) {
            const auto& shot = request.shots[index];
            const StyleOptions& active_style = shot.style ? *shot.style : request.style;
            const bool is_exact_data = data_style(active_style.style);

            // 1. Pose, explode (with automatic floor-clearance lift), and object rotation.
            reset_root_transform();
            std::optional<std::pair<std::size_t, float>> active_clip_time;
            if (request.clip) {
                if (explode_dirty_) reset_transforms_only();
                const auto time = std::min(static_cast<float>(shot.time_seconds), animator->getAnimationDuration(*request.clip));
                animator->applyAnimation(*request.clip, time);
                active_clip_time = {*request.clip, time};
                animated_clip_ = *request.clip;
                pose_dirty_ = true;
            } else if (explode_dirty_) {
                reset_transforms_only();
            }
            float explode_lift_y = 0.0f;
            if (shot.explode > 0) {
                explode_lift_y = apply_explode(center, radius, shot.explode, shot.explode_mode, bounds.min.y);
                if (request.floor.mode == FloorMode::none) explode_lift_y = 0;
                explode_dirty_ = true;
            } else {
                explode_dirty_ = false;
            }
            animator->updateBoneMatrices();
            apply_object_rotation(center, shot.object_rotation_degrees, explode_lift_y);

            // 2. Camera framing: optical 2D silhouette centering for static stills, locked pivot for sequences/clips.
            const auto shot_hull = (request.clip || shot.explode > 0 ||
                shot.object_rotation_degrees[0] != 0 || shot.object_rotation_degrees[1] != 0 ||
                shot.object_rotation_degrees[2] != 0) ? gather_active_hull(active_clip_time) : rest_hull;
            CameraFrame cam_frame;
            if (!request.lock_camera_pivot && !request.clip && !shot.camera) {
                cam_frame = configure_centered_orbit(shot.orbit, shot_hull, aspect, framed_radius);
            } else {
                cam_frame = configure_camera(shot, aspect, center, framed_radius, fit_ortho, fit_persp);
            }

            // Compute tight depth near/far range of the active asset for Style::depth.
            double depth_near = cam_frame.near_plane, depth_far = cam_frame.far_plane;
            if (uses_z_buffer(active_style.style)) {
                double dmin = std::numeric_limits<double>::infinity();
                double dmax = -std::numeric_limits<double>::infinity();
                for (const auto& p : shot_hull) {
                    const double z = dot(p - cam_frame.position, cam_frame.forward);
                    if (std::isfinite(z)) { dmin = std::min(dmin, z); dmax = std::max(dmax, z); }
                }
                if (std::isfinite(dmin) && std::isfinite(dmax) && dmax >= dmin && dmax > 0) {
                    const double pad = std::max((dmax - dmin) * 0.04, radius * 0.001);
                    depth_near = std::max(0.0, dmin - pad);
                    depth_far = dmax + pad;
                }
            }

            if (request.on_camera) {
                Camera exported;
                exported.position = {cam_frame.position.x, cam_frame.position.y, cam_frame.position.z};
                exported.target = {cam_frame.target.x, cam_frame.target.y, cam_frame.target.z};
                exported.up = {cam_frame.up.x, cam_frame.up.y, cam_frame.up.z};
                exported.projection = cam_frame.perspective ? Projection::perspective : Projection::orthographic;
                exported.vertical_fov_degrees = cam_frame.fov_rad * 180.0 / std::numbers::pi;
                exported.orthographic_height = cam_frame.ortho_half_h * 2.0;
                exported.near_plane = cam_frame.near_plane;
                exported.far_plane = cam_frame.far_plane;
                request.on_camera(index, exported);
            }

            // 3. Material style (including view-dependent matcap & depth uniforms).
            apply_style(active_style, request.lighting, request.variant, cam_frame);

            // 4. Optional planar floor reflection pass (satin/glossy physical floors).
            const bool floor_shown = request.floor.mode != FloorMode::none &&
                active_style.style != Style::wireframe && !is_exact_data && cam_frame.position.y > floor_y;
            const float refl_strength = request.floor.reflection >= 0.0f
                ? request.floor.reflection
                : (request.floor.mode == FloorMode::glossy ? 0.58f
                   : (request.floor.mode == FloorMode::satin ? 0.28f : 0.0f));
            const bool do_reflection = floor_shown && !transparent &&
                request.floor.mode != FloorMode::shadow_catcher &&
                refl_strength > 0.001f &&
                cam_frame.position.y > floor_y + 1e-4;
            if (do_reflection) {
                render_floor_reflection(cam_frame, floor_y, request.size, request.floor.roughness,
                                        request.post, active_style.style);
            }

            // 5. Configure main pass (floor, backdrop, post, clear color, camera).
            configure_floor(floor_shown ? request.floor : Floor{}, bounds, radius, active_style.style, do_reflection ? refl_strength : 0.0f);
            configure_backdrop(request.backdrop, request.lighting, transparent, active_style.style);
            configure_post(request.post, active_style.style, radius, transparent, request.size, cam_frame.perspective);
            view_->setViewport({0, 0, request.size.width, request.size.height});
            view_->setBlendMode(transparent ? f::BlendMode::TRANSLUCENT : f::BlendMode::OPAQUE);
            if (is_exact_data) {
                renderer_->setClearOptions({.clearColor = {0.0f, 0.0f, 0.0f, transparent ? 0.0f : 1.0f}, .clear = true});
            } else {
                const auto& color = request.lighting.background;
                renderer_->setClearOptions({.clearColor = {color[0]*color[3], color[1]*color[3], color[2]*color[3], color[3]},
                                           .clear = true});
            }
            apply_camera_frame(cam_frame);
            const float cam_dist = static_cast<float>(std::max(0.05, length(cam_frame.position - cam_frame.target)));
            view_->setDynamicLightingOptions(
                std::max(0.01f, cam_dist * 0.15f),
                std::max(cam_dist * 6.0f, static_cast<float>(cam_frame.far_plane)));
            if (request.post.dof && !transparent && !is_exact_data && active_style.style != Style::wireframe) {
                const float focus_dist = static_cast<float>(std::max(0.01, length(cam_frame.position - cam_frame.target)));
                camera_->setFocusDistance(focus_dist);
            }
            if (backdrop_active_) update_backdrop_transform(cam_frame);

            Image image{request.size, std::vector<std::uint8_t>(detail::pixel_bytes(request.size))};
            renderer_->beginFrame(swap_);
            renderer_->render(view_);
            renderer_->readPixels(0, 0, request.size.width, request.size.height,
                f::backend::PixelBufferDescriptor(image.pixels.data(), image.pixels.size(),
                    f::backend::PixelDataFormat::RGBA, f::backend::PixelDataType::UBYTE));
            renderer_->endFrame();
            engine_->flushAndWait();
            if (uses_z_buffer(active_style.style)) {
                finish_depth(image, active_style, request, index, cam_frame, depth_near, depth_far);
            } else if (transparent) straight_alpha(image);
            on_frame(index, std::move(image));
        }
    }

    Adapter adapter;

private:
    struct PrimitiveMaterial {
        utils::Entity entity;
        std::size_t primitive;
        f::MaterialInstance* material;
    };

    struct Influence {
        f::math::ushort4 indices{};
        f::math::float4 weights{};
    };

    static Influence influence(const cgltf_primitive& prim, std::size_t vertex, std::size_t count) {
        const auto* joints = cgltf_find_accessor(&prim, cgltf_attribute_type_joints, 0);
        const auto* weights = cgltf_find_accessor(&prim, cgltf_attribute_type_weights, 0);
        cgltf_uint ids[4]{};
        float w[4]{};
        if (!joints || !weights || !cgltf_accessor_read_uint(joints, vertex, ids, 4) ||
            !cgltf_accessor_read_float(weights, vertex, w, 4)) {
            throw std::runtime_error("invalid skin attributes");
        }
        Influence result;
        float sum = 0;
        for (int i = 0; i < 4; ++i) {
            if (ids[i] >= count || !std::isfinite(w[i]) || w[i] < 0)
                throw std::runtime_error("invalid skin influence");
            result.indices[i] = static_cast<std::uint16_t>(ids[i]);
            result.weights[i] = w[i];
            sum += w[i];
        }
        if (sum > 0) result.weights /= sum;
        else result.weights.x = 1;
        return result;
    }

    // Filament uses inverse(meshWorld) * jointWorld * inverseBind in the vertex shader.
    // Keep only the sampled influences after computing exact rest-pose extrema.
    struct SkinSamples {
        std::size_t skin;
        std::vector<Influence> influences;
    };
    using SkinMap = std::unordered_map<std::uint32_t, SkinSamples>;
    SkinMap skins_;

    std::vector<mat4f> skin_palette(gltf::FilamentInstance* instance, std::size_t index) const {
        auto& tm = engine_->getTransformManager();
        const auto* joints = instance->getJointsAt(index);
        const auto* bind = instance->getInverseBindMatricesAt(index);
        std::vector<mat4f> palette(instance->getJointCountAt(index));
        for (std::size_t j = 0; j < palette.size(); ++j) {
            const auto ti = tm.getInstance(joints[j]);
            if (!ti.isValid()) throw std::runtime_error("missing skin joint");
            palette[j] = tm.getWorldTransform(ti) * (bind ? bind[j] : mat4f{});
        }
        return palette;
    }

    static float3 deform(const std::vector<mat4f>& palette, const Influence& inf, float3 p) {
        float3 v{};
        for (int i = 0; i < 4; ++i) if (inf.weights[i] > 0)
            v += (palette[inf.indices[i]] * f::math::float4{p, 1.f}).xyz * inf.weights[i];
        return v;
    }

    struct WireframeMesh {
        utils::Entity parent_node;
        utils::Entity wire_entity;
        f::VertexBuffer* vb = nullptr;
        f::IndexBuffer* ib = nullptr;
        std::optional<std::size_t> skin;
    };

    f::Material* load_mat_blob(materials::Blob blob) {
        const auto bytes = materials::decompress(blob);
        return f::Material::Builder().package(bytes.data(), bytes.size()).build(*engine_);
    }

    f::MaterialInstance* ensure_clay() {
        if (!mat_clay_) mat_clay_ = load_mat_blob(materials::clay_blob());
        if (!inst_clay_) inst_clay_ = mat_clay_->createInstance();
        return inst_clay_;
    }
    f::MaterialInstance* ensure_clay_wire() {
        if (!mat_clay_) mat_clay_ = load_mat_blob(materials::clay_blob());
        if (!inst_clay_wire_) {
            inst_clay_wire_ = mat_clay_->createInstance();
            inst_clay_wire_->setPolygonOffset(1.0f, 1.0f);
        }
        return inst_clay_wire_;
    }
    f::MaterialInstance* ensure_normals() {
        if (!mat_normals_) mat_normals_ = load_mat_blob(materials::normals_blob());
        if (!inst_normals_) inst_normals_ = mat_normals_->createInstance();
        return inst_normals_;
    }
    f::MaterialInstance* ensure_toon() {
        if (!mat_toon_) mat_toon_ = load_mat_blob(materials::toon_blob());
        if (!inst_toon_) inst_toon_ = mat_toon_->createInstance();
        return inst_toon_;
    }
    f::MaterialInstance* ensure_uv_checker() {
        if (!mat_uv_checker_) mat_uv_checker_ = load_mat_blob(materials::uv_checker_blob());
        if (!inst_uv_checker_) inst_uv_checker_ = mat_uv_checker_->createInstance();
        return inst_uv_checker_;
    }
    f::MaterialInstance* ensure_wireframe() {
        if (!mat_wireframe_) mat_wireframe_ = load_mat_blob(materials::wireframe_blob());
        if (!inst_wireframe_) inst_wireframe_ = mat_wireframe_->createInstance();
        return inst_wireframe_;
    }
    f::MaterialInstance* ensure_shadow_catcher() {
        if (!mat_shadow_catcher_) mat_shadow_catcher_ = load_mat_blob(materials::shadow_catcher_blob());
        if (!inst_shadow_catcher_) inst_shadow_catcher_ = mat_shadow_catcher_->createInstance();
        return inst_shadow_catcher_;
    }
    f::MaterialInstance* ensure_floor_mat() {
        if (!mat_floor_) mat_floor_ = load_mat_blob(materials::floor_blob());
        if (!inst_floor_) {
            inst_floor_ = mat_floor_->createInstance();
            auto make_1x1 = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
                auto* px = new std::array<std::uint8_t, 4>{r, g, b, a};
                f::Texture* tex = f::Texture::Builder()
                    .width(1).height(1).levels(1)
                    .format(f::Texture::InternalFormat::SRGB8_A8)
                    .sampler(f::Texture::Sampler::SAMPLER_2D)
                    .build(*engine_);
                tex->setImage(*engine_, 0, f::Texture::PixelBufferDescriptor(
                    px->data(), 4, f::Texture::Format::RGBA, f::Texture::Type::UBYTE,
                    [](void*, std::size_t, void* user) { delete static_cast<std::array<std::uint8_t, 4>*>(user); }, px));
                return tex;
            };
            if (!dummy_refl_tex_) dummy_refl_tex_ = make_1x1(0, 0, 0, 0);
            if (!dummy_white_tex_) dummy_white_tex_ = make_1x1(255, 255, 255, 255);
            f::TextureSampler clamp_lin(f::TextureSampler::MinFilter::LINEAR, f::TextureSampler::MagFilter::LINEAR,
                                        f::TextureSampler::WrapMode::CLAMP_TO_EDGE);
            f::TextureSampler rep_lin(f::TextureSampler::MinFilter::LINEAR, f::TextureSampler::MagFilter::LINEAR,
                                      f::TextureSampler::WrapMode::REPEAT);
            inst_floor_->setParameter("reflectionMap", dummy_refl_tex_, clamp_lin);
            inst_floor_->setParameter("albedoMap", dummy_white_tex_, rep_lin);
            inst_floor_->setParameter("reflectionStrength", 0.0f);
            inst_floor_->setParameter("useAlbedoMap", 0);
            inst_floor_->setParameter("uvRepeat", 4.0f);
        }
        return inst_floor_;
    }
    f::MaterialInstance* ensure_backdrop_mat() {
        if (!mat_backdrop_) mat_backdrop_ = load_mat_blob(materials::backdrop_blob());
        if (!inst_backdrop_) inst_backdrop_ = mat_backdrop_->createInstance();
        return inst_backdrop_;
    }
    f::MaterialInstance* ensure_skybox_mat() {
        if (!mat_skybox_) mat_skybox_ = load_mat_blob(materials::skybox_blob());
        if (!inst_skybox_) inst_skybox_ = mat_skybox_->createInstance();
        return inst_skybox_;
    }
    f::Material* ensure_flat_mat() {
        if (!mat_flat_) mat_flat_ = load_mat_blob(materials::flat_blob());
        return mat_flat_;
    }
    f::MaterialInstance* ensure_xray() {
        if (!mat_xray_) mat_xray_ = load_mat_blob(materials::xray_blob());
        if (!inst_xray_) inst_xray_ = mat_xray_->createInstance();
        return inst_xray_;
    }
    f::MaterialInstance* ensure_zebra() {
        if (!mat_zebra_) mat_zebra_ = load_mat_blob(materials::zebra_blob());
        if (!inst_zebra_) inst_zebra_ = mat_zebra_->createInstance();
        return inst_zebra_;
    }
    f::MaterialInstance* ensure_matcap() {
        if (!mat_matcap_) mat_matcap_ = load_mat_blob(materials::matcap_blob());
        if (!inst_matcap_) inst_matcap_ = mat_matcap_->createInstance();
        return inst_matcap_;
    }
    f::MaterialInstance* ensure_depth() {
        if (!mat_depth_) mat_depth_ = load_mat_blob(materials::depth_blob());
        if (!inst_depth_) inst_depth_ = mat_depth_->createInstance();
        return inst_depth_;
    }

    void destroy_builtin_materials() {
        drop_part_instances();
        auto kill_inst = [&](f::MaterialInstance*& inst) {
            if (inst) { engine_->destroy(inst); inst = nullptr; }
        };
        auto kill_mat = [&](f::Material*& mat) {
            if (mat) { engine_->destroy(mat); mat = nullptr; }
        };
        kill_inst(inst_clay_);
        kill_inst(inst_clay_wire_);
        kill_inst(inst_normals_);
        kill_inst(inst_toon_);
        kill_inst(inst_uv_checker_);
        kill_inst(inst_wireframe_);
        kill_inst(inst_shadow_catcher_);
        kill_inst(inst_floor_);
        kill_inst(inst_backdrop_);
        kill_inst(inst_skybox_);
        kill_inst(inst_xray_);
        kill_inst(inst_zebra_);
        kill_inst(inst_matcap_);
        kill_inst(inst_depth_);
        kill_mat(mat_clay_);
        kill_mat(mat_normals_);
        kill_mat(mat_toon_);
        kill_mat(mat_uv_checker_);
        kill_mat(mat_wireframe_);
        kill_mat(mat_shadow_catcher_);
        kill_mat(mat_floor_);
        kill_mat(mat_backdrop_);
        kill_mat(mat_skybox_);
        kill_mat(mat_flat_);
        kill_mat(mat_xray_);
        kill_mat(mat_zebra_);
        kill_mat(mat_matcap_);
        kill_mat(mat_depth_);
    }

    void drop_part_instances() {
        for (auto* inst : part_instances_) {
            if (inst) engine_->destroy(inst);
        }
        part_instances_.clear();
        part_instances_mode_ = Style::pbr;
    }

    void ensure_floor_mesh() {
        if (floor_entity_) return;
        using f::math::float2;
        using f::math::float4;
        auto& em = utils::EntityManager::get();
        static constexpr std::uint16_t quad_idx[6] = {0, 1, 2, 0, 2, 3};
        static constexpr float3 floor_pos[4] = {
            {-1.0f, 0.0f,  1.0f},
            { 1.0f, 0.0f,  1.0f},
            { 1.0f, 0.0f, -1.0f},
            {-1.0f, 0.0f, -1.0f},
        };
        static constexpr float2 floor_uv[4] = {
            {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
        };
        static constexpr float4 floor_quat[4] = {
            {-0.70710678f, 0.0f, 0.0f, 0.70710678f},
            {-0.70710678f, 0.0f, 0.0f, 0.70710678f},
            {-0.70710678f, 0.0f, 0.0f, 0.70710678f},
            {-0.70710678f, 0.0f, 0.0f, 0.70710678f},
        };
        floor_vb_ = f::VertexBuffer::Builder()
            .vertexCount(4).bufferCount(3)
            .attribute(f::VertexAttribute::POSITION, 0, f::VertexBuffer::AttributeType::FLOAT3)
            .attribute(f::VertexAttribute::UV0, 1, f::VertexBuffer::AttributeType::FLOAT2)
            .attribute(f::VertexAttribute::TANGENTS, 2, f::VertexBuffer::AttributeType::FLOAT4)
            .build(*engine_);
        floor_vb_->setBufferAt(*engine_, 0, f::VertexBuffer::BufferDescriptor(floor_pos, sizeof(floor_pos), nullptr));
        floor_vb_->setBufferAt(*engine_, 1, f::VertexBuffer::BufferDescriptor(floor_uv, sizeof(floor_uv), nullptr));
        floor_vb_->setBufferAt(*engine_, 2, f::VertexBuffer::BufferDescriptor(floor_quat, sizeof(floor_quat), nullptr));
        floor_ib_ = f::IndexBuffer::Builder()
            .indexCount(6).bufferType(f::IndexBuffer::IndexType::USHORT).build(*engine_);
        floor_ib_->setBuffer(*engine_, f::IndexBuffer::BufferDescriptor(quad_idx, sizeof(quad_idx), nullptr));
        floor_entity_ = em.create();
        f::RenderableManager::Builder(1)
            .boundingBox({{-1, -0.01f, -1}, {1, 0.01f, 1}})
            .geometry(0, f::RenderableManager::PrimitiveType::TRIANGLES, floor_vb_, floor_ib_, 0, 6)
            .priority(5)
            .culling(false)
            .castShadows(false)
            .receiveShadows(true)
            .build(*engine_, floor_entity_);
        engine_->getTransformManager().create(floor_entity_);
    }

    void ensure_backdrop_mesh() {
        if (backdrop_entity_) return;
        using f::math::float2;
        auto& em = utils::EntityManager::get();
        static constexpr std::uint16_t quad_idx[6] = {0, 1, 2, 0, 2, 3};
        static constexpr float2 floor_uv[4] = {
            {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
        };
        static constexpr float3 bg_pos[4] = {
            {-1.0f, -1.0f, 0.0f},
            { 1.0f, -1.0f, 0.0f},
            { 1.0f,  1.0f, 0.0f},
            {-1.0f,  1.0f, 0.0f},
        };
        backdrop_vb_ = f::VertexBuffer::Builder()
            .vertexCount(4).bufferCount(2)
            .attribute(f::VertexAttribute::POSITION, 0, f::VertexBuffer::AttributeType::FLOAT3)
            .attribute(f::VertexAttribute::UV0, 1, f::VertexBuffer::AttributeType::FLOAT2)
            .build(*engine_);
        backdrop_vb_->setBufferAt(*engine_, 0, f::VertexBuffer::BufferDescriptor(bg_pos, sizeof(bg_pos), nullptr));
        backdrop_vb_->setBufferAt(*engine_, 1, f::VertexBuffer::BufferDescriptor(floor_uv, sizeof(floor_uv), nullptr));
        backdrop_ib_ = f::IndexBuffer::Builder()
            .indexCount(6).bufferType(f::IndexBuffer::IndexType::USHORT).build(*engine_);
        backdrop_ib_->setBuffer(*engine_, f::IndexBuffer::BufferDescriptor(quad_idx, sizeof(quad_idx), nullptr));
        backdrop_entity_ = em.create();
        f::RenderableManager::Builder(1)
            .boundingBox({{-1, -1, -0.01f}, {1, 1, 0.01f}})
            .material(0, ensure_backdrop_mat())
            .geometry(0, f::RenderableManager::PrimitiveType::TRIANGLES, backdrop_vb_, backdrop_ib_, 0, 6)
            .priority(0)
            .culling(false)
            .castShadows(false)
            .receiveShadows(false)
            .build(*engine_, backdrop_entity_);
        engine_->getTransformManager().create(backdrop_entity_);
    }

    void destroy_stage_meshes() {
        auto& em = utils::EntityManager::get();
        if (floor_active_) { scene_->remove(floor_entity_); floor_active_ = false; }
        if (backdrop_active_) { scene_->remove(backdrop_entity_); backdrop_active_ = false; }
        if (floor_entity_) { engine_->destroy(floor_entity_); em.destroy(floor_entity_); floor_entity_ = {}; }
        if (backdrop_entity_) { engine_->destroy(backdrop_entity_); em.destroy(backdrop_entity_); backdrop_entity_ = {}; }
        if (floor_vb_) { engine_->destroy(floor_vb_); floor_vb_ = nullptr; }
        if (floor_ib_) { engine_->destroy(floor_ib_); floor_ib_ = nullptr; }
        if (backdrop_vb_) { engine_->destroy(backdrop_vb_); backdrop_vb_ = nullptr; }
        if (backdrop_ib_) { engine_->destroy(backdrop_ib_); backdrop_ib_ = nullptr; }
    }

    void drop_wireframes() {
        auto& em = utils::EntityManager::get();
        for (auto& wf : wireframes_) {
            if (scene_->hasEntity(wf.wire_entity)) scene_->remove(wf.wire_entity);
            if (wf.skin) prepared_->getInstance()->detachSkin(*wf.skin, wf.wire_entity);
            engine_->destroy(wf.wire_entity);
            em.destroy(wf.wire_entity);
            if (wf.vb) engine_->destroy(wf.vb);
            if (wf.ib) engine_->destroy(wf.ib);
        }
        wireframes_.clear();
        wireframes_built_ = false;
        wireframes_in_scene_ = false;
    }

    void ensure_wireframes() {
        if (wireframes_built_ || !source_ || !prepared_) return;
        wireframes_built_ = true;

        cgltf_options opts{};
        cgltf_data* parsed = nullptr;
        if (cgltf_parse(&opts, source_->bytes.data(), source_->bytes.size(), &parsed) != cgltf_result_success) return;
        std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
        for (std::size_t i = 0; i < data->buffers_count; ++i) {
            auto& buf = data->buffers[i];
            if (buf.data || !buf.uri) continue;
            const std::string decoded = detail::decode_json_string(buf.uri);
            if (decoded.starts_with("data:")) continue;
            if (auto it = source_->resources.find(decoded); it != source_->resources.end()) {
                buf.data = const_cast<std::uint8_t*>(it->second.data());
                buf.data_free_method = cgltf_data_free_method_none;
            }
        }
        if (cgltf_load_buffers(&opts, data.get(), nullptr) != cgltf_result_success) return;

        auto& em = utils::EntityManager::get();
        auto& tm = engine_->getTransformManager();

        for (std::size_t ni = 0; ni < data->nodes_count && ni < node_entities_.size(); ++ni) {
            const auto& node = data->nodes[ni];
            if (!node.mesh || !node_entities_[ni]) continue;

            const auto skin = node.skin ? std::optional<std::size_t>(node.skin - data->skins) : std::nullopt;
            std::vector<f::math::ushort4> bone_indices;
            std::vector<f::math::float4> bone_weights;
            std::vector<float3> positions;
            std::vector<std::uint32_t> line_indices;
            for (std::size_t p = 0; p < node.mesh->primitives_count; ++p) {
                const auto& prim = node.mesh->primitives[p];
                if (prim.has_draco_mesh_compression || prim.type != cgltf_primitive_type_triangles) continue;
                const cgltf_accessor* pos_acc = nullptr;
                for (std::size_t a = 0; a < prim.attributes_count; ++a) {
                    if (prim.attributes[a].type == cgltf_attribute_type_position) {
                        pos_acc = prim.attributes[a].data;
                        break;
                    }
                }
                if (!pos_acc || pos_acc->count == 0) continue;
                const auto base = static_cast<std::uint32_t>(positions.size());
                positions.reserve(positions.size() + pos_acc->count);
                for (std::size_t v = 0; v < pos_acc->count; ++v) {
                    float xyz[3]{};
                    cgltf_accessor_read_float(pos_acc, v, xyz, 3);
                    if (skin) {
                        const auto inf = influence(prim, v, node.skin->joints_count);
                        bone_indices.push_back(inf.indices);
                        bone_weights.push_back(inf.weights);
                    }
                    positions.push_back({xyz[0], xyz[1], xyz[2]});
                }
                const std::size_t idx_count = prim.indices ? prim.indices->count : pos_acc->count;
                std::unordered_set<std::uint64_t> seen_edges;
                seen_edges.reserve(idx_count);
                auto add_edge = [&](std::uint32_t a, std::uint32_t b) {
                    if (a == b) return;
                    const std::uint32_t lo = std::min(a, b), hi = std::max(a, b);
                    const std::uint64_t key = (static_cast<std::uint64_t>(lo) << 32) | hi;
                    if (seen_edges.insert(key).second) {
                        line_indices.push_back(base + lo);
                        line_indices.push_back(base + hi);
                    }
                };
                for (std::size_t t = 0; t + 2 < idx_count; t += 3) {
                    const auto i0 = static_cast<std::uint32_t>(prim.indices ? cgltf_accessor_read_index(prim.indices, t) : t);
                    const auto i1 = static_cast<std::uint32_t>(prim.indices ? cgltf_accessor_read_index(prim.indices, t + 1) : t + 1);
                    const auto i2 = static_cast<std::uint32_t>(prim.indices ? cgltf_accessor_read_index(prim.indices, t + 2) : t + 2);
                    if (i0 < pos_acc->count && i1 < pos_acc->count && i2 < pos_acc->count) {
                        add_edge(i0, i1);
                        add_edge(i1, i2);
                        add_edge(i2, i0);
                    }
                }
            }
            if (positions.empty() || line_indices.empty()) continue;

            auto* pos_heap = new std::vector<float3>(std::move(positions));
            auto* idx_heap = new std::vector<std::uint32_t>(std::move(line_indices));
            using Attr = f::VertexBuffer::AttributeType;
            f::VertexBuffer::Builder vertices;
            vertices.vertexCount(static_cast<std::uint32_t>(pos_heap->size()))
                .bufferCount(skin ? 3 : 1)
                .attribute(f::VertexAttribute::POSITION, 0, Attr::FLOAT3);
            if (skin) {
                vertices.attribute(f::VertexAttribute::BONE_INDICES, 1, Attr::USHORT4)
                    .attribute(f::VertexAttribute::BONE_WEIGHTS, 2, Attr::FLOAT4);
            }
            auto* vb = vertices.build(*engine_);
            if (skin) {
                auto* idx_bones = new std::vector<f::math::ushort4>(std::move(bone_indices));
                auto* wt_bones = new std::vector<f::math::float4>(std::move(bone_weights));
                vb->setBufferAt(*engine_, 1, f::VertexBuffer::BufferDescriptor(
                    idx_bones->data(), idx_bones->size() * sizeof(f::math::ushort4),
                    [](void*, std::size_t, void* u) { delete static_cast<std::vector<f::math::ushort4>*>(u); }, idx_bones));
                vb->setBufferAt(*engine_, 2, f::VertexBuffer::BufferDescriptor(
                    wt_bones->data(), wt_bones->size() * sizeof(f::math::float4),
                    [](void*, std::size_t, void* u) { delete static_cast<std::vector<f::math::float4>*>(u); }, wt_bones));
            }
            vb->setBufferAt(*engine_, 0, f::VertexBuffer::BufferDescriptor(
                pos_heap->data(), pos_heap->size() * sizeof(float3),
                [](void*, std::size_t, void* u) { delete static_cast<std::vector<float3>*>(u); }, pos_heap));
            f::IndexBuffer* ib = f::IndexBuffer::Builder()
                .indexCount(static_cast<std::uint32_t>(idx_heap->size()))
                .bufferType(f::IndexBuffer::IndexType::UINT)
                .build(*engine_);
            ib->setBuffer(*engine_, f::IndexBuffer::BufferDescriptor(
                idx_heap->data(), idx_heap->size() * sizeof(std::uint32_t),
                [](void*, std::size_t, void* u) { delete static_cast<std::vector<std::uint32_t>*>(u); }, idx_heap));

            const utils::Entity we = em.create();
            f::RenderableManager::Builder lines(1);
            if (skin) lines.skinning(node.skin->joints_count);
            lines.material(0, ensure_wireframe())
                .geometry(0, f::RenderableManager::PrimitiveType::LINES, vb, ib)
                .culling(false)
                .castShadows(false)
                .receiveShadows(false)
                .build(*engine_, we);
            tm.create(we, tm.getInstance(node_entities_[ni]));
            if (skin) prepared_->getInstance()->attachSkin(*skin, we);
            wireframes_.push_back({node_entities_[ni], we, vb, ib, skin});
        }
        if (!skins_.empty()) prepared_->getInstance()->getAnimator()->updateBoneMatrices();
    }

    void apply_style(const StyleOptions& style, const Lighting& lighting, std::optional<std::size_t> variant,
                     const CameraFrame& cam) {
        auto& rm = engine_->getRenderableManager();

        const bool want_wire = (style.style == Style::wireframe || style.style == Style::clay_wire);
        const bool hide_mesh = (style.style == Style::wireframe);

        if (want_wire) {
            const Color wc = style.wire_color.value_or(
                style.style == Style::wireframe
                    ? Color{0.72f, 0.86f, 0.98f, 1.0f}
                    : Color{0.08f, 0.10f, 0.13f, 0.92f});
            ensure_wireframe()->setParameter("color", f::RgbaType::sRGB,
                f::math::float4{wc[0], wc[1], wc[2], wc[3]});
            ensure_wireframes();
        }

        if (hide_mesh && !mesh_hidden_for_wire_) {
            if (!active_entities_.empty()) scene_->removeEntities(active_entities_.data(), active_entities_.size());
            mesh_hidden_for_wire_ = true;
        } else if (!hide_mesh && mesh_hidden_for_wire_) {
            if (!active_entities_.empty()) scene_->addEntities(active_entities_.data(), active_entities_.size());
            mesh_hidden_for_wire_ = false;
        }

        if (want_wire) {
            std::unordered_set<std::uint32_t> active_ids;
            active_ids.reserve(active_entities_.size());
            for (const auto e : active_entities_) active_ids.insert(e.getId());
            for (const auto& wf : wireframes_) {
                const bool show = active_ids.contains(wf.parent_node.getId());
                const bool in_scene = scene_->hasEntity(wf.wire_entity);
                if (show && !in_scene) scene_->addEntity(wf.wire_entity);
                else if (!show && in_scene) scene_->remove(wf.wire_entity);
            }
            wireframes_in_scene_ = true;
        } else if (wireframes_in_scene_) {
            for (const auto& wf : wireframes_) {
                if (scene_->hasEntity(wf.wire_entity)) scene_->remove(wf.wire_entity);
            }
            wireframes_in_scene_ = false;
        }

        if (style.style == Style::pbr) {
            if (active_style_ == Style::pbr) return;
            active_style_ = Style::pbr;
            for (const auto& entry : default_materials_) {
                const auto ri = rm.getInstance(entry.entity);
                if (ri.isValid() && entry.material) rm.setMaterialInstanceAt(ri, entry.primitive, entry.material);
            }
            if (variant) prepared_->getInstance()->applyMaterialVariant(*variant);
            return;
        }
        if (style.style == Style::wireframe) {
            active_style_ = Style::wireframe;
            return;
        }
        if (style.style == Style::parts || style.style == Style::part_id) {
            const bool shaded = (style.style == Style::parts);
            const std::size_t num_parts = std::max<std::size_t>(1, part_count_);
            const bool rebuild = (part_instances_.size() != num_parts || part_instances_mode_ != style.style);
            std::vector<f::MaterialInstance*> old_instances;
            if (rebuild) {
                old_instances = std::move(part_instances_);
                part_instances_.clear();
                part_instances_.reserve(num_parts);
                if (shaded) ensure_clay();
                f::Material* base_mat = shaded ? mat_clay_ : ensure_flat_mat();
                for (std::size_t pid = 0; pid < num_parts; ++pid) {
                    f::MaterialInstance* inst = base_mat->createInstance();
                    const auto rgb = part_color(pid, shaded);
                    inst->setParameter("baseColor", shaded ? f::RgbType::sRGB : f::RgbType::LINEAR,
                        float3{rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f});
                    if (shaded) {
                        inst->setParameter("roughness", std::clamp(style.roughness, 0.04f, 1.0f));
                        inst->setParameter("metallic", 0.0f);
                        inst->setParameter("reflectance", 0.45f);
                    }
                    part_instances_.push_back(inst);
                }
                part_instances_mode_ = style.style;
            } else if (shaded) {
                for (auto* inst : part_instances_) {
                    inst->setParameter("roughness", std::clamp(style.roughness, 0.04f, 1.0f));
                }
            }
            if (rebuild || active_style_ != style.style) {
                active_style_ = style.style;
                for (const auto& entry : default_materials_) {
                    const auto ri = rm.getInstance(entry.entity);
                    if (!ri.isValid()) continue;
                    const auto it = entity_part_index_.find(entry.entity.getId());
                    const std::size_t pid = (it != entity_part_index_.end() && it->second < part_instances_.size())
                        ? it->second : 0;
                    rm.setMaterialInstanceAt(ri, entry.primitive, part_instances_[pid]);
                }
            }
            for (auto* inst : old_instances) {
                if (inst) engine_->destroy(inst);
            }
            return;
        }

        // Lazily load and update parameters ONLY for the active override style.
        f::MaterialInstance* override_inst = nullptr;
        if (style.style == Style::clay) {
            override_inst = ensure_clay();
            override_inst->setParameter("baseColor", f::RgbType::sRGB, float3{style.base_color[0], style.base_color[1], style.base_color[2]});
            override_inst->setParameter("roughness", std::clamp(style.roughness, 0.04f, 1.0f));
            override_inst->setParameter("metallic", std::clamp(style.metallic, 0.0f, 1.0f));
            override_inst->setParameter("reflectance", 0.45f);
        } else if (style.style == Style::clay_wire) {
            override_inst = ensure_clay_wire();
            override_inst->setParameter("baseColor", f::RgbType::sRGB, float3{style.base_color[0], style.base_color[1], style.base_color[2]});
            override_inst->setParameter("roughness", std::clamp(style.roughness, 0.04f, 1.0f));
            override_inst->setParameter("metallic", std::clamp(style.metallic, 0.0f, 1.0f));
            override_inst->setParameter("reflectance", 0.45f);
        } else if (style.style == Style::normals) {
            override_inst = ensure_normals();
        } else if (style.style == Style::toon) {
            override_inst = ensure_toon();
            float3 toon_dir{0.55f, 0.72f, 0.42f};
            if (!lighting.lights.empty()) {
                const auto& d = lighting.lights[0].direction;
                toon_dir = normalize(float3{-static_cast<float>(d[0]), -static_cast<float>(d[1]), -static_cast<float>(d[2])});
            }
            override_inst->setParameter("baseColor", f::RgbType::sRGB, float3{style.base_color[0], style.base_color[1], style.base_color[2]});
            override_inst->setParameter("rimColor", f::RgbType::sRGB, float3{style.rim_color[0], style.rim_color[1], style.rim_color[2]});
            override_inst->setParameter("lightDir", toon_dir);
        } else if (style.style == Style::uv_checker) {
            override_inst = ensure_uv_checker();
        } else if (style.style == Style::xray) {
            override_inst = ensure_xray();
            override_inst->setParameter("baseColor", f::RgbType::sRGB, float3{0.07f, 0.11f, 0.16f});
            override_inst->setParameter("rimColor", f::RgbType::sRGB, float3{0.24f, 0.34f, 0.44f});
        } else if (style.style == Style::zebra) {
            override_inst = ensure_zebra();
            override_inst->setParameter("frequency", 14.0f);
        } else if (style.style == Style::matcap) {
            override_inst = ensure_matcap();
            override_inst->setParameter("baseColor", f::RgbType::sRGB, float3{0.72f, 0.34f, 0.26f});
            override_inst->setParameter("camRight", float3{static_cast<float>(cam.right.x), static_cast<float>(cam.right.y), static_cast<float>(cam.right.z)});
            override_inst->setParameter("camUp", float3{static_cast<float>(cam.up.x), static_cast<float>(cam.up.y), static_cast<float>(cam.up.z)});
        } else if (uses_z_buffer(style.style)) {
            override_inst = ensure_depth();
            override_inst->setParameter("camFwd", float3{static_cast<float>(cam.forward.x), static_cast<float>(cam.forward.y), static_cast<float>(cam.forward.z)});
            override_inst->setParameter("nearFar", f::math::float2{static_cast<float>(cam.near_plane), static_cast<float>(cam.far_plane)});
        } else {
            override_inst = ensure_clay();
        }

        if (active_style_ == style.style) return;
        active_style_ = style.style;

        for (const auto& entry : default_materials_) {
            const auto ri = rm.getInstance(entry.entity);
            if (ri.isValid()) rm.setMaterialInstanceAt(ri, entry.primitive, override_inst);
        }
    }

    void ensure_floor_albedo(const std::filesystem::path& path) {
        if (path.empty()) {
            if (floor_albedo_tex_) {
                f::TextureSampler rep_lin(f::TextureSampler::MinFilter::LINEAR, f::TextureSampler::MagFilter::LINEAR,
                                          f::TextureSampler::WrapMode::REPEAT);
                inst_floor_->setParameter("albedoMap", dummy_white_tex_, rep_lin);
                engine_->destroy(floor_albedo_tex_);
                floor_albedo_tex_ = nullptr;
                floor_albedo_path_.clear();
                floor_albedo_stamp_ = {};
            }
            return;
        }
        const auto stamp = detail::stamp_file(path);
        if (floor_albedo_tex_ && floor_albedo_path_ == path && floor_albedo_stamp_ == stamp) return;
        const auto bytes = detail::read_file(path);
        int w = 0, h = 0, comp = 0;
        std::vector<std::uint8_t> rgba;
        if (bytes.size() >= 12 && std::memcmp(bytes.data(), "RIFF", 4) == 0 && std::memcmp(bytes.data() + 8, "WEBP", 4) == 0) {
            std::uint8_t* decoded = WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
            if (!decoded || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
                if (decoded) WebPFree(decoded);
                throw std::runtime_error("could not decode floor texture " + path.string());
            }
            rgba.assign(decoded, decoded + static_cast<std::size_t>(w) * h * 4);
            WebPFree(decoded);
        } else {
            unsigned char* decoded = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
            if (!decoded || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
                if (decoded) stbi_image_free(decoded);
                throw std::runtime_error("could not decode floor texture " + path.string());
            }
            rgba.assign(decoded, decoded + static_cast<std::size_t>(w) * h * 4);
            stbi_image_free(decoded);
        }
        auto* heap_px = new std::vector<std::uint8_t>(std::move(rgba));
        f::Texture* next = f::Texture::Builder()
            .width(static_cast<std::uint32_t>(w))
            .height(static_cast<std::uint32_t>(h))
            .levels(0xff)
            .format(f::Texture::InternalFormat::SRGB8_A8)
            .sampler(f::Texture::Sampler::SAMPLER_2D)
            .usage(f::Texture::Usage::DEFAULT | f::Texture::Usage::GEN_MIPMAPPABLE)
            .build(*engine_);
        next->setImage(*engine_, 0, f::Texture::PixelBufferDescriptor(
            heap_px->data(), heap_px->size(), f::Texture::Format::RGBA, f::Texture::Type::UBYTE,
            [](void*, std::size_t, void* user) { delete static_cast<std::vector<std::uint8_t>*>(user); }, heap_px));
        next->generateMipmaps(*engine_);
        f::TextureSampler rep_mip(f::TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR,
                                  f::TextureSampler::MagFilter::LINEAR, f::TextureSampler::WrapMode::REPEAT);
        rep_mip.setAnisotropy(8.0f);
        ensure_floor_mat()->setParameter("albedoMap", next, rep_mip);
        if (floor_albedo_tex_) engine_->destroy(floor_albedo_tex_);
        floor_albedo_tex_ = next;
        floor_albedo_path_ = path;
        floor_albedo_stamp_ = stamp;
    }

    void render_floor_reflection(const CameraFrame& cam, double floor_y, Size main_size,
                                 float roughness, const PostProcess& post, Style style) {
        const std::uint32_t rw = std::clamp<std::uint32_t>(main_size.width / 2, 128u, 512u);
        const std::uint32_t rh = std::clamp<std::uint32_t>(
            static_cast<std::uint32_t>(std::lround(static_cast<double>(rw) / cam.aspect)), 64u, 512u);
        if (!refl_swap_ || refl_size_.width != rw || refl_size_.height != rh) {
            if (refl_swap_) engine_->destroy(refl_swap_);
            refl_swap_ = engine_->createSwapChain(rw, rh, f::SwapChain::CONFIG_READABLE | f::SwapChain::CONFIG_TRANSPARENT);
            if (refl_tex_) engine_->destroy(refl_tex_);
            refl_tex_ = f::Texture::Builder()
                .width(rw).height(rh).levels(1)
                .format(f::Texture::InternalFormat::SRGB8_A8)
                .sampler(f::Texture::Sampler::SAMPLER_2D)
                .build(*engine_);
            refl_size_ = {rw, rh};
        }

        // Hide floor, 2D backdrop, and skybox so only the reflected asset + optional 3D studio wall render.
        const bool had_floor = floor_active_;
        const bool had_backdrop = backdrop_active_;
        if (floor_active_) { scene_->remove(floor_entity_); floor_active_ = false; }
        if (backdrop_active_) { scene_->remove(backdrop_entity_); backdrop_active_ = false; }
        scene_->setSkybox(nullptr);

        // Use PBR-neutral with neutral contrast in the reflection pass to avoid double-AgX midtone crush.
        PostProcess refl_post = post;
        refl_post.tone_mapper = ToneMapper::pbr_neutral;
        refl_post.contrast = 1.0f;
        refl_post.exposure = post.exposure + 0.14f;
        refl_post.msaa = 1;
        refl_post.ssao = false;
        refl_post.bloom = false;
        refl_post.vignette = false;
        refl_post.dof = false;
        configure_post(refl_post, style, 1.0, true, refl_size_, cam.perspective);
        view_->setViewport({0, 0, rw, rh});
        view_->setBlendMode(f::BlendMode::TRANSLUCENT);
        renderer_->setClearOptions({.clearColor = {0.0f, 0.0f, 0.0f, 0.0f}, .clear = true});

        // Mirror camera across horizontal plane y = floor_y.
        const double3 mp{cam.position.x, 2.0 * floor_y - cam.position.y, cam.position.z};
        const double3 mt{cam.target.x, 2.0 * floor_y - cam.target.y, cam.target.z};
        const double3 mu{-cam.up_hint.x, cam.up_hint.y, -cam.up_hint.z};
        camera_->lookAt(mp, mt, mu);
        if (cam.perspective) {
            camera_->setProjection(cam.fov_rad * 180.0 / std::numbers::pi, cam.aspect, cam.near_plane, cam.far_plane);
        } else {
            const double half = cam.ortho_half_h;
            camera_->setProjection(f::Camera::Projection::ORTHO, -half * cam.aspect, half * cam.aspect,
                                   -half, half, cam.near_plane, cam.far_plane);
        }
        const float refl_dist = static_cast<float>(std::max(0.05, length(mp - mt)));
        view_->setDynamicLightingOptions(
            std::max(0.01f, refl_dist * 0.15f),
            std::max(refl_dist * 6.0f, static_cast<float>(cam.far_plane)));

        auto pixels = std::make_unique<std::vector<std::uint8_t>>(static_cast<std::size_t>(rw) * rh * 4);
        renderer_->beginFrame(refl_swap_);
        renderer_->render(view_);
        renderer_->readPixels(0, 0, rw, rh,
            f::backend::PixelBufferDescriptor(pixels->data(), pixels->size(),
                f::backend::PixelDataFormat::RGBA, f::backend::PixelDataType::UBYTE));
        renderer_->endFrame();
        engine_->flushAndWait();

        // Contact-distance progressive blur & smooth satin exponential falloff:
        // Crisp right at the floor contact seam, smoothly softening downward toward the foreground.
        const int r_far = std::clamp(
            static_cast<int>(std::lround(roughness * (static_cast<float>(std::min(rw, rh)) / 14.0f))), 3, 22);
        const int r_near = std::max(1, r_far / 5);
        refl_sharp_.assign(pixels->begin(), pixels->end());
        refl_soft_.assign(pixels->begin(), pixels->end());
        blur_premul_rgba(refl_sharp_, rw, rh, r_near);
        blur_premul_rgba(refl_soft_, rw, rh, r_far);

        // In top-down mirrored pixels, largest row index y with alpha > 20 is the floor contact edge.
        const int scan_top = static_cast<int>(rh) - 1;
        refl_contact_y_.assign(rw, -1);
        const std::uint8_t* px_data = pixels->data();
        for (std::uint32_t x = 0; x < rw; ++x) {
            for (int y = scan_top; y >= 0; --y) {
                if (px_data[(static_cast<std::size_t>(y) * rw + x) * 4 + 3] > 20) {
                    refl_contact_y_[x] = y;
                    break;
                }
            }
        }
        // Smooth contact envelope horizontally so silhouette jumps do not create vertical seams.
        refl_smooth_contact_.resize(rw);
        for (std::uint32_t x = 0; x < rw; ++x) {
            int max_y = -1;
            const int x0 = std::max(0, static_cast<int>(x) - 10);
            const int x1 = std::min(static_cast<int>(rw) - 1, static_cast<int>(x) + 10);
            for (int k = x0; k <= x1; ++k) max_y = std::max(max_y, refl_contact_y_[k]);
            refl_smooth_contact_[x] = max_y >= 0 ? static_cast<float>(max_y) : static_cast<float>(scan_top) * 0.5f;
        }
        static const auto exp_lut = [] {
            std::array<float, 513> t{};
            for (std::size_t i = 0; i < t.size(); ++i) {
                const float x = static_cast<float>(i) * (4.0f / 512.0f);
                t[i] = std::exp(-x * 1.18f);
            }
            return t;
        }();
        const float inv_falloff = 1.0f / std::max(28.0f, static_cast<float>(rh) * (0.34f + (1.0f - roughness) * 0.34f));
        std::uint8_t* dst_px = pixels->data();
        const std::uint8_t* sh_px = refl_sharp_.data();
        const std::uint8_t* sf_px = refl_soft_.data();
        for (std::uint32_t y = 0; y < rh; ++y) {
            const float yf = static_cast<float>(y);
            const std::size_t row_off = static_cast<std::size_t>(y) * rw * 4;
            for (std::uint32_t x = 0; x < rw; ++x) {
                const float d = std::max(0.0f, refl_smooth_contact_[x] - yf);
                const float t = d * inv_falloff;
                const float blur_mix = t < 0.8f ? (t * 1.25f) : 1.0f;
                const float one_minus_mix = 1.0f - blur_mix;
                const float atten = t < 4.0f
                    ? exp_lut[static_cast<std::size_t>(t * 128.0f + 0.5f)]
                    : std::exp(-t * 1.18f);
                const float w_sharp = one_minus_mix * atten;
                const float w_soft = blur_mix * atten;
                const std::size_t idx = row_off + static_cast<std::size_t>(x) * 4;
                for (int c = 0; c < 4; ++c) {
                    const float v = static_cast<float>(sh_px[idx + c]) * w_sharp
                                  + static_cast<float>(sf_px[idx + c]) * w_soft + 0.5f;
                    dst_px[idx + c] = static_cast<std::uint8_t>(v >= 255.0f ? 255 : (v <= 0.0f ? 0 : static_cast<int>(v)));
                }
            }
        }

        auto* raw_px = pixels.get();
        refl_tex_->setImage(*engine_, 0, f::Texture::PixelBufferDescriptor(
            raw_px->data(), raw_px->size(), f::Texture::Format::RGBA, f::Texture::Type::UBYTE,
            [](void*, std::size_t, void* user) { delete static_cast<std::vector<std::uint8_t>*>(user); },
            pixels.release()));
        f::TextureSampler clamp_lin(f::TextureSampler::MinFilter::LINEAR, f::TextureSampler::MagFilter::LINEAR,
                                    f::TextureSampler::WrapMode::CLAMP_TO_EDGE);
        ensure_floor_mat()->setParameter("reflectionMap", refl_tex_, clamp_lin);

        if (had_floor) { scene_->addEntity(floor_entity_); floor_active_ = true; }
        if (had_backdrop) { scene_->addEntity(backdrop_entity_); backdrop_active_ = true; }
    }

    void configure_floor(const Floor& floor, const f::Aabb& bounds, double radius, Style style, float refl_strength) {
        const bool show = floor.mode != FloorMode::none && !data_style(style) && style != Style::wireframe;
        if (!show) {
            if (floor_active_) { scene_->remove(floor_entity_); floor_active_ = false; }
            return;
        }
        ensure_floor_mesh();
        auto& rm = engine_->getRenderableManager();
        const auto ri = rm.getInstance(floor_entity_);
        if (floor.mode == FloorMode::shadow_catcher) {
            auto* sc = ensure_shadow_catcher();
            sc->setParameter("opacity", floor.shadow_opacity);
            rm.setMaterialInstanceAt(ri, 0, sc);
        } else {
            auto* fm = ensure_floor_mat();
            ensure_floor_albedo(floor.texture);
            const float rough = floor.mode == FloorMode::matte ? std::max(floor.roughness, 0.72f)
                              : (floor.mode == FloorMode::glossy ? std::min(floor.roughness, 0.24f) : floor.roughness);
            const float cc = floor.clear_coat;
            const float cc_rough = std::max(0.08f, rough * 0.68f);
            fm->setParameter("baseColor", f::RgbType::sRGB, float3{floor.color[0], floor.color[1], floor.color[2]});
            fm->setParameter("roughness", std::clamp(rough, 0.04f, 1.0f));
            fm->setParameter("metallic", (floor.mode == FloorMode::satin || floor.mode == FloorMode::glossy) ? 0.06f : 0.0f);
            fm->setParameter("clearCoat", std::clamp(cc, 0.0f, 1.0f));
            fm->setParameter("clearCoatRoughness", cc_rough);
            fm->setParameter("reflectionStrength", std::clamp(refl_strength, 0.0f, 1.0f));
            fm->setParameter("useAlbedoMap", floor.texture.empty() ? 0 : 1);
            fm->setParameter("uvRepeat", floor.texture_repeat);
            const auto& col = floor.strip_color;
            const auto& rect = floor.strip_rect;
            fm->setParameter("stripColor", float3{col[0], col[1], col[2]});
            fm->setParameter("stripRect", f::math::float4{rect[0],rect[1],rect[2],rect[3]} / floor.scale);
            if (refl_strength <= 0.001f) {
                f::TextureSampler clamp_lin(f::TextureSampler::MinFilter::LINEAR, f::TextureSampler::MagFilter::LINEAR,
                                            f::TextureSampler::WrapMode::CLAMP_TO_EDGE);
                fm->setParameter("reflectionMap", dummy_refl_tex_, clamp_lin);
            }
            rm.setMaterialInstanceAt(ri, 0, fm);
        }
        const float s = static_cast<float>(radius * floor.scale);
        const float y = bounds.min.y - static_cast<float>(radius * 0.002);
        const float cx = (bounds.min.x + bounds.max.x) * 0.5f;
        const float cz = (bounds.min.z + bounds.max.z) * 0.5f;
        auto& tm = engine_->getTransformManager();
        tm.setTransform(tm.getInstance(floor_entity_), mat4f::translation(float3{cx, y, cz}) * mat4f::scaling(float3{s, 1.0f, s}));
        if (!floor_active_) { scene_->addEntity(floor_entity_); floor_active_ = true; }
    }

    void configure_backdrop(const Backdrop& backdrop, const Lighting& lighting, bool transparent, Style style) {
        if (transparent || data_style(style) ||
            backdrop.mode == BackdropMode::solid) {
            scene_->setSkybox(nullptr);
            backdrop_is_skybox_ = false;
            if (backdrop_active_) { scene_->remove(backdrop_entity_); backdrop_active_ = false; }
            return;
        }
        if (backdrop.mode == BackdropMode::environment) {
            const float rot_mod = std::fmod(lighting.indirect_rotation_degrees, 360.0f);
            f::Texture* cube = active_env_
                ? (active_env_->skybox_cubemap ? active_env_->skybox_cubemap : active_env_->reflections)
                : nullptr;
            if (cube && std::abs(rot_mod) > 1e-4f) {
                scene_->setSkybox(nullptr);
                ensure_backdrop_mesh();
                auto* sm = ensure_skybox_mat();
                auto& rm = engine_->getRenderableManager();
                rm.setMaterialInstanceAt(rm.getInstance(backdrop_entity_), 0, sm);
                f::TextureSampler cube_sampler(f::TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR,
                                               f::TextureSampler::MagFilter::LINEAR,
                                               f::TextureSampler::WrapMode::CLAMP_TO_EDGE);
                sm->setParameter("envMap", cube, cube_sampler);
                backdrop_is_skybox_ = true;
                skybox_rotation_deg_ = lighting.indirect_rotation_degrees;
                skybox_intensity_ = lighting.indirect_intensity;
                if (!backdrop_active_) { scene_->addEntity(backdrop_entity_); backdrop_active_ = true; }
                return;
            }
            backdrop_is_skybox_ = false;
            if (backdrop_active_) { scene_->remove(backdrop_entity_); backdrop_active_ = false; }
            scene_->setSkybox(active_env_ ? active_env_->skybox : nullptr);
            return;
        }
        scene_->setSkybox(nullptr);
        ensure_backdrop_mesh();
        auto* bm = ensure_backdrop_mat();
        if (backdrop_is_skybox_) {
            auto& rm = engine_->getRenderableManager();
            rm.setMaterialInstanceAt(rm.getInstance(backdrop_entity_), 0, bm);
            backdrop_is_skybox_ = false;
        }
        bm->setParameter("colorA", f::RgbType::sRGB,
            float3{backdrop.top_or_center[0], backdrop.top_or_center[1], backdrop.top_or_center[2]});
        bm->setParameter("colorB", f::RgbType::sRGB,
            float3{backdrop.bottom_or_edge[0], backdrop.bottom_or_edge[1], backdrop.bottom_or_edge[2]});
        const int bmode = backdrop.mode == BackdropMode::radial ? 1
                        : (backdrop.mode == BackdropMode::smoke ? 3
                        : (backdrop.mode == BackdropMode::slit ? 4 : 2));
        bm->setParameter("mode", bmode);
        bm->setParameter("falloff", backdrop.falloff);
        if (!backdrop_active_) { scene_->addEntity(backdrop_entity_); backdrop_active_ = true; }
    }

    void update_backdrop_transform(const CameraFrame& cam) {
        const double d = 0.5 * (cam.near_plane + cam.far_plane);
        const double half_h = (cam.perspective ? d * std::tan(cam.fov_rad * 0.5) : cam.ortho_half_h) * 1.04;
        const double half_w = half_h * cam.aspect;
        const double3 center = cam.position + cam.forward * d;
        const float3 rx{static_cast<float>(cam.right.x * half_w), static_cast<float>(cam.right.y * half_w), static_cast<float>(cam.right.z * half_w)};
        const float3 uy{static_cast<float>(cam.up.x * half_h), static_cast<float>(cam.up.y * half_h), static_cast<float>(cam.up.z * half_h)};
        const float3 bz{static_cast<float>(-cam.forward.x), static_cast<float>(-cam.forward.y), static_cast<float>(-cam.forward.z)};
        const float3 tr{static_cast<float>(center.x), static_cast<float>(center.y), static_cast<float>(center.z)};
        const mat4f m(
            f::math::float4{rx.x, rx.y, rx.z, 0.0f},
            f::math::float4{uy.x, uy.y, uy.z, 0.0f},
            f::math::float4{bz.x, bz.y, bz.z, 0.0f},
            f::math::float4{tr.x, tr.y, tr.z, 1.0f});
        auto& tm = engine_->getTransformManager();
        tm.setTransform(tm.getInstance(backdrop_entity_), m);
        if (backdrop_is_skybox_ && inst_skybox_) {
            const double tan_h = cam.perspective ? std::tan(cam.fov_rad * 0.5) : std::tan(radians(17.5));
            const double tan_w = tan_h * cam.aspect;
            const float3 cf{static_cast<float>(cam.forward.x), static_cast<float>(cam.forward.y), static_cast<float>(cam.forward.z)};
            const float3 cr{static_cast<float>(cam.right.x * tan_w), static_cast<float>(cam.right.y * tan_w), static_cast<float>(cam.right.z * tan_w)};
            const float3 cu{static_cast<float>(cam.up.x * tan_h), static_cast<float>(cam.up.y * tan_h), static_cast<float>(cam.up.z * tan_h)};
            const float theta = static_cast<float>(radians(skybox_rotation_deg_));
            inst_skybox_->setParameter("camFwd", cf);
            inst_skybox_->setParameter("camRight", cr);
            inst_skybox_->setParameter("camUp", cu);
            inst_skybox_->setParameter("rotSinCos", f::math::float2{std::cos(theta), std::sin(theta)});
            // Filament default camera exposure is 1 / (1.2 * 2^EV100) = 1 / 38400 (f/16, 1/125s, ISO 100).
            inst_skybox_->setParameter("intensityScale", skybox_intensity_ / 38400.0f);
        }
    }

    void configure_post(const PostProcess& post, Style style, double asset_radius, bool transparent, Size size, bool perspective) {
        const std::uint32_t max_edge = std::max(size.width, size.height);
        const bool high_res = max_edge > 4096;
        const bool exact_output = data_style(style);
        view_->setPostProcessingEnabled(!exact_output);

        const ToneMapper effective_tm = post.tone_mapper;
        const float effective_exp = post.exposure;
        const float effective_con = post.contrast;
        const float effective_sat = post.saturation;
        const bool is_default_grading = (effective_tm == ToneMapper::aces &&
            effective_exp == 0.0f && effective_con == 1.0f && effective_sat == 1.0f);

        // Post-processing is bypassed for data. Keep a small LRU of ColorGrading LUTs
        // resident so reflective floor passes and preset switches never rebuild 3D LUTs.
        if (exact_output || is_default_grading) {
            view_->setColorGrading(nullptr);
        } else {
            f::ColorGrading* found_cg = nullptr;
            for (auto it = color_grading_cache_.begin(); it != color_grading_cache_.end(); ++it) {
                if (it->tm == effective_tm && it->exp == effective_exp &&
                    it->con == effective_con && it->sat == effective_sat) {
                    auto entry = *it;
                    color_grading_cache_.erase(it);
                    color_grading_cache_.push_back(entry);
                    found_cg = entry.grading;
                    break;
                }
            }
            if (!found_cg) {
                std::unique_ptr<f::ToneMapper> mapper;
                switch (effective_tm) {
                    case ToneMapper::agx: mapper = std::make_unique<f::AgxToneMapper>(); break;
                    case ToneMapper::pbr_neutral: mapper = std::make_unique<f::PBRNeutralToneMapper>(); break;
                    case ToneMapper::linear: mapper = std::make_unique<f::LinearToneMapper>(); break;
                    case ToneMapper::aces:
                    default: mapper = std::make_unique<f::ACESToneMapper>(); break;
                }
                found_cg = f::ColorGrading::Builder()
                    .toneMapper(mapper.get())
                    .exposure(effective_exp)
                    .contrast(effective_con)
                    .saturation(effective_sat)
                    .build(*engine_);
                color_grading_cache_.push_back({effective_tm, effective_exp, effective_con, effective_sat, found_cg});
                constexpr std::size_t kMaxCachedColorGradings = 6;
                while (color_grading_cache_.size() > kMaxCachedColorGradings) {
                    if (color_grading_cache_.front().grading) engine_->destroy(color_grading_cache_.front().grading);
                    color_grading_cache_.erase(color_grading_cache_.begin());
                }
            }
            view_->setColorGrading(found_cg);
        }

        // Diagnostic channels must reach readback without filtering or color conversion.
        const std::uint8_t effective_msaa = (high_res || exact_output) ? 1u : post.msaa;
        f::View::MultiSampleAntiAliasingOptions msaa_opts;
        msaa_opts.enabled = effective_msaa > 1;
        msaa_opts.sampleCount = effective_msaa > 1 ? effective_msaa : 1;
        msaa_opts.customResolve = effective_msaa > 1;
        view_->setMultiSampleAntiAliasingOptions(msaa_opts);
        view_->setAntiAliasing((exact_output || effective_msaa >= 4) ? f::View::AntiAliasing::NONE : f::View::AntiAliasing::FXAA);
        view_->setDithering((transparent || exact_output) ? f::View::Dithering::NONE : f::View::Dithering::TEMPORAL);

        f::View::AmbientOcclusionOptions ao;
        // GTAO reconstructs view-space depth using perspective projection.
        // On orthographic scans this produces severe false occlusion and speckles.
        ao.enabled = post.ssao && perspective && !exact_output && style != Style::wireframe;
        if (ao.enabled) {
            ao.aoType = f::View::AmbientOcclusionOptions::AmbientOcclusionType::GTAO;
            ao.radius = static_cast<float>(std::clamp(asset_radius * post.ssao_radius, 0.005, 10.0));
            ao.intensity = post.ssao_intensity;
            ao.power = 1.25f;
            // Half-resolution GTAO with HIGH bilateral upsampling gives 3-4x faster
            // AO with smooth edges and no dark clearcoat artifacts.
            ao.resolution = 0.5f;
            ao.quality = f::View::QualityLevel::MEDIUM;
            ao.lowPassFilter = f::View::QualityLevel::HIGH;
            ao.upsampling = f::View::QualityLevel::HIGH;
        }
        view_->setAmbientOcclusionOptions(ao);

        f::View::BloomOptions bloom;
        bloom.enabled = post.bloom && !transparent && !exact_output && style != Style::wireframe;
        if (bloom.enabled) {
            bloom.strength = post.bloom_strength;
            bloom.threshold = true;
            bloom.levels = 5;
        }
        view_->setBloomOptions(bloom);

        f::View::VignetteOptions vig;
        vig.enabled = post.vignette && !transparent && !exact_output;
        if (vig.enabled) {
            vig.midPoint = std::clamp(1.0f - post.vignette_strength * 0.65f, 0.25f, 0.9f);
            vig.feather = 0.65f;
            vig.roundness = 0.55f;
        }
        view_->setVignetteOptions(vig);

        f::View::DepthOfFieldOptions dof;
        dof.enabled = post.dof && !transparent && !high_res && !exact_output && style != Style::wireframe;
        if (dof.enabled) {
            dof.cocScale = post.dof_strength;
            dof.maxApertureDiameter = 0.014f;
            dof.filter = f::View::DepthOfFieldOptions::Filter::MEDIAN;
            dof.nativeResolution = true;
        }
        view_->setDepthOfFieldOptions(dof);
    }

    void drop_direct_lights() {
        auto& entities = utils::EntityManager::get();
        for (const auto entity : direct_lights_) {
            scene_->remove(entity);
            engine_->destroy(entity);
            entities.destroy(entity);
        }
        direct_lights_.clear();
        lights_configured_ = false;
    }

    void drop_prepared() {
        if (!prepared_) return;
        drop_wireframes();
        if (!active_entities_.empty() && !mesh_hidden_for_wire_) {
            scene_->removeEntities(active_entities_.data(), active_entities_.size());
        }
        active_entities_.clear();
        mesh_hidden_for_wire_ = false;
        active_style_ = Style::pbr;
        loader_->destroyAsset(prepared_);
        prepared_ = nullptr;
        drop_part_instances();
        source_.reset();
        rest_transforms_.clear();
        rest_morphs_.clear();
        default_materials_.clear();
        skins_.clear();
        morph_hulls_.clear();
        weight_tracks_.clear();
        clip_keyframes_.clear();
        entity_local_hull_.clear();
        entity_part_index_.clear();
        part_count_ = 0;
        node_entities_.clear();
        selected_nodes_.clear();
        animated_clip_.reset();
        variant_.reset();
        scene_id_.reset();
        pose_dirty_ = false;
        explode_dirty_ = false;
        root_dirty_ = false;
        scene_set_ = false;
        shadows_on_asset_ = false;
    }

    void reset_root_transform() {
        if (!root_dirty_ || !prepared_) return;
        auto& tm = engine_->getTransformManager();
        const auto inst = tm.getInstance(prepared_->getRoot());
        if (inst.isValid()) tm.setTransform(inst, mat4f{});
        root_dirty_ = false;
    }

    void reset_transforms_only() {
        auto& tm = engine_->getTransformManager();
        for (const auto& [entity, transform] : rest_transforms_) {
            const auto inst = tm.getInstance(entity);
            if (inst.isValid()) tm.setTransform(inst, transform);
        }
        explode_dirty_ = false;
    }

    void reset_pose(gltf::Animator* animator) {
        reset_transforms_only();
        auto& rm = engine_->getRenderableManager();
        for (const auto& [entity, weights] : rest_morphs_) {
            const auto inst = rm.getInstance(entity);
            if (inst.isValid() && !weights.empty()) {
                rm.setMorphWeights(inst, weights.data(), weights.size());
            }
        }
        animator->resetBoneMatrices();
        pose_dirty_ = false;
    }

    void apply_object_rotation(double3 center, Vec3 degrees, float lift_y = 0.0f) {
        if (degrees[0] == 0 && degrees[1] == 0 && degrees[2] == 0 && lift_y == 0.0f) return;
        auto& tm = engine_->getTransformManager();
        const auto inst = tm.getInstance(prepared_->getRoot());
        if (!inst.isValid()) return;
        const auto rx = mat4f::rotation(static_cast<float>(radians(degrees[0])), float3{1, 0, 0});
        const auto ry = mat4f::rotation(static_cast<float>(radians(degrees[1])), float3{0, 1, 0});
        const auto rz = mat4f::rotation(static_cast<float>(radians(degrees[2])), float3{0, 0, 1});
        const float3 c{static_cast<float>(center.x), static_cast<float>(center.y), static_cast<float>(center.z)};
        const mat4f lift = mat4f::translation(float3{0.0f, lift_y, 0.0f});
        tm.setTransform(inst, lift * mat4f::translation(c) * (rz * ry * rx) * mat4f::translation(-c));
        root_dirty_ = true;
    }

    // Multi-mode proportional, hierarchy-safe CAD explosion. Returns vertical lift keeping all parts above rest_min_y.
    float apply_explode(double3 centroid, double radius, double factor, ExplodeMode mode, float rest_min_y) {
        auto& tm = engine_->getTransformManager();
        auto& rm = engine_->getRenderableManager();

        struct Part {
            utils::Entity entity;
            int depth = 0;
            double3 center;
            double volume = 0;
            double3 desired_world_shift{0, 0, 0};
        };

        std::vector<Part> parts;
        parts.reserve(active_entities_.size());
        for (const auto entity : active_entities_) {
            const auto ri = rm.getInstance(entity);
            const auto ti = tm.getInstance(entity);
            if (!ri.isValid() || !ti.isValid()) continue;
            const auto box = rm.getAxisAlignedBoundingBox(ri);
            if (box.isEmpty()) continue;
            int depth = 0;
            auto p = tm.getParent(ti);
            while (p && depth < 64) {
                ++depth;
                const auto pi = tm.getInstance(p);
                p = pi.isValid() ? tm.getParent(pi) : utils::Entity{};
            }
            const mat4f world = tm.getWorldTransform(ti);
            const auto wc = world * f::math::float4{box.center.x, box.center.y, box.center.z, 1.0f};
            const float3 he = box.halfExtent;
            const double vol = std::max(1e-12, std::abs(det(world.upperLeft())) * static_cast<double>(he.x) * he.y * he.z * 8.0);
            parts.push_back({entity, depth, {wc.x, wc.y, wc.z}, vol, {0, 0, 0}});
        }
        if (parts.size() <= 1) return 0.0f;

        // Sort parent-before-child so ancestor shifts are resolved cleanly without double-shifting children.
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) {
            return a.depth < b.depth;
        });

        // Identify largest core part (stays anchored in axial CAD explosions like a car chassis or watch body).
        std::size_t core_idx = 0;
        for (std::size_t i = 1; i < parts.size(); ++i) {
            if (parts[i].volume > parts[core_idx].volume) core_idx = i;
        }
        const double3 anchor = (mode == ExplodeMode::axial) ? parts[core_idx].center : centroid;
        const double3 ext(active_bounds_.extent());
        const int horiz_axis = (ext.x >= ext.z) ? 0 : 2;

        // Avoid scattering material chunks that span most of the same housing.
        // On axial assemblies keep the body together and peel off smaller modules.
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const double3 delta = parts[i].center - anchor;
            double3 shift{0, 0, 0};
            if (mode == ExplodeMode::axial) {
                int axis = 0;
                for (int j = 1; j < 3; ++j) {
                    if (std::abs(delta[j]) * ext[axis] > std::abs(delta[axis]) * ext[j]) axis = j;
                }
                const double size_ratio = parts[i].volume / parts[core_idx].volume;
                if (i != core_idx && (size_ratio < 0.55 || length(delta) > radius * 0.25)) {
                    // Small concentric layers get a short, bounded offset along the
                    // same axis. Preserve their original ordering and alignment.
                    const double offset = 0.24 * radius * (1.0 - std::cbrt(size_ratio));
                    shift[axis] = factor * (1.85 * delta[axis] + std::copysign(offset, delta[axis]));
                }
            } else if (mode == ExplodeMode::vertical) {
                shift = double3{0.0, delta.y * (factor * 1.65), 0.0};
            } else if (mode == ExplodeMode::horizontal) {
                if (horiz_axis == 0) shift = double3{delta.x * (factor * 1.65), 0.0, 0.0};
                else shift = double3{0.0, 0.0, delta.z * (factor * 1.65)};
            } else {
                shift = delta * (factor * 1.45);
            }
            parts[i].desired_world_shift = shift;
        }

        // Apply world shifts in parent-before-child order, compensating for any moved renderable ancestor.
        std::unordered_map<std::uint32_t, double3> applied_world_shift;
        applied_world_shift.reserve(parts.size());
        for (const auto& part : parts) {
            const auto ti = tm.getInstance(part.entity);
            if (!ti.isValid()) continue;
            double3 ancestor_shift{0, 0, 0};
            auto p = tm.getParent(ti);
            while (p) {
                if (auto it = applied_world_shift.find(p.getId()); it != applied_world_shift.end()) {
                    ancestor_shift = it->second;
                    break;
                }
                const auto pi = tm.getInstance(p);
                p = pi.isValid() ? tm.getParent(pi) : utils::Entity{};
            }
            const double3 net_world = part.desired_world_shift - ancestor_shift;
            float3 local_shift{
                static_cast<float>(net_world.x),
                static_cast<float>(net_world.y),
                static_cast<float>(net_world.z),
            };
            const auto parent_entity = tm.getParent(ti);
            const auto parent = parent_entity ? tm.getInstance(parent_entity) : f::TransformManager::Instance{};
            if (parent.isValid()) {
                const mat3f parent_basis = tm.getWorldTransform(parent).upperLeft();
                if (std::abs(det(parent_basis)) > 1e-12f) {
                    local_shift = inverse(parent_basis) * local_shift;
                }
            }
            tm.setTransform(ti, mat4f::translation(local_shift) * tm.getTransform(ti));
            applied_world_shift[part.entity.getId()] = part.desired_world_shift;
        }

        const auto exploded_box = compute_active_bounds();
        if (valid_aabb(exploded_box) && exploded_box.min.y < rest_min_y) {
            return rest_min_y - exploded_box.min.y;
        }
        return 0.0f;
    }

    f::Aabb compute_active_bounds() const {
        auto& tm = engine_->getTransformManager();
        auto& rm = engine_->getRenderableManager();
        float3 bmin{std::numeric_limits<float>::infinity()};
        float3 bmax{-std::numeric_limits<float>::infinity()};
        bool any = false;
        for (const auto entity : active_entities_) {
            const auto ri = rm.getInstance(entity);
            const auto ti = tm.getInstance(entity);
            if (!ri.isValid() || !ti.isValid()) continue;
            const auto box = rm.getAxisAlignedBoundingBox(ri);
            if (box.isEmpty()) continue;
            const mat4f world = tm.getWorldTransform(ti);
            for (int sx : {-1, 1}) {
                for (int sy : {-1, 1}) {
                    for (int sz : {-1, 1}) {
                        const float3 corner = box.center + float3{
                            sx * box.halfExtent.x, sy * box.halfExtent.y, sz * box.halfExtent.z};
                        const auto p = world * f::math::float4{corner.x, corner.y, corner.z, 1.0f};
                        const float3 wp{p.x, p.y, p.z};
                        bmin = min(bmin, wp);
                        bmax = max(bmax, wp);
                        any = true;
                    }
                }
            }
        }
        return any ? f::Aabb{bmin, bmax} : f::Aabb{};
    }

    void prepare(const std::shared_ptr<const detail::AssetData>& data, std::optional<std::size_t> clip) {
        // Filament's internal TrsTransformManager retains channel state from the last applied clip.
        // Rest-pose transitions and same-clip renders reuse the resident asset; switching to a
        // different clip reloads cleanly so channels untouched by the new clip cannot leak.
        if (source_ == data && (!clip || !animated_clip_ || *animated_clip_ == *clip)) return;
        // Only rewrite node names when two nodes share the same (parent, name) pair, avoiding a
        // full-GLB buffer copy and JSON re-serialization on the common unambiguous path.
        bool needs_node_tags = false;
        if (data->info.nodes.size() > 1) {
            std::unordered_set<std::string> seen_siblings;
            seen_siblings.reserve(data->info.nodes.size());
            for (const auto& n : data->info.nodes) {
                std::string k = n.parent ? std::to_string(*n.parent) : std::string("r");
                k.push_back('\0');
                k += n.name;
                if (!seen_siblings.insert(std::move(k)).second) {
                    needs_node_tags = true;
                    break;
                }
            }
        }
        const auto tagged_bytes = needs_node_tags ? detail::tag_gltf_nodes_for_renderer(data->bytes) : std::vector<std::uint8_t>{};
        const auto* load_bytes = tagged_bytes.empty() ? data->bytes.data() : tagged_bytes.data();
        const auto load_size = static_cast<std::uint32_t>(tagged_bytes.empty() ? data->bytes.size() : tagged_bytes.size());
        auto destroy = [&](gltf::FilamentAsset* value) { loader_->destroyAsset(value); };
        std::unique_ptr<gltf::FilamentAsset, decltype(destroy)> next(
            loader_->createAsset(load_bytes, load_size), destroy);
        if (!next) throw std::runtime_error("Filament could not open " + data->path.string());
        gltf::ResourceLoader resources({.engine = engine_, .normalizeSkinningWeights = true});
        resources.addTextureProvider("image/png", images_.get());
        resources.addTextureProvider("image/jpeg", images_.get());
        resources.addTextureProvider("image/webp", images_.get());
        const bool needs_ktx2 = std::any_of(data->info.textures.begin(), data->info.textures.end(),
            [](const TextureInfo& t) { return t.mime_type == "image/ktx2"; });
        if (needs_ktx2) {
            if (!ktx2_) ktx2_.reset(gltf::createKtx2Provider(engine_));
            resources.addTextureProvider("image/ktx2", ktx2_.get());
        }
        for (const auto& [uri, bytes] : data->resources) {
            resources.addResourceData(uri.c_str(),
                gltf::ResourceLoader::BufferDescriptor(bytes.data(), bytes.size()));
        }
        const auto* required_uris = next->getResourceUris();
        for (std::size_t i = 0; i < next->getResourceUriCount(); ++i) {
            if (!required_uris[i]) continue;
            const std::string decoded = detail::decode_json_string(required_uris[i]);
            if (decoded.starts_with("data:")) continue;
            if (!resources.hasResourceData(required_uris[i])) {
                if (auto found = data->resources.find(decoded); found != data->resources.end()) {
                    resources.addResourceData(required_uris[i],
                        gltf::ResourceLoader::BufferDescriptor(found->second.data(), found->second.size()));
                } else {
                    throw std::runtime_error("missing preloaded glTF resource " + decoded);
                }
            }
        }
        // Filament's loadCgltfBuffers falls back to cgltf_load_buffers on disk unless buffer.data is pre-bound.
        if (auto* source = const_cast<cgltf_data*>(static_cast<const cgltf_data*>(next->getSourceAsset()))) {
            for (std::size_t i = 0; i < source->buffers_count; ++i) {
                auto& buffer = source->buffers[i];
                if (buffer.data || !buffer.uri) continue;
                const std::string decoded = detail::decode_json_string(buffer.uri);
                if (decoded.starts_with("data:")) continue;
                const auto found = data->resources.find(decoded);
                if (found == data->resources.end() || found->second.size() < buffer.size) {
                    throw std::runtime_error("missing preloaded glTF buffer " + decoded);
                }
                buffer.data = const_cast<std::uint8_t*>(found->second.data());
                buffer.data_free_method = cgltf_data_free_method_none;
            }
        }
        if (!resources.loadResources(next.get())) throw std::runtime_error("could not load resources for " + data->path.string());
        auto bounds = next->getBoundingBox();
        if (!valid_aabb(bounds) && next->getInstance()) {
            next->getInstance()->recomputeBoundingBoxes();
            bounds = next->getInstance()->getBoundingBox();
        }
        // Map cgltf node indices to Filament entities deterministically via temporary unique node tags
        // injected into the renderer's copy (preserving original user metadata in data->info).
        std::vector<utils::Entity> node_entities;
        if (const auto* source = static_cast<const cgltf_data*>(next->getSourceAsset())) {
            auto& tm = engine_->getTransformManager();
            auto& rm = engine_->getRenderableManager();
            const auto* entities = next->getEntities();
            const auto count = next->getEntityCount();
            std::vector<bool> used(count, false);
            node_entities.resize(source->nodes_count);
            std::size_t mapped_count = 0;
            for (std::size_t e = 0; e < count; ++e) {
                const char* raw_name = next->getName(entities[e]);
                if (!raw_name) continue;
                const std::string_view sv(raw_name);
                if (!sv.starts_with("__f3d_n_")) continue;
                const auto num = sv.substr(8);
                std::size_t ni = 0;
                const auto [end, err] = std::from_chars(num.data(), num.data() + num.size(), ni);
                if (err == std::errc{} && end == num.data() + num.size() &&
                    ni < node_entities.size() && !node_entities[ni]) {
                    node_entities[ni] = entities[e];
                    used[e] = true;
                    ++mapped_count;
                }
            }
            if (mapped_count < source->nodes_count) {
                std::unordered_map<std::uint32_t, std::vector<std::size_t>> by_parent;
                by_parent.reserve(count);
                for (std::size_t e = 0; e < count; ++e) {
                    const auto ti = tm.getInstance(entities[e]);
                    const auto parent = ti.isValid() ? tm.getParent(ti) : utils::Entity{};
                    by_parent[parent.getId()].push_back(e);
                }
                std::deque<std::size_t> queue;
                for (std::size_t i = 0; i < source->nodes_count; ++i) {
                    if (!source->nodes[i].parent) queue.push_back(i);
                }
                const utils::Entity asset_root = next->getRoot();
                const utils::Entity instance_root = next->getInstance() ? next->getInstance()->getRoot() : asset_root;
                const auto root_bucket_id = by_parent.contains(instance_root.getId()) ? instance_root.getId()
                    : (by_parent.contains(asset_root.getId()) ? asset_root.getId() : utils::Entity{}.getId());
                while (!queue.empty()) {
                    const std::size_t ni = queue.front();
                    queue.pop_front();
                    const auto& node = source->nodes[ni];
                    if (!node_entities[ni]) {
                        const std::uint32_t expected_parent_id = node.parent
                            ? node_entities[static_cast<std::size_t>(node.parent - source->nodes)].getId()
                            : root_bucket_id;
                        float expected_mat[16]{};
                        cgltf_node_transform_local(&node, expected_mat);
                        const std::string_view expected_name = node.name ? node.name : "";
                        const bool expected_mesh = node.mesh != nullptr;
                        const auto bucket = by_parent.find(expected_parent_id);
                        std::size_t best = count;
                        int best_rank = -1;
                        float best_diff = std::numeric_limits<float>::infinity();
                        if (bucket != by_parent.end()) {
                            for (const auto ei : bucket->second) {
                                if (used[ei]) continue;
                                const auto entity = entities[ei];
                                const char* raw_name = next->getName(entity);
                                const std::string_view ename = raw_name ? raw_name : "";
                                const bool has_mesh = rm.hasComponent(entity);
                                int rank = 0;
                                if (ename == expected_name) rank += 2;
                                if (has_mesh == expected_mesh) rank += 1;
                                float diff = 0;
                                const auto ti = tm.getInstance(entity);
                                if (ti.isValid()) {
                                    const mat4f m = tm.getTransform(ti);
                                    for (int col = 0; col < 4; ++col) {
                                        for (int row = 0; row < 4; ++row) {
                                            diff += std::abs(m[col][row] - expected_mat[col * 4 + row]);
                                        }
                                    }
                                }
                                if (rank > best_rank || (rank == best_rank && diff < best_diff)) {
                                    best = ei;
                                    best_rank = rank;
                                    best_diff = diff;
                                }
                            }
                        }
                        if (best < count) {
                            used[best] = true;
                            node_entities[ni] = entities[best];
                        }
                    }
                    for (std::size_t c = 0; c < node.children_count; ++c) {
                        queue.push_back(static_cast<std::size_t>(node.children[c] - source->nodes));
                    }
                }
            }
        }
        // Snapshot rest local transforms, morph target weights, and default material bindings.
        std::vector<std::pair<utils::Entity, mat4f>> rest_transforms;
        std::vector<std::pair<utils::Entity, std::vector<float>>> rest_morphs;
        std::vector<PrimitiveMaterial> default_materials;
        {
            auto& tm = engine_->getTransformManager();
            auto& rm = engine_->getRenderableManager();
            const auto* entities = next->getEntities();
            const auto count = next->getEntityCount();
            rest_transforms.reserve(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto entity = entities[i];
                const auto ti = tm.getInstance(entity);
                if (ti.isValid()) rest_transforms.emplace_back(entity, tm.getTransform(ti));
                const auto ri = rm.getInstance(entity);
                if (ri.isValid()) {
                    const auto prims = rm.getPrimitiveCount(ri);
                    for (std::size_t p = 0; p < prims; ++p) {
                        default_materials.push_back({entity, p, rm.getMaterialInstanceAt(ri, p)});
                    }
                }
            }
            if (const auto* source = static_cast<const cgltf_data*>(next->getSourceAsset())) {
                for (std::size_t i = 0; i < node_entities.size(); ++i) {
                    const auto entity = node_entities[i];
                    if (!entity) continue;
                    const auto ri = rm.getInstance(entity);
                    if (!ri.isValid()) continue;
                    const auto morph_count = rm.getMorphTargetCount(ri);
                    if (morph_count == 0) continue;
                    std::vector<float> weights(morph_count, 0.0f);
                    const auto& node = source->nodes[i];
                    const float* init = node.weights ? node.weights
                        : (node.mesh && node.mesh->weights ? node.mesh->weights : nullptr);
                    const std::size_t init_count = node.weights ? node.weights_count
                        : (node.mesh && node.mesh->weights ? node.mesh->weights_count : 0);
                    for (std::size_t w = 0; w < std::min(morph_count, init_count); ++w) {
                        weights[w] = init[w];
                    }
                    rest_morphs.emplace_back(entity, std::move(weights));
                }
            }
        }
        SkinMap skins;
        std::unordered_map<std::uint32_t, MorphHull> morph_hulls;
        std::vector<WeightTrack> weight_tracks;
        std::vector<std::vector<float>> clip_keyframes;
        // Sample local vertices, morph target deltas, and axis extrema for camera framing.
        std::unordered_map<std::uint32_t, LocalHull> entity_local_hull;
        if (const auto* source = static_cast<const cgltf_data*>(next->getSourceAsset())) {
            clip_keyframes.resize(source->animations_count);
            for (std::size_t ai = 0; ai < source->animations_count; ++ai) {
                const auto& anim = source->animations[ai];
                auto& keys = clip_keyframes[ai];
                for (std::size_t ci = 0; ci < anim.channels_count; ++ci) {
                    const auto& ch = anim.channels[ci];
                    if (ch.sampler && ch.sampler->input && ch.sampler->input->count > 0) {
                        const auto* in_acc = ch.sampler->input;
                        const std::size_t kcount = in_acc->count;
                        const std::size_t kstep = kcount > 512 ? std::max<std::size_t>(1, kcount / 512) : 1;
                        for (std::size_t k = 0; k < kcount; k += kstep) {
                            float kt = 0.0f;
                            if (cgltf_accessor_read_float(in_acc, k, &kt, 1) && std::isfinite(kt) && kt >= 0.0f) {
                                keys.push_back(kt);
                            }
                        }
                        if (kcount > 1) {
                            float kt = 0.0f;
                            if (cgltf_accessor_read_float(in_acc, kcount - 1, &kt, 1) && std::isfinite(kt) && kt >= 0.0f) {
                                keys.push_back(kt);
                            }
                        }
                    }
                    if (ch.target_path != cgltf_animation_path_type_weights || !ch.target_node || !ch.sampler) continue;
                    const auto* in_acc = ch.sampler->input;
                    const auto* out_acc = ch.sampler->output;
                    if (!in_acc || !out_acc || in_acc->count == 0 || out_acc->count == 0) continue;
                    const std::size_t mult = ch.sampler->interpolation == cgltf_interpolation_type_cubic_spline ? 3 : 1;
                    if (out_acc->count % (in_acc->count * mult) != 0) continue;
                    WeightTrack tr;
                    tr.clip = ai;
                    tr.node = static_cast<std::size_t>(ch.target_node - source->nodes);
                    tr.interpolation = ch.sampler->interpolation;
                    tr.stride = out_acc->count / (in_acc->count * mult);
                    tr.times.resize(in_acc->count);
                    tr.values.resize(out_acc->count);
                    for (std::size_t k = 0; k < in_acc->count; ++k) cgltf_accessor_read_float(in_acc, k, &tr.times[k], 1);
                    for (std::size_t k = 0; k < out_acc->count; ++k) cgltf_accessor_read_float(out_acc, k, &tr.values[k], 1);
                    weight_tracks.push_back(std::move(tr));
                }
                std::sort(keys.begin(), keys.end());
                keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
                if (keys.size() > 512) {
                    std::vector<float> sub;
                    sub.reserve(512);
                    for (std::size_t i = 0; i < 512; ++i) {
                        sub.push_back(keys[i * (keys.size() - 1) / 511]);
                    }
                    keys = std::move(sub);
                }
            }
            for (std::size_t ni = 0; ni < node_entities.size() && ni < source->nodes_count; ++ni) {
                const auto entity = node_entities[ni];
                const auto& node = source->nodes[ni];
                if (!entity || !node.mesh) continue;
                std::size_t total_verts = 0;
                std::size_t max_targets = 0;
                for (std::size_t p = 0; p < node.mesh->primitives_count; ++p) {
                    const auto& prim = node.mesh->primitives[p];
                    if (prim.has_draco_mesh_compression) continue;
                    max_targets = std::max(max_targets, prim.targets_count);
                    for (std::size_t a = 0; a < prim.attributes_count; ++a) {
                        if (prim.attributes[a].type == cgltf_attribute_type_position && prim.attributes[a].data) {
                            total_verts += prim.attributes[a].data->count;
                            break;
                        }
                    }
                }
                if (total_verts == 0) continue;
                std::vector<mat4f> palette;
                SkinSamples* samples = nullptr;
                if (node.skin) {
                    const auto index = static_cast<std::size_t>(node.skin - source->skins);
                    // Bind-pose bounds can be outside the camera after skinning.
                    auto& rm = engine_->getRenderableManager();
                    const auto ri = rm.getInstance(entity);
                    if (ri.isValid()) rm.setCulling(ri, false);
                    palette = skin_palette(next->getInstance(), index);
                    samples = &skins.emplace(entity.getId(), SkinSamples{index, {}}).first->second;
                }
                MorphHull* mh = nullptr;
                if (max_targets > 0) {
                    auto& rm = engine_->getRenderableManager();
                    const auto ri = rm.getInstance(entity);
                    if (ri.isValid()) rm.setCulling(ri, false);
                    const std::size_t nt = std::min<std::size_t>(max_targets, 64);
                    MorphHull m;
                    m.node_index = ni;
                    m.rest_weights.assign(nt, 0.0f);
                    const float* init = node.weights ? node.weights
                        : (node.mesh->weights ? node.mesh->weights : nullptr);
                    const std::size_t init_count = node.weights ? node.weights_count
                        : (node.mesh->weights ? node.mesh->weights_count : 0);
                    for (std::size_t w = 0; w < std::min(nt, init_count); ++w) m.rest_weights[w] = init[w];
                    m.target_deltas.resize(nt);
                    mh = &morph_hulls.emplace(entity.getId(), std::move(m)).first->second;
                }
                const std::size_t step = std::max<std::size_t>(1, total_verts / ((samples || mh) ? 1536 : 256));
                std::vector<float3> forced_pts, sampled_pts;
                std::vector<Influence> forced_inf, sampled_inf;
                std::vector<std::vector<float3>> forced_deltas(mh ? mh->target_deltas.size() : 0);
                std::vector<std::vector<float3>> sampled_deltas(mh ? mh->target_deltas.size() : 0);
                sampled_pts.reserve(std::min<std::size_t>(total_verts, 280));
                for (std::size_t p = 0; p < node.mesh->primitives_count; ++p) {
                    const auto& prim = node.mesh->primitives[p];
                    if (prim.has_draco_mesh_compression) continue;
                    const cgltf_accessor* pos_acc = nullptr;
                    for (std::size_t a = 0; a < prim.attributes_count; ++a) {
                        if (prim.attributes[a].type == cgltf_attribute_type_position) {
                            pos_acc = prim.attributes[a].data;
                            break;
                        }
                    }
                    if (!pos_acc || pos_acc->count == 0 || !pos_acc->buffer_view ||
                        !pos_acc->buffer_view->buffer || !pos_acc->buffer_view->buffer->data) continue;
                    std::vector<const cgltf_accessor*> tgt_pos;
                    if (mh) {
                        tgt_pos.assign(mh->target_deltas.size(), nullptr);
                        for (std::size_t t = 0; t < std::min(prim.targets_count, tgt_pos.size()); ++t) {
                            for (std::size_t a = 0; a < prim.targets[t].attributes_count; ++a) {
                                if (prim.targets[t].attributes[a].type == cgltf_attribute_type_position) {
                                    tgt_pos[t] = prim.targets[t].attributes[a].data;
                                    break;
                                }
                            }
                        }
                    }
                    auto append_morph_deltas_to = [&](std::size_t v, std::vector<std::vector<float3>>& dst) {
                        if (!mh) return;
                        for (std::size_t t = 0; t < dst.size(); ++t) {
                            float d[3]{0, 0, 0};
                            if (tgt_pos[t] && v < tgt_pos[t]->count && cgltf_accessor_read_float(tgt_pos[t], v, d, 3) &&
                                std::isfinite(d[0]) && std::isfinite(d[1]) && std::isfinite(d[2])) {
                                dst[t].push_back({d[0], d[1], d[2]});
                            } else {
                                dst[t].push_back({0, 0, 0});
                            }
                        }
                    };
                    // Track 18 directional extrema (6 axis + 12 45-degree diagonals, 18-DOP) on the
                    // base/skinned pose AND on every morph target's displaced poses so interior vertices
                    // that deform outward are never missed when subsampling large meshes.
                    struct Dop18 {
                        std::array<std::size_t, 18> idx{};
                        std::array<float, 9> vmin;
                        std::array<float, 9> vmax;
                        bool any = false;
                        Dop18() {
                            vmin.fill(std::numeric_limits<float>::infinity());
                            vmax.fill(-std::numeric_limits<float>::infinity());
                        }
                        void update(std::size_t v, float x, float y, float z) {
                            any = true;
                            const float proj[9] = {
                                x, y, z,
                                x + z, x - z,
                                x + y, x - y,
                                y + z, y - z,
                            };
                            for (int k = 0; k < 9; ++k) {
                                if (proj[k] < vmin[k]) { vmin[k] = proj[k]; idx[k * 2] = v; }
                                if (proj[k] > vmax[k]) { vmax[k] = proj[k]; idx[k * 2 + 1] = v; }
                            }
                        }
                    };
                    Dop18 base_dop;
                    std::vector<Dop18> morph_pos_dop, morph_neg_dop, morph_delta_dop;
                    if (mh) {
                        morph_pos_dop.resize(tgt_pos.size());
                        morph_neg_dop.resize(tgt_pos.size());
                        morph_delta_dop.resize(tgt_pos.size());
                    }
                    const bool fast_f32_vec3 = !samples && !mh && !pos_acc->is_sparse &&
                        pos_acc->component_type == cgltf_component_type_r_32f &&
                        pos_acc->type == cgltf_type_vec3 && !pos_acc->normalized;
                    if (fast_f32_vec3) {
                        const auto* base_ptr = static_cast<const std::uint8_t*>(pos_acc->buffer_view->buffer->data) +
                                               pos_acc->buffer_view->offset + pos_acc->offset;
                        const std::size_t byte_stride = pos_acc->stride ? pos_acc->stride : (sizeof(float) * 3);
                        for (std::size_t v = 0; v < pos_acc->count; ++v) {
                            float xyz[3];
                            std::memcpy(xyz, base_ptr + v * byte_stride, sizeof(xyz));
                            if (!std::isfinite(xyz[0]) || !std::isfinite(xyz[1]) || !std::isfinite(xyz[2])) continue;
                            if (v % step == 0) sampled_pts.push_back({xyz[0], xyz[1], xyz[2]});
                            base_dop.update(v, xyz[0], xyz[1], xyz[2]);
                        }
                    } else {
                        for (std::size_t v = 0; v < pos_acc->count; ++v) {
                            float xyz[3]{};
                            if (!cgltf_accessor_read_float(pos_acc, v, xyz, 3) ||
                                !std::isfinite(xyz[0]) || !std::isfinite(xyz[1]) || !std::isfinite(xyz[2])) continue;
                            const float3 point{xyz[0], xyz[1], xyz[2]};
                            float posed_xyz[3] = {xyz[0], xyz[1], xyz[2]};
                            if (samples) {
                                const auto inf = influence(prim, v, palette.size());
                                const auto posed = deform(palette, inf, point);
                                for (int k = 0; k < 3; ++k) posed_xyz[k] = posed[k];
                                if (v % step == 0) sampled_inf.push_back(inf);
                            }
                            if (v % step == 0) {
                                sampled_pts.push_back(point);
                                append_morph_deltas_to(v, sampled_deltas);
                            }
                            base_dop.update(v, posed_xyz[0], posed_xyz[1], posed_xyz[2]);
                            if (mh) {
                                for (std::size_t t = 0; t < tgt_pos.size(); ++t) {
                                    if (!tgt_pos[t] || v >= tgt_pos[t]->count) continue;
                                    float d[3]{0, 0, 0};
                                    if (!cgltf_accessor_read_float(tgt_pos[t], v, d, 3) ||
                                        !std::isfinite(d[0]) || !std::isfinite(d[1]) || !std::isfinite(d[2])) continue;
                                    if (d[0] == 0.0f && d[1] == 0.0f && d[2] == 0.0f) continue;
                                    morph_delta_dop[t].update(v, d[0], d[1], d[2]);
                                    morph_pos_dop[t].update(v, point.x + d[0], point.y + d[1], point.z + d[2]);
                                    morph_neg_dop[t].update(v, point.x - d[0], point.y - d[1], point.z - d[2]);
                                }
                            }
                        }
                    }
                    std::vector<std::size_t> forced_indices;
                    auto collect_dop = [&](const Dop18& dop) {
                        if (!dop.any) return;
                        forced_indices.insert(forced_indices.end(), dop.idx.begin(), dop.idx.end());
                    };
                    collect_dop(base_dop);
                    for (const auto& dop : morph_pos_dop) collect_dop(dop);
                    for (const auto& dop : morph_neg_dop) collect_dop(dop);
                    for (const auto& dop : morph_delta_dop) collect_dop(dop);
                    std::sort(forced_indices.begin(), forced_indices.end());
                    forced_indices.erase(std::unique(forced_indices.begin(), forced_indices.end()), forced_indices.end());
                    for (const auto ev : forced_indices) {
                        float xyz[3]{};
                        if (cgltf_accessor_read_float(pos_acc, ev, xyz, 3) &&
                            std::isfinite(xyz[0]) && std::isfinite(xyz[1]) && std::isfinite(xyz[2])) {
                            if (samples) forced_inf.push_back(influence(prim, ev, palette.size()));
                            forced_pts.push_back({xyz[0], xyz[1], xyz[2]});
                            append_morph_deltas_to(ev, forced_deltas);
                        }
                    }
                }
                const std::size_t forced_count = forced_pts.size();
                forced_pts.insert(forced_pts.end(), sampled_pts.begin(), sampled_pts.end());
                if (samples) {
                    forced_inf.insert(forced_inf.end(), sampled_inf.begin(), sampled_inf.end());
                    samples->influences = std::move(forced_inf);
                }
                if (mh) {
                    for (std::size_t t = 0; t < mh->target_deltas.size(); ++t) {
                        forced_deltas[t].insert(forced_deltas[t].end(), sampled_deltas[t].begin(), sampled_deltas[t].end());
                        mh->target_deltas[t] = std::move(forced_deltas[t]);
                    }
                }
                if (!forced_pts.empty()) {
                    entity_local_hull.emplace(entity.getId(), LocalHull{std::move(forced_pts), forced_count});
                }
            }
        }
        // Assign deterministic part indices matching mesh node order (0..N-1) for Style::parts and Style::part_id.
        std::unordered_map<std::uint32_t, std::size_t> entity_part_index;
        std::size_t next_part_id = 0;
        {
            auto& rm = engine_->getRenderableManager();
            for (const auto entity : node_entities) {
                if (entity && rm.hasComponent(entity) && !entity_part_index.contains(entity.getId())) {
                    entity_part_index.emplace(entity.getId(), next_part_id++);
                }
            }
            const auto* entities = next->getEntities();
            const auto count = next->getEntityCount();
            for (std::size_t i = 0; i < count; ++i) {
                if (rm.hasComponent(entities[i]) && !entity_part_index.contains(entities[i].getId())) {
                    entity_part_index.emplace(entities[i].getId(), next_part_id++);
                }
            }
        }
        next->getInstance()->getAnimator();
        next->releaseSourceData();
        drop_prepared();
        prepared_ = next.release();
        bounds_ = bounds;
        active_bounds_ = bounds;
        node_entities_ = std::move(node_entities);
        rest_transforms_ = std::move(rest_transforms);
        rest_morphs_ = std::move(rest_morphs);
        default_materials_ = std::move(default_materials);
        skins_ = std::move(skins);
        morph_hulls_ = std::move(morph_hulls);
        weight_tracks_ = std::move(weight_tracks);
        clip_keyframes_ = std::move(clip_keyframes);
        entity_local_hull_ = std::move(entity_local_hull);
        entity_part_index_ = std::move(entity_part_index);
        part_count_ = next_part_id;
        source_ = data;
        animated_clip_.reset();
        pose_dirty_ = false;
    }

    void select_entities(const detail::AssetData& data, std::optional<std::size_t> id, const std::vector<std::size_t>& nodes) {
        const auto& info = data.info;
        const auto normalized = normalize_selection(nodes);
        if (scene_set_ && scene_id_ == id && selected_nodes_ == normalized) return;
        if (!active_entities_.empty() && !mesh_hidden_for_wire_) {
            scene_->removeEntities(active_entities_.data(), active_entities_.size());
        }
        active_entities_.clear();
        mesh_hidden_for_wire_ = false;
        std::vector<utils::Entity> candidates;
        if (normalized.empty()) {
            const auto* entities = prepared_->getEntities();
            candidates.assign(entities, entities + prepared_->getEntityCount());
        } else {
            std::vector<bool> include_node(info.nodes.size(), false);
            for (const auto node_id : normalized) include_node[node_id] = true;
            for (std::size_t i = 0; i < info.nodes.size(); ++i) {
                auto parent = info.nodes[i].parent;
                while (parent) {
                    if (include_node[*parent]) {
                        include_node[i] = true;
                        break;
                    }
                    parent = info.nodes[*parent].parent;
                }
            }
            for (std::size_t i = 0; i < include_node.size() && i < node_entities_.size(); ++i) {
                if (include_node[i] && node_entities_[i]) candidates.push_back(node_entities_[i]);
            }
        }
        if (!candidates.empty()) {
            if (id) {
                gltf::FilamentAsset::SceneMask mask;
                mask.set(*id);
                prepared_->addEntitiesToScene(*scene_, candidates.data(), candidates.size(), mask);
                for (const auto entity : candidates) {
                    if (scene_->hasEntity(entity)) active_entities_.push_back(entity);
                }
            } else {
                scene_->addEntities(candidates.data(), candidates.size());
                active_entities_ = std::move(candidates);
            }
        }
        if (!normalized.empty() || info.scenes.size() > 1) {
            const auto computed = compute_active_bounds();
            active_bounds_ = valid_aabb(computed) ? computed : (normalized.empty() ? bounds_ : f::Aabb{});
        } else {
            active_bounds_ = bounds_;
        }
        scene_id_ = id;
        selected_nodes_ = normalized;
        scene_set_ = true;
    }

    void select_variant(std::optional<std::size_t> id) {
        if (variant_ == id) return;
        if (active_style_ == Style::pbr) {
            auto& rm = engine_->getRenderableManager();
            for (const auto& entry : default_materials_) {
                const auto ri = rm.getInstance(entry.entity);
                if (ri.isValid() && entry.material) {
                    rm.setMaterialInstanceAt(ri, entry.primitive, entry.material);
                }
            }
            if (id) {
                prepared_->getInstance()->applyMaterialVariant(*id);
            }
        }
        variant_ = id;
    }

    void configure_environment(const Lighting& lighting) {
        const auto rotation = mat3f::rotation(static_cast<float>(radians(lighting.indirect_rotation_degrees)), float3{0, 1, 0});
        const std::string key = lighting.indirect_light.string();
        const bool want_procedural = key.empty() || key.starts_with("procedural:");
        auto env_fresh = [&](const detail::LoadedEnvironment& entry) {
            if (entry.is_procedural) return true;
            if (entry.file_stamps.empty()) return false;
            for (const auto& s : entry.file_stamps) {
                if (detail::stamp_file(s.logical_path) != s) return false;
            }
            return true;
        };
        for (auto it = env_cache_.begin(); it != env_cache_.end(); ++it) {
            if ((*it)->indirect_light && (*it)->is_procedural == want_procedural && (*it)->key == key) {
                if (!env_fresh(**it)) {
                    if (active_env_ == it->get()) {
                        scene_->setIndirectLight(nullptr);
                        scene_->setSkybox(nullptr);
                        active_env_ = nullptr;
                    }
                    (*it)->destroy(engine_);
                    env_cache_.erase(it);
                    break;
                }
                auto entry = std::move(*it);
                env_cache_.erase(it);
                entry->indirect_light->setIntensity(lighting.indirect_intensity);
                entry->indirect_light->setRotation(rotation);
                if (active_env_ != entry.get()) {
                    scene_->setIndirectLight(entry->indirect_light);
                    scene_->setSkybox(nullptr);
                    active_env_ = entry.get();
                }
                env_cache_.push_back(std::move(entry));
                return;
            }
        }
        auto next = std::make_unique<detail::LoadedEnvironment>(
            detail::load_environment(*engine_, lighting.indirect_light, lighting.indirect_intensity,
                                     adapter.device == Device::software, &prefilter_cache_));
        if (next->indirect_light) next->indirect_light->setRotation(rotation);
        scene_->setIndirectLight(next->indirect_light);
        scene_->setSkybox(nullptr);
        active_env_ = next.get();
        env_cache_.push_back(std::move(next));
        constexpr std::size_t kMaxCachedEnvironments = 8;
        while (env_cache_.size() > kMaxCachedEnvironments) {
            if (active_env_ == env_cache_.front().get()) {
                scene_->setIndirectLight(nullptr);
                scene_->setSkybox(nullptr);
                active_env_ = nullptr;
            }
            env_cache_.front()->destroy(engine_);
            env_cache_.erase(env_cache_.begin());
        }
    }

    void configure_lights(const Lighting& lighting, double3 center, double radius, double cam_dist, bool stable_shadows) {
        const bool same_lights = lights_configured_ &&
            cached_lights_ == lighting.lights &&
            cached_spots_ == lighting.spot_lights &&
            cached_shadow_size_ == lighting.shadow_map_size &&
            cached_shadow_softness_ == lighting.shadow_softness &&
            cached_stable_shadows_ == stable_shadows &&
            std::abs(cached_light_radius_ - radius) <= std::max(1e-5, radius * 1e-3) &&
            std::abs(cached_light_cam_dist_ - cam_dist) <= std::max(1e-4, cam_dist * 0.05) &&
            length(cached_light_center_ - center) <= std::max(1e-5, radius * 1e-3);
        if (same_lights) {
            const bool any_shadows = cached_any_shadows_;
            if (prepared_ && shadows_on_asset_ != any_shadows) {
                auto& rm = engine_->getRenderableManager();
                const auto* renderables = prepared_->getRenderableEntities();
                const auto count = prepared_->getRenderableEntityCount();
                for (std::size_t i = 0; i < count; ++i) {
                    const auto ri = rm.getInstance(renderables[i]);
                    if (!ri.isValid()) continue;
                    rm.setCastShadows(ri, any_shadows);
                    rm.setReceiveShadows(ri, any_shadows);
                }
                shadows_on_asset_ = any_shadows;
            }
            return;
        }
        drop_direct_lights();
        auto& entities = utils::EntityManager::get();
        bool any_shadows = false;
        const float r_f = static_cast<float>(std::max(radius, 1e-3));
        const float dist_f = static_cast<float>(std::max(cam_dist, radius * 1.1));
        const float sh_near = std::max(0.01f, dist_f - r_f * 2.2f);
        const float sh_far_hint = dist_f + r_f * 2.6f;
        const float sh_far = dist_f + r_f * 3.8f;
        const bool use_pcss = lighting.shadow_softness > 0.0f;
        for (const auto& dl : lighting.lights) {
            const auto entity = entities.create();
            const bool casts = dl.cast_shadows && lighting.shadow_map_size > 0;
            any_shadows |= casts;
            const auto dir = normalize(float3{
                static_cast<float>(dl.direction[0]),
                static_cast<float>(dl.direction[1]),
                static_cast<float>(dl.direction[2]),
            });
            auto builder = f::LightManager::Builder(f::LightManager::Type::DIRECTIONAL)
                .color({dl.color[0], dl.color[1], dl.color[2]})
                .intensity(dl.intensity)
                .direction(dir)
                .castShadows(casts);
            if (casts) {
                f::LightManager::ShadowOptions shadow_opts;
                shadow_opts.mapSize = lighting.shadow_map_size;
                shadow_opts.normalBias = 1.2f;
                shadow_opts.polygonOffsetConstant = 0.8f;
                shadow_opts.polygonOffsetSlope = 2.0f;
                shadow_opts.shadowNearHint = sh_near;
                shadow_opts.shadowFarHint = sh_far_hint;
                shadow_opts.shadowFar = sh_far;
                shadow_opts.stable = stable_shadows;
                // Filament documents LiSPSM + PCSS produces uneven penumbra/staircase artifacts.
                shadow_opts.lispsm = !use_pcss && !stable_shadows;
                if (use_pcss) {
                    shadow_opts.shadowBulbRadius = lighting.shadow_softness;
                }
                builder.shadowOptions(shadow_opts);
            }
            builder.build(*engine_, entity);
            scene_->addEntity(entity);
            direct_lights_.push_back(entity);
        }
        // Physical Filament FOCUSED_SPOT lights calibrated from intuitive target peak lux into exact lumens
        // (accounting for distance^2 and cone solid angle) for scale-invariant studio light pools.
        for (const auto& sl : lighting.spot_lights) {
            const auto entity = entities.create();
            const bool casts = sl.cast_shadows && lighting.shadow_map_size > 0;
            any_shadows |= casts;
            const double3 pos_d = center + math_vector(sl.position) * radius;
            const double3 tgt_d = center + math_vector(sl.target) * radius;
            const double3 delta = tgt_d - pos_d;
            const double3 dir_d = normalize(delta);
            const float dist = static_cast<float>(std::max(length(delta), 1e-3));
            const float outer_rad = static_cast<float>(radians(sl.outer_cone_degrees));
            const float inner_rad = static_cast<float>(radians(sl.inner_cone_degrees));
            const float solid_angle = 2.0f * static_cast<float>(std::numbers::pi)
                * std::max(0.05f, 1.0f - std::cos(outer_rad));
            const float lumens = sl.intensity * dist * dist * solid_angle;
            auto builder = f::LightManager::Builder(f::LightManager::Type::FOCUSED_SPOT)
                .color({sl.color[0], sl.color[1], sl.color[2]})
                .intensity(lumens)
                .position({static_cast<float>(pos_d.x), static_cast<float>(pos_d.y), static_cast<float>(pos_d.z)})
                .direction({static_cast<float>(dir_d.x), static_cast<float>(dir_d.y), static_cast<float>(dir_d.z)})
                .falloff(std::max(dist * 1.6f, sl.falloff * r_f))
                .spotLightCone(inner_rad, outer_rad)
                .castShadows(casts);
            if (casts) {
                f::LightManager::ShadowOptions shadow_opts;
                shadow_opts.mapSize = lighting.shadow_map_size;
                shadow_opts.normalBias = 0.8f;
                if (use_pcss) {
                    shadow_opts.shadowBulbRadius = lighting.shadow_softness;
                }
                builder.shadowOptions(shadow_opts);
            }
            builder.build(*engine_, entity);
            scene_->addEntity(entity);
            direct_lights_.push_back(entity);
        }
        view_->setShadowingEnabled(any_shadows);
        if (any_shadows && use_pcss) {
            view_->setShadowType(f::View::ShadowType::PCSS);
            f::View::SoftShadowOptions soft_opts;
            soft_opts.penumbraScale = 1.4f;
            soft_opts.penumbraRatioScale = 1.5f;
            view_->setSoftShadowOptions(soft_opts);
        } else {
            view_->setShadowType(f::View::ShadowType::PCF);
        }
        if (prepared_ && shadows_on_asset_ != any_shadows) {
            auto& rm = engine_->getRenderableManager();
            const auto* renderables = prepared_->getRenderableEntities();
            const auto count = prepared_->getRenderableEntityCount();
            for (std::size_t i = 0; i < count; ++i) {
                const auto ri = rm.getInstance(renderables[i]);
                if (!ri.isValid()) continue;
                rm.setCastShadows(ri, any_shadows);
                rm.setReceiveShadows(ri, any_shadows);
            }
            shadows_on_asset_ = any_shadows;
        }
        lights_configured_ = true;
        cached_any_shadows_ = any_shadows;
        cached_lights_ = lighting.lights;
        cached_spots_ = lighting.spot_lights;
        cached_shadow_size_ = lighting.shadow_map_size;
        cached_shadow_softness_ = lighting.shadow_softness;
        cached_stable_shadows_ = stable_shadows;
        cached_light_center_ = center;
        cached_light_radius_ = radius;
        cached_light_cam_dist_ = cam_dist;
    }

    void configure_target(Size size, bool transparent) {
        if (swap_ && target_.width == size.width && target_.height == size.height && transparent_ == transparent) return;
        engine_->destroy(swap_);
        swap_ = engine_->createSwapChain(size.width, size.height, f::SwapChain::CONFIG_READABLE |
            (transparent ? f::SwapChain::CONFIG_TRANSPARENT : 0));
        view_->setViewport({0, 0, size.width, size.height});
        view_->setBlendMode(transparent ? f::BlendMode::TRANSLUCENT : f::BlendMode::OPAQUE);
        target_ = size;
        transparent_ = transparent;
    }

    void apply_camera_frame(const CameraFrame& frame) {
        camera_->lookAt(frame.position, frame.target, frame.up_hint);
        if (frame.perspective) {
            camera_->setProjection(frame.fov_rad * 180.0 / std::numbers::pi, frame.aspect,
                                   frame.near_plane, frame.far_plane);
        } else {
            const double half = frame.ortho_half_h;
            camera_->setProjection(f::Camera::Projection::ORTHO, -half * frame.aspect, half * frame.aspect,
                                   -half, half, frame.near_plane, frame.far_plane);
        }
    }

    // Optically centers the 2D projected silhouette in the viewport (used for stills & independent views).
    CameraFrame configure_centered_orbit(const Orbit& orbit, const std::vector<double3>& hull,
                                         double aspect, double fallback_radius) {
        CameraFrame frame;
        frame.aspect = aspect;
        const auto dir = direction(orbit);
        frame.forward = -dir;
        frame.right = orbit_right(orbit);
        frame.up_hint = frame.up = cross(frame.right, frame.forward);

        double min_x = std::numeric_limits<double>::infinity();
        double max_x = -std::numeric_limits<double>::infinity();
        double min_y = std::numeric_limits<double>::infinity();
        double max_y = -std::numeric_limits<double>::infinity();
        double min_z = std::numeric_limits<double>::infinity();
        double max_z = -std::numeric_limits<double>::infinity();
        for (const auto& p : hull) {
            const double px = dot(p, frame.right);
            const double py = dot(p, frame.up);
            const double pz = dot(p, dir);
            min_x = std::min(min_x, px); max_x = std::max(max_x, px);
            min_y = std::min(min_y, py); max_y = std::max(max_y, py);
            min_z = std::min(min_z, pz); max_z = std::max(max_z, pz);
        }
        const double cx = 0.5 * (min_x + max_x);
        const double cy = 0.5 * (min_y + max_y);
        const double cz = 0.5 * (min_z + max_z);
        double3 target = frame.right * cx + frame.up * cy + dir * cz;
        const double span_r = std::max(fallback_radius, 0.5 * std::sqrt(
            (max_x - min_x) * (max_x - min_x) + (max_y - min_y) * (max_y - min_y) + (max_z - min_z) * (max_z - min_z)));

        if (orbit.projection == Projection::orthographic) {
            const double half_w = 0.5 * (max_x - min_x) / aspect;
            const double half_h = 0.5 * (max_y - min_y);
            const double half = std::max({half_w, half_h, 1e-4}) * orbit.padding / orbit.zoom;
            frame.target = target;
            frame.position = target + dir * (span_r * 3.0);
            frame.near_plane = span_r * 0.01;
            frame.far_plane = span_r * 8.0;
            frame.perspective = false;
            frame.ortho_half_h = half;
            apply_camera_frame(frame);
            return frame;
        }

        const double fov_rad = radians(orbit.vertical_fov_degrees);
        const double tan_v = std::tan(fov_rad * 0.5);
        const double tan_h = tan_v * aspect;
        auto tight_dist = [&](const double3& tgt) {
            double d = span_r * 1.1;
            for (const auto& p : hull) {
                const double3 rel = p - tgt;
                const double z = dot(rel, dir);
                const double x = std::abs(dot(rel, frame.right));
                const double y = std::abs(dot(rel, frame.up));
                d = std::max({d, z + (y * orbit.padding) / tan_v, z + (x * orbit.padding) / tan_h});
            }
            return d;
        };
        double dist = tight_dist(target);
        // 3 fast perspective-NDC re-centering iterations for exact optical symmetry.
        for (int iter = 0; iter < 3; ++iter) {
            const double3 pos = target + dir * dist;
            double nmin_x = std::numeric_limits<double>::infinity(), nmax_x = -std::numeric_limits<double>::infinity();
            double nmin_y = std::numeric_limits<double>::infinity(), nmax_y = -std::numeric_limits<double>::infinity();
            for (const auto& p : hull) {
                const double3 v = p - pos;
                const double depth = std::max(1e-5, dot(v, frame.forward));
                const double nx = dot(v, frame.right) / (depth * tan_h);
                const double ny = dot(v, frame.up) / (depth * tan_v);
                nmin_x = std::min(nmin_x, nx); nmax_x = std::max(nmax_x, nx);
                nmin_y = std::min(nmin_y, ny); nmax_y = std::max(nmax_y, ny);
            }
            const double err_x = 0.5 * (nmin_x + nmax_x);
            const double err_y = 0.5 * (nmin_y + nmax_y);
            target += frame.right * (err_x * dist * tan_h) + frame.up * (err_y * dist * tan_v);
            dist = tight_dist(target);
        }
        dist /= orbit.zoom;
        frame.target = target;
        frame.position = target + dir * dist;
        frame.near_plane = std::max(1e-4, dist - span_r * 2.5);
        frame.far_plane = dist + span_r * 32.0;
        frame.perspective = true;
        frame.fov_rad = fov_rad;
        apply_camera_frame(frame);
        return frame;
    }

    CameraFrame configure_camera(const Shot& shot, double aspect, double3 center, double radius,
                                 double fit_ortho, double fit_persp) {
        CameraFrame frame;
        frame.aspect = aspect;
        if (shot.camera) {
            const auto& camera = *shot.camera;
            const double3 pos = math_vector(camera.position);
            const double3 tgt = math_vector(camera.target);
            const double3 up_hint = math_vector(camera.up);
            frame.position = pos;
            frame.target = tgt;
            frame.up_hint = up_hint;
            frame.forward = normalize(tgt - pos);
            frame.right = normalize(cross(frame.forward, up_hint));
            frame.up = normalize(cross(frame.right, frame.forward));
            frame.near_plane = camera.near_plane;
            frame.far_plane = camera.far_plane;
            if (camera.projection == Projection::perspective) {
                frame.perspective = true;
                frame.fov_rad = radians(camera.vertical_fov_degrees);
            } else {
                frame.perspective = false;
                frame.ortho_half_h = camera.orthographic_height / 2;
            }
            apply_camera_frame(frame);
            return frame;
        }
        const auto dir = direction(shot.orbit);
        frame.target = center;
        frame.forward = -dir;
        frame.right = orbit_right(shot.orbit);
        frame.up_hint = frame.up = cross(frame.right, frame.forward);
        if (shot.orbit.projection == Projection::perspective) {
            const double dist = fit_persp / shot.orbit.zoom;
            frame.position = center + dir * dist;
            frame.near_plane = std::max(1e-4, dist - radius * 2.5);
            frame.far_plane = dist + radius * 32.0;
            frame.perspective = true;
            frame.fov_rad = radians(shot.orbit.vertical_fov_degrees);
            apply_camera_frame(frame);
            return frame;
        }
        frame.position = center + dir * (radius * 3);
        const double half = fit_ortho / (2 * shot.orbit.zoom);
        frame.near_plane = radius * 0.01;
        frame.far_plane = radius * 8;
        frame.perspective = false;
        frame.ortho_half_h = half;
        apply_camera_frame(frame);
        return frame;
    }

    std::vector<float> evaluate_morph_weights(
        const MorphHull& mh, const std::optional<std::pair<std::size_t, float>>& clip_time) const {
        if (!clip_time) return mh.rest_weights;
        const auto [clip, time] = *clip_time;
        for (const auto& tr : weight_tracks_) {
            if (tr.clip != clip || tr.node != mh.node_index || tr.times.empty() || tr.stride == 0) continue;
            const std::size_t n = std::min(mh.target_deltas.size(), tr.stride);
            std::vector<float> out(mh.target_deltas.size(), 0.0f);
            const std::size_t kcount = tr.times.size();
            const std::size_t block = tr.interpolation == cgltf_interpolation_type_cubic_spline ? 3 : 1;
            auto val_at = [&](std::size_t k, std::size_t slot, std::size_t t) -> float {
                return tr.values[(k * block + slot) * tr.stride + t];
            };
            const std::size_t vslot = (block == 3) ? 1 : 0;
            if (kcount == 1 || time <= tr.times.front()) {
                for (std::size_t t = 0; t < n; ++t) out[t] = val_at(0, vslot, t);
                return out;
            }
            if (time >= tr.times.back()) {
                for (std::size_t t = 0; t < n; ++t) out[t] = val_at(kcount - 1, vslot, t);
                return out;
            }
            const auto it = std::upper_bound(tr.times.begin(), tr.times.end(), time);
            const std::size_t k1 = static_cast<std::size_t>(it - tr.times.begin());
            const std::size_t k0 = k1 - 1;
            const float dt = std::max(1e-8f, tr.times[k1] - tr.times[k0]);
            const float u = std::clamp((time - tr.times[k0]) / dt, 0.0f, 1.0f);
            if (tr.interpolation == cgltf_interpolation_type_step) {
                for (std::size_t t = 0; t < n; ++t) out[t] = val_at(k0, 0, t);
            } else if (tr.interpolation == cgltf_interpolation_type_cubic_spline) {
                const float u2 = u * u, u3 = u2 * u;
                const float h00 = 2 * u3 - 3 * u2 + 1;
                const float h10 = u3 - 2 * u2 + u;
                const float h01 = -2 * u3 + 3 * u2;
                const float h11 = u3 - u2;
                for (std::size_t t = 0; t < n; ++t) {
                    out[t] = h00 * val_at(k0, 1, t) + h10 * dt * val_at(k0, 2, t) +
                             h01 * val_at(k1, 1, t) + h11 * dt * val_at(k1, 0, t);
                }
            } else {
                for (std::size_t t = 0; t < n; ++t) {
                    out[t] = val_at(k0, 0, t) * (1.0f - u) + val_at(k1, 0, t) * u;
                }
            }
            return out;
        }
        return mh.rest_weights;
    }

    std::vector<double3> gather_active_hull(const std::optional<std::pair<std::size_t, float>>& clip_time) const {
        auto& tm = engine_->getTransformManager();
        auto& rm = engine_->getRenderableManager();
        std::vector<double3> world_pts;
        std::size_t est = 0;
        for (const auto entity : active_entities_) {
            if (auto it = entity_local_hull_.find(entity.getId()); it != entity_local_hull_.end()) {
                est += it->second.pts.size();
            } else if (rm.hasComponent(entity)) {
                est += 8;
            }
        }
        const std::size_t stride = est > 4096 ? std::max<std::size_t>(1, est / 4096) : 1;
        world_pts.reserve(std::min<std::size_t>(est, 4800));
        for (const auto entity : active_entities_) {
            const auto ti = tm.getInstance(entity);
            if (!ti.isValid()) continue;
            const mat4f world = tm.getWorldTransform(ti);
            if (auto it = entity_local_hull_.find(entity.getId()); it != entity_local_hull_.end()) {
                const auto& hull = it->second;
                const auto& pts = hull.pts;
                const auto mit = morph_hulls_.find(entity.getId());
                std::vector<float> morph_w;
                if (mit != morph_hulls_.end()) morph_w = evaluate_morph_weights(mit->second, clip_time);
                auto morphed = [&](std::size_t i) -> float3 {
                    float3 p = pts[i];
                    if (mit != morph_hulls_.end()) {
                        const auto& deltas = mit->second.target_deltas;
                        for (std::size_t t = 0; t < morph_w.size() && t < deltas.size(); ++t) {
                            if (morph_w[t] != 0.0f && i < deltas[t].size()) p += deltas[t][i] * morph_w[t];
                        }
                    }
                    return p;
                };
                if (const auto skin = skins_.find(entity.getId()); skin != skins_.end()) {
                    const auto palette = skin_palette(prepared_->getInstance(), skin->second.skin);
                    for (std::size_t i = 0; i < pts.size(); ++i)
                        world_pts.emplace_back(deform(palette, skin->second.influences[i], morphed(i)));
                    continue;
                }
                auto emit_local = [&](std::size_t i) {
                    const float3 mp = morphed(i);
                    const auto w = world * f::math::float4{mp.x, mp.y, mp.z, 1.0f};
                    if (std::isfinite(w.x) && std::isfinite(w.y) && std::isfinite(w.z)) {
                        world_pts.push_back({w.x, w.y, w.z});
                    }
                };
                // Always include every extremal vertex (base + morph extrema) unconditionally,
                // then stride only the remaining interior uniform samples.
                const std::size_t forced = std::min(hull.forced_count, pts.size());
                for (std::size_t i = 0; i < forced; ++i) emit_local(i);
                for (std::size_t i = forced; i < pts.size(); i += stride) emit_local(i);
            } else {
                const auto ri = rm.getInstance(entity);
                if (!ri.isValid()) continue;
                const auto box = rm.getAxisAlignedBoundingBox(ri);
                if (box.isEmpty()) continue;
                const float3 lo = box.center - box.halfExtent;
                const float3 hi = box.center + box.halfExtent;
                for (int sx = 0; sx < 2; ++sx) {
                    for (int sy = 0; sy < 2; ++sy) {
                        for (int sz = 0; sz < 2; ++sz) {
                            const auto w = world * f::math::float4{sx ? hi.x : lo.x, sy ? hi.y : lo.y, sz ? hi.z : lo.z, 1.0f};
                            if (std::isfinite(w.x) && std::isfinite(w.y) && std::isfinite(w.z)) {
                                world_pts.push_back({w.x, w.y, w.z});
                            }
                        }
                    }
                }
            }
        }
        if (world_pts.empty()) {
            const float3 lo = active_bounds_.min;
            const float3 hi = active_bounds_.max;
            for (int sx = 0; sx < 2; ++sx) {
                for (int sy = 0; sy < 2; ++sy) {
                    for (int sz = 0; sz < 2; ++sz) {
                        world_pts.push_back({sx ? hi.x : lo.x, sy ? hi.y : lo.y, sz ? hi.z : lo.z});
                    }
                }
            }
        }
        return world_pts;
    }

#if defined(__APPLE__)
    std::unique_ptr<f::backend::PlatformMetal> platform_;
#else
    std::unique_ptr<Platform> platform_;
#endif
    f::Engine* engine_ = nullptr;
    f::Renderer* renderer_ = nullptr;
    f::Scene* scene_ = nullptr;
    f::View* view_ = nullptr;
    f::SwapChain* swap_ = nullptr;
    f::Camera* camera_ = nullptr;
    utils::Entity camera_entity_;
    std::vector<std::unique_ptr<detail::LoadedEnvironment>> env_cache_;
    detail::LoadedEnvironment* active_env_ = nullptr;
    detail::PrefilterCachePtr prefilter_cache_;
    bool lights_configured_ = false, cached_any_shadows_ = false, cached_stable_shadows_ = false;
    std::vector<DirectionalLight> cached_lights_;
    std::vector<SpotLight> cached_spots_;
    std::uint32_t cached_shadow_size_ = 0;
    float cached_shadow_softness_ = 0.0f;
    double3 cached_light_center_{0, 0, 0};
    double cached_light_radius_ = 0.0, cached_light_cam_dist_ = 0.0;
    struct CachedColorGrading {
        ToneMapper tm;
        float exp, con, sat;
        f::ColorGrading* grading = nullptr;
    };
    std::vector<CachedColorGrading> color_grading_cache_;
    std::vector<std::uint8_t> refl_sharp_, refl_soft_;
    std::vector<int> refl_contact_y_;
    std::vector<float> refl_smooth_contact_;
    f::Material* mat_clay_ = nullptr;
    f::Material* mat_normals_ = nullptr;
    f::Material* mat_toon_ = nullptr;
    f::Material* mat_uv_checker_ = nullptr;
    f::Material* mat_wireframe_ = nullptr;
    f::Material* mat_shadow_catcher_ = nullptr;
    f::Material* mat_floor_ = nullptr;
    f::Material* mat_backdrop_ = nullptr;
    f::Material* mat_skybox_ = nullptr;
    f::Material* mat_flat_ = nullptr;
    f::Material* mat_xray_ = nullptr;
    f::Material* mat_zebra_ = nullptr;
    f::Material* mat_matcap_ = nullptr;
    f::Material* mat_depth_ = nullptr;
    f::MaterialInstance* inst_clay_ = nullptr;
    f::MaterialInstance* inst_clay_wire_ = nullptr;
    f::MaterialInstance* inst_normals_ = nullptr;
    f::MaterialInstance* inst_toon_ = nullptr;
    f::MaterialInstance* inst_uv_checker_ = nullptr;
    f::MaterialInstance* inst_wireframe_ = nullptr;
    f::MaterialInstance* inst_shadow_catcher_ = nullptr;
    f::MaterialInstance* inst_floor_ = nullptr;
    f::MaterialInstance* inst_backdrop_ = nullptr;
    f::MaterialInstance* inst_skybox_ = nullptr;
    f::MaterialInstance* inst_xray_ = nullptr;
    f::MaterialInstance* inst_zebra_ = nullptr;
    f::MaterialInstance* inst_matcap_ = nullptr;
    f::MaterialInstance* inst_depth_ = nullptr;
    std::vector<f::MaterialInstance*> part_instances_;
    Style part_instances_mode_ = Style::pbr;
    f::SwapChain* refl_swap_ = nullptr;
    Size refl_size_{0, 0};
    f::Texture* refl_tex_ = nullptr;
    f::Texture* dummy_refl_tex_ = nullptr;
    f::Texture* dummy_white_tex_ = nullptr;
    f::Texture* floor_albedo_tex_ = nullptr;
    std::filesystem::path floor_albedo_path_;
    detail::FileStamp floor_albedo_stamp_;
    f::VertexBuffer* floor_vb_ = nullptr;
    f::IndexBuffer* floor_ib_ = nullptr;
    f::VertexBuffer* backdrop_vb_ = nullptr;
    f::IndexBuffer* backdrop_ib_ = nullptr;
    utils::Entity floor_entity_{}, backdrop_entity_{};
    bool floor_active_ = false, backdrop_active_ = false, backdrop_is_skybox_ = false;
    float skybox_rotation_deg_ = 0.0f, skybox_intensity_ = 30000.0f;
    std::vector<WireframeMesh> wireframes_;
    bool wireframes_built_ = false, wireframes_in_scene_ = false, mesh_hidden_for_wire_ = false;
    Style active_style_ = Style::pbr;
    std::vector<utils::Entity> direct_lights_;
    std::unique_ptr<utils::NameComponentManager> names_;
    gltf::AssetLoader* loader_ = nullptr;
    gltf::FilamentAsset* prepared_ = nullptr;
    f::Aabb bounds_{}, active_bounds_{};
    std::vector<utils::Entity> node_entities_;
    std::vector<utils::Entity> active_entities_;
    std::vector<std::size_t> selected_nodes_;
    std::vector<std::pair<utils::Entity, mat4f>> rest_transforms_;
    std::vector<std::pair<utils::Entity, std::vector<float>>> rest_morphs_;
    std::vector<PrimitiveMaterial> default_materials_;
    std::unordered_map<std::uint32_t, MorphHull> morph_hulls_;
    std::vector<WeightTrack> weight_tracks_;
    std::vector<std::vector<float>> clip_keyframes_;
    std::unordered_map<std::uint32_t, LocalHull> entity_local_hull_;
    std::unordered_map<std::uint32_t, std::size_t> entity_part_index_;
    std::size_t part_count_ = 0;
    std::unique_ptr<gltf::MaterialProvider> materials_;
    std::unique_ptr<gltf::TextureProvider> images_, ktx2_;
    std::shared_ptr<const detail::AssetData> source_;
    std::optional<std::size_t> animated_clip_, scene_id_, variant_;
    Size target_;
    bool scene_set_ = false, transparent_ = false, active_ = false;
    bool pose_dirty_ = false, explode_dirty_ = false, root_dirty_ = false, shadows_on_asset_ = false;
};

Renderer::Renderer(const RendererOptions& options) : impl_(std::make_unique<Impl>()) {
    impl_->start(options);
}

Renderer::~Renderer() = default;
const Adapter& Renderer::adapter() const noexcept { return impl_->adapter; }

Image Renderer::render(const Asset& asset, const RenderRequest& request) {
    if (request.shots.size() != 1) throw std::invalid_argument("use the frame callback to render multiple shots");
    Image image;
    render(asset, request, [&](std::size_t, Image&& frame) { image = std::move(frame); });
    return image;
}

void Renderer::render(const Asset& asset, const RenderRequest& request,
                      const std::function<void(std::size_t, Image&&)>& on_frame) {
    if (!on_frame) throw std::invalid_argument("a render frame callback is required");
    impl_->run(asset.data_, request, on_frame);
}

} // namespace frame3d
