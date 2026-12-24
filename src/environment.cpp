#include "environment.hpp"
#include "detail.hpp"

#include <filament-iblprefilter/IBLPrefilterContext.h>
#include <ktxreader/Ktx1Reader.h>
#include <libdeflate.h>
#include <math/vec3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Minimal zlib-compatible shim backed by libdeflate so TinyEXR needs no miniz or zlib dependency.
namespace {
using Bytef = unsigned char;
using uLong = unsigned long;
using uLongf = unsigned long;
constexpr int Z_OK = 0;

uLong compressBound(uLong source_len) {
    return static_cast<uLong>(libdeflate_zlib_compress_bound(nullptr, static_cast<std::size_t>(source_len)));
}
int compress(Bytef* dest, uLongf* dest_len, const Bytef* source, uLong source_len) {
    auto* c = libdeflate_alloc_compressor(6);
    if (!c) return -1;
    const std::size_t out = libdeflate_zlib_compress(c, source, source_len, dest, *dest_len);
    libdeflate_free_compressor(c);
    if (out == 0) return -1;
    *dest_len = static_cast<uLongf>(out);
    return Z_OK;
}
int uncompress(Bytef* dest, uLongf* dest_len, const Bytef* source, uLong source_len) {
    auto* d = libdeflate_alloc_decompressor();
    if (!d) return -1;
    std::size_t actual = 0;
    const auto res = libdeflate_zlib_decompress(d, source, source_len, dest, *dest_len, &actual);
    libdeflate_free_decompressor(d);
    if (res != LIBDEFLATE_SUCCESS) return -1;
    *dest_len = static_cast<uLongf>(actual);
    return Z_OK;
}
} // namespace

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define TINYEXR_USE_MINIZ 0
#define TINYEXR_USE_PIZ 1
#define TINYEXR_USE_ZFP 0
#define TINYEXR_IMPLEMENTATION
#include <tinyexr.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

extern "C" {
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
float* stbi_loadf_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
void stbi_image_free(void* retval_from_stbi_load);
}

namespace frame3d::detail {
namespace {

namespace f = filament;
using f::math::float3;

constexpr float kPi = 3.14159265358979323846f;

std::string lowercase_ext(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

std::array<float3, 9> read_sh(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("missing spherical harmonics sidecar " + path.string());
    std::array<float3, 9> bands{};
    std::size_t index = 0;
    std::string line;
    while (index < bands.size() && std::getline(input, line)) {
        const auto open = line.find('(');
        const auto close = line.find(')', open == std::string::npos ? 0 : open);
        if (open == std::string::npos || close == std::string::npos) continue;
        std::string values = line.substr(open + 1, close - open - 1);
        std::replace(values.begin(), values.end(), ',', ' ');
        std::istringstream parser(values);
        if (parser >> bands[index].x >> bands[index].y >> bands[index].z) ++index;
    }
    if (index != bands.size()) throw std::runtime_error("invalid spherical harmonics in " + path.string());
    return bands;
}

struct Softbox {
    float3 dir;        // unit direction from origin to lightbank center
    float3 color;      // linear HDR radiance
    float half_w;      // tangent-plane half-width of rectangular softbox
    float half_h;      // tangent-plane half-height of rectangular softbox
    float feather;     // edge feather softness
};

struct StudioRecipe {
    float3 zenith;
    float3 horizon;
    float3 nadir;
    std::vector<Softbox> panels;
};

float3 norm3(float3 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 1e-6f ? float3{v.x / l, v.y / l, v.z / l} : float3{0.0f, 1.0f, 0.0f};
}

float3 cross3(float3 a, float3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

float dot3(float3 a, float3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

StudioRecipe procedural_recipe(std::string_view name) {
    if (name == "neutral") {
        // White room bounce and asymmetric light banks for neutral product rendering.
        // Narrow banks break up mirror reflections without tinting diffuse albedo.
        return {
            .zenith = {0.72f, 0.72f, 0.72f},
            .horizon = {0.29f, 0.29f, 0.29f},
            .nadir = {0.15f, 0.15f, 0.15f},
            .panels = {
                {norm3({-1, .53f, .55f}), {20,20,20}, .16f, .23f, .045f},
                {norm3({-1, .75f,-.32f}), {18,18,18}, .13f, .14f, .04f},
                {norm3({ 1, .57f, 0}), {8,8,8}, .24f, .25f, .07f},
                {norm3({ 0, .38f, 1}), {6,6,6}, .28f, .25f, .06f},
                {norm3({ .54f, .3f,-1}), {16,16,16}, .15f, .16f, .04f},
                {norm3({-.48f, .9f,-1}), {18,18,18}, .15f, .15f, .04f},
            },
        };
    }
    if (name == "swatch") {
        // A broad high key and a cool strip just behind the left silhouette.
        return {
            .zenith = {.6f,.6f,.6f}, .horizon = {.19f,.19f,.19f}, .nadir = {.035f,.035f,.035f},
            .panels = {
                {norm3({.91f,1,-.38f}), {15,14.9f,14.8f}, .45f,.46f,.34f},
                {norm3({-1,.12f,-.95f}), {10,13,16}, .32f,.92f,.27f},
                {norm3({0,.42f,1}), {1.8f,1.8f,1.8f}, .46f,.54f,.24f},
            },
        };
    }
    if (name == "color-gels") {
        return {
            .zenith = {.18f,.18f,.25f}, .horizon = {.025f,.03f,.06f}, .nadir = {.01f,.01f,.025f},
            .panels = {
                {norm3({-1,.38f,.25f}), {.4f,11,9}, .22f,.66f,.11f},
                {norm3({.75f,.5f,-1}), {2,3,18}, .32f,.5f,.14f},
                {norm3({.2f,.9f,.6f}), {5,5,6}, .65f,.24f,.15f},
            },
        };
    }
    if (name == "gallery" || name == "gallery-dark") {
        return {
            .zenith = {0.06f, 0.068f, 0.095f},
            .horizon = {0.038f, 0.042f, 0.062f},
            .nadir = {0.015f, 0.015f, 0.022f},
            .panels = {
                // Wide crisp overhead lightbank (clean top specular sweep)
                {norm3({0.10f, 0.96f, 0.22f}), {7.5f, 7.4f, 7.2f}, 0.65f, 0.34f, 0.14f},
                // Main warm-white studio key softbox front-right
                {norm3({0.72f, 0.50f, 0.68f}), {8.5f, 8.1f, 7.5f}, 0.42f, 0.52f, 0.14f},
                // Tall cool violet-indigo rim strip back-left (sharp silhouette separation + floor glow)
                {norm3({-0.82f, 0.32f, -0.72f}), {5.8f, 5.4f, 8.8f}, 0.20f, 0.72f, 0.12f},
                // Subtle cool fill strip front-left
                {norm3({-0.84f, 0.22f, 0.52f}), {1.6f, 1.75f, 2.35f}, 0.35f, 0.55f, 0.22f},
                // Negative-fill dark absorber card opposite key for deeper metallic contrast
                {norm3({-0.62f, 0.12f, -0.10f}), {-0.035f, -0.035f, -0.045f}, 0.50f, 0.65f, 0.18f},
            },
        };
    }
    if (name == "softbox" || name == "showroom" || name == "product") {
        return {
            .zenith = {0.72f, 0.75f, 0.80f},
            .horizon = {0.42f, 0.44f, 0.48f},
            .nadir = {0.16f, 0.17f, 0.19f},
            .panels = {
                // Large architectural overhead automotive/product lightbank
                {norm3({0.0f, 0.99f, 0.12f}), {10.5f, 10.6f, 10.8f}, 0.95f, 0.48f, 0.16f},
                // Tall vertical front-right specular strip
                {norm3({0.78f, 0.38f, 0.62f}), {7.2f, 7.1f, 6.9f}, 0.34f, 0.68f, 0.14f},
                // Balanced cool front-left fill bank
                {norm3({-0.78f, 0.36f, 0.60f}), {4.6f, 4.8f, 5.1f}, 0.42f, 0.60f, 0.18f},
                // Crisp back-edge rim strip
                {norm3({-0.18f, 0.55f, -0.85f}), {6.5f, 6.6f, 7.0f}, 0.72f, 0.18f, 0.10f},
            },
        };
    }
    if (name == "pastel") {
        return {
            .zenith = {0.92f, 0.88f, 1.02f},
            .horizon = {0.78f, 0.74f, 0.88f},
            .nadir = {0.52f, 0.50f, 0.60f},
            .panels = {
                {norm3({0.45f, 0.78f, 0.65f}), {5.2f, 5.0f, 5.5f}, 0.65f, 0.55f, 0.26f},
                {norm3({-0.65f, 0.52f, 0.60f}), {3.8f, 4.1f, 4.8f}, 0.60f, 0.55f, 0.28f},
                {norm3({0.0f, 0.42f, -0.90f}), {3.8f, 3.6f, 4.6f}, 0.75f, 0.30f, 0.22f},
            },
        };
    }
    if (name == "dramatic" || name == "low-key") {
        return {
            .zenith = {0.035f, 0.04f, 0.052f},
            .horizon = {0.018f, 0.020f, 0.028f},
            .nadir = {0.008f, 0.009f, 0.012f},
            .panels = {
                // High-contrast narrow vertical side strip key (sculpts metallic busts, watches, characters)
                {norm3({0.88f, 0.50f, 0.32f}), {14.0f, 13.6f, 13.0f}, 0.24f, 0.65f, 0.09f},
                // Razor-sharp cool-steel opposing rim strip
                {norm3({-0.85f, 0.42f, -0.62f}), {9.0f, 9.8f, 11.8f}, 0.16f, 0.72f, 0.08f},
                // Subtle narrow overhead hair-light strip
                {norm3({0.05f, 0.97f, -0.18f}), {3.6f, 3.7f, 4.0f}, 0.45f, 0.16f, 0.10f},
            },
        };
    }
    if (name == "warm" || name == "editorial") {
        return {
            .zenith = {0.09f, 0.07f, 0.055f},
            .horizon = {0.055f, 0.040f, 0.028f},
            .nadir = {0.025f, 0.018f, 0.012f},
            .panels = {
                // Rich tungsten key window
                {norm3({0.72f, 0.56f, 0.62f}), {10.2f, 7.6f, 4.6f}, 0.42f, 0.56f, 0.14f},
                // Warm overhead museum bounce
                {norm3({-0.08f, 0.95f, 0.25f}), {4.2f, 3.4f, 2.5f}, 0.62f, 0.36f, 0.18f},
                // Cool-amber subtle rim strip for silhouette polish
                {norm3({-0.82f, 0.34f, -0.70f}), {5.4f, 4.6f, 3.8f}, 0.22f, 0.68f, 0.12f},
            },
        };
    }
    if (name == "cad") {
        return {
            .zenith = {0.68f, 0.72f, 0.78f},
            .horizon = {0.52f, 0.55f, 0.60f},
            .nadir = {0.32f, 0.35f, 0.40f},
            .panels = {
                {norm3({0.55f, 0.75f, 0.65f}), {4.8f, 4.9f, 5.1f}, 0.65f, 0.48f, 0.20f},
                {norm3({-0.65f, 0.50f, 0.55f}), {3.4f, 3.6f, 3.9f}, 0.60f, 0.48f, 0.22f},
                {norm3({0.0f, 0.50f, -0.85f}), {3.2f, 3.3f, 3.5f}, 0.70f, 0.28f, 0.18f},
            },
        };
    }
    if (name != "studio") throw std::invalid_argument("unknown procedural environment: " + std::string(name));
    return {
        .zenith = {0.30f, 0.32f, 0.36f},
        .horizon = {0.18f, 0.19f, 0.22f},
        .nadir = {0.07f, 0.075f, 0.09f},
        .panels = {
            {norm3({0.66f, 0.62f, 0.64f}), {8.4f, 8.2f, 7.8f}, 0.44f, 0.52f, 0.14f},
            {norm3({-0.75f, 0.38f, 0.55f}), {3.8f, 4.1f, 4.7f}, 0.42f, 0.55f, 0.18f},
            {norm3({-0.25f, 0.58f, -0.85f}), {5.6f, 5.7f, 6.2f}, 0.68f, 0.22f, 0.12f},
            {norm3({0.0f, 0.98f, 0.15f}), {5.0f, 5.0f, 5.1f}, 0.72f, 0.36f, 0.16f},
        },
    };
}

float smoothstep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / std::max(edge1 - edge0, 1e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::vector<float> synthesize_procedural_equirect(std::string_view name, std::uint32_t width, std::uint32_t height) {
    const StudioRecipe recipe = procedural_recipe(name);
    struct PreparedPanel {
        float3 dir;
        float3 right;
        float3 up;
        float3 color;
        float half_w;
        float half_h;
        float feather;
    };
    std::vector<PreparedPanel> panels;
    panels.reserve(recipe.panels.size());
    for (const auto& p : recipe.panels) {
        const float3 up_ref = std::abs(p.dir.y) > 0.94f ? float3{0.0f, 0.0f, 1.0f} : float3{0.0f, 1.0f, 0.0f};
        const float3 r = norm3(cross3(up_ref, p.dir));
        const float3 u = cross3(p.dir, r);
        panels.push_back({p.dir, r, u, p.color, p.half_w, p.half_h, p.feather});
    }

    std::vector<float> sin_phi(width), cos_phi(width);
    for (std::uint32_t x = 0; x < width; ++x) {
        const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
        const float phi = (u - 0.5f) * 2.0f * kPi;
        sin_phi[x] = std::sin(phi);
        cos_phi[x] = std::cos(phi);
    }

    std::vector<float> pixels(static_cast<std::size_t>(width) * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
        const float theta = v * kPi; // 0 = zenith (+Y), pi = nadir (-Y)
        const float sin_t = std::sin(theta);
        const float cos_t = std::cos(theta);
        const float3 base_col = (cos_t >= 0.0f)
            ? (recipe.horizon * (1.0f - std::pow(cos_t, 0.65f)) + recipe.zenith * std::pow(cos_t, 0.65f))
            : (recipe.horizon * (1.0f - std::pow(-cos_t, 0.65f)) + recipe.nadir * std::pow(-cos_t, 0.65f));
        float* row = pixels.data() + static_cast<std::size_t>(y) * width * 4;
        for (std::uint32_t x = 0; x < width; ++x) {
            const float3 dir{sin_t * sin_phi[x], cos_t, sin_t * cos_phi[x]};
            float3 c = base_col;
            for (const auto& panel : panels) {
                const float d = dot3(dir, panel.dir);
                if (d <= 0.08f) continue;
                const float inv_d = 1.0f / d;
                const float pu = dot3(dir, panel.right) * inv_d;
                const float pv = dot3(dir, panel.up) * inv_d;
                const float dx = std::max(std::abs(pu) - panel.half_w, 0.0f);
                const float dy = std::max(std::abs(pv) - panel.half_h, 0.0f);
                const float dist_sq = dx * dx + dy * dy;
                if (dist_sq >= panel.feather * panel.feather) continue;
                const float dist = std::sqrt(dist_sq);
                const float mask = 1.0f - smoothstep(0.0f, panel.feather, dist);
                if (mask > 0.0f) {
                    const float nx = std::clamp(std::abs(pu) / std::max(panel.half_w, 1e-4f), 0.0f, 1.0f);
                    const float ny = std::clamp(std::abs(pv) / std::max(panel.half_h, 1e-4f), 0.0f, 1.0f);
                    const float profile = 0.84f + 0.16f * (1.0f - 0.5f * (nx * nx + ny * ny));
                    c = c + panel.color * (mask * profile);
                }
            }
            float* dst = row + static_cast<std::size_t>(x) * 4;
            dst[0] = std::max(0.0f, c.x);
            dst[1] = std::max(0.0f, c.y);
            dst[2] = std::max(0.0f, c.z);
            dst[3] = 1.0f;
        }
    }
    return pixels;
}

} // namespace

struct PrefilterCache {
    IBLPrefilterContext ctx;
    IBLPrefilterContext::EquirectangularToCubemap to_cube;
    std::uint16_t spec_samples = 0;
    std::uint8_t spec_levels = 0;
    std::unique_ptr<IBLPrefilterContext::SpecularFilter> spec_filter;
    std::unique_ptr<IBLPrefilterContext::IrradianceFilter> irr_filter;

    explicit PrefilterCache(f::Engine& engine) : ctx(engine), to_cube(ctx) {}

    void prepare(std::uint16_t samples, std::uint8_t levels) {
        if (spec_filter && irr_filter && spec_samples == samples && spec_levels == levels) return;
        spec_filter = std::make_unique<IBLPrefilterContext::SpecularFilter>(
            ctx, IBLPrefilterContext::SpecularFilter::Config{.sampleCount = samples, .levelCount = levels});
        irr_filter = std::make_unique<IBLPrefilterContext::IrradianceFilter>(
            ctx, IBLPrefilterContext::IrradianceFilter::Config{.sampleCount = samples});
        spec_samples = samples;
        spec_levels = levels;
    }
};

void PrefilterCacheDeleter::operator()(PrefilterCache* p) const noexcept { delete p; }

namespace {

LoadedEnvironment prefilter_equirect_float(f::Engine& engine, std::string key,
                                           std::vector<float>&& rgba,
                                           std::uint32_t width, std::uint32_t height,
                                           float intensity,
                                           bool software_adapter,
                                           bool is_procedural,
                                           PrefilterCachePtr* cache_slot) {
    // Ensure exact 2:1 power-of-two equirectangular texture as required by IBLPrefilterContext.
    const std::uint32_t max_h = software_adapter ? 256u : 512u;
    const std::uint32_t target_h = std::clamp<std::uint32_t>(
        height >= max_h ? max_h : (height >= 256u ? 256u : 128u), 128u, max_h);
    const std::uint32_t target_w = target_h * 2;
    auto upload = std::make_unique<std::vector<float>>(static_cast<std::size_t>(target_w) * target_h * 4);
    if (width == target_w && height == target_h) {
        *upload = std::move(rgba);
    } else {
        for (std::uint32_t y = 0; y < target_h; ++y) {
            const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(height) / static_cast<float>(target_h) - 0.5f;
            const std::uint32_t y0 = static_cast<std::uint32_t>(std::clamp<int>(static_cast<int>(std::floor(sy)), 0, static_cast<int>(height) - 1));
            const std::uint32_t y1 = std::min(y0 + 1, height - 1);
            const float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
            for (std::uint32_t x = 0; x < target_w; ++x) {
                const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(width) / static_cast<float>(target_w) - 0.5f;
                const std::uint32_t x0 = static_cast<std::uint32_t>(std::clamp<int>(static_cast<int>(std::floor(sx)), 0, static_cast<int>(width) - 1));
                const std::uint32_t x1 = (x0 + 1) % width;
                const float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);
                const float* p00 = rgba.data() + (static_cast<std::size_t>(y0) * width + x0) * 4;
                const float* p10 = rgba.data() + (static_cast<std::size_t>(y0) * width + x1) * 4;
                const float* p01 = rgba.data() + (static_cast<std::size_t>(y1) * width + x0) * 4;
                const float* p11 = rgba.data() + (static_cast<std::size_t>(y1) * width + x1) * 4;
                float* dst = upload->data() + (static_cast<std::size_t>(y) * target_w + x) * 4;
                for (int c = 0; c < 3; ++c) {
                    const float top = p00[c] * (1.0f - fx) + p10[c] * fx;
                    const float bot = p01[c] * (1.0f - fx) + p11[c] * fx;
                    const float val = top * (1.0f - fy) + bot * fy;
                    dst[c] = (std::isfinite(val) && val > 0.0f) ? std::min(val, 16384.0f) : 0.0f;
                }
                dst[3] = 1.0f;
            }
        }
    }

    auto* raw_ptr = upload.get();
    f::Texture* equirect = f::Texture::Builder()
        .width(target_w)
        .height(target_h)
        .levels(0xff)
        .format(f::Texture::InternalFormat::RGBA16F)
        .sampler(f::Texture::Sampler::SAMPLER_2D)
        .usage(f::Texture::Usage::DEFAULT | f::Texture::Usage::GEN_MIPMAPPABLE)
        .build(engine);
    if (!equirect) throw std::runtime_error("could not allocate HDR equirectangular texture");
    f::Texture::PixelBufferDescriptor pbd(
        raw_ptr->data(), raw_ptr->size() * sizeof(float),
        f::Texture::Format::RGBA, f::Texture::Type::FLOAT,
        [](void*, std::size_t, void* user) { delete static_cast<std::vector<float>*>(user); },
        upload.release());
    equirect->setImage(engine, 0, std::move(pbd));
    equirect->generateMipmaps(engine);

    LoadedEnvironment env;
    env.key = std::move(key);
    const std::uint32_t cube_size = software_adapter ? 128u : (is_procedural ? 256u : (target_h >= 512u ? 512u : 256u));
    const std::uint16_t samples = software_adapter ? (is_procedural ? 32u : 48u) : (is_procedural ? 128u : 256u);
    const std::uint8_t levels = software_adapter ? 5u : 6u;
    {
        PrefilterCachePtr local_cache;
        PrefilterCache* pcache = nullptr;
        if (cache_slot) {
            if (!*cache_slot) cache_slot->reset(new PrefilterCache(engine));
            pcache = cache_slot->get();
        } else {
            local_cache.reset(new PrefilterCache(engine));
            pcache = local_cache.get();
        }
        pcache->prepare(samples, levels);

        f::Texture* cube_out = f::Texture::Builder()
            .width(cube_size).height(cube_size).levels(0xff)
            .format(f::Texture::InternalFormat::RGBA16F)
            .sampler(f::Texture::Sampler::SAMPLER_CUBEMAP)
            .usage(f::Texture::Usage::DEFAULT | f::Texture::Usage::COLOR_ATTACHMENT | f::Texture::Usage::GEN_MIPMAPPABLE)
            .build(engine);
        env.skybox_cubemap = pcache->to_cube(equirect, cube_out);
        env.reflections = (*pcache->spec_filter)(env.skybox_cubemap);
        env.irradiance = (*pcache->irr_filter)(env.skybox_cubemap);
    }
    engine.destroy(equirect);

    if (!env.reflections || !env.irradiance) {
        env.destroy(&engine);
        throw std::runtime_error("could not prefilter HDR environment");
    }

    env.indirect_light = f::IndirectLight::Builder()
        .reflections(env.reflections)
        .irradiance(env.irradiance)
        .intensity(intensity)
        .build(engine);
    env.skybox = f::Skybox::Builder()
        .environment(env.skybox_cubemap)
        .intensity(intensity)
        .build(engine);
    return env;
}

float srgb_u8_to_linear(std::uint8_t u) {
    const float c = static_cast<float>(u) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

struct GainMapParams {
    bool found = false;
    std::array<float, 3> gain_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> gain_max{1.0f, 1.0f, 1.0f};
    std::array<float, 3> gamma{1.0f, 1.0f, 1.0f};
    std::array<float, 3> offset_sdr{0.015625f, 0.015625f, 0.015625f};
    std::array<float, 3> offset_hdr{0.015625f, 0.015625f, 0.015625f};
};

bool parse_xmp_vec3(std::string_view xml, std::string_view attr, std::array<float, 3>& out) {
    // Form 1: hdrgm:Attr="v" or hdrgm:Attr="v0,v1,v2"
    std::string needle = std::string("hdrgm:") + std::string(attr) + "=\"";
    if (const auto pos = xml.find(needle); pos != std::string_view::npos) {
        const auto start = pos + needle.size();
        const auto end = xml.find('"', start);
        if (end != std::string_view::npos) {
            std::string val(xml.substr(start, end - start));
            std::replace(val.begin(), val.end(), ',', ' ');
            std::istringstream ss(val);
            float a = 0, b = 0, c = 0;
            if (ss >> a) {
                if (ss >> b >> c) out = {a, b, c};
                else out = {a, a, a};
                return true;
            }
        }
    }
    // Form 2: <hdrgm:Attr><rdf:Seq><rdf:li>...</rdf:li></rdf:Seq></hdrgm:Attr>
    std::string open = std::string("<hdrgm:") + std::string(attr) + ">";
    std::string close = std::string("</hdrgm:") + std::string(attr) + ">";
    if (const auto pos = xml.find(open); pos != std::string_view::npos) {
        const auto end = xml.find(close, pos + open.size());
        if (end != std::string_view::npos) {
            std::string_view body = xml.substr(pos + open.size(), end - (pos + open.size()));
            std::vector<float> vals;
            std::size_t cur = 0;
            while (vals.size() < 3) {
                const auto li = body.find("<rdf:li>", cur);
                if (li == std::string_view::npos) break;
                const auto li_end = body.find("</rdf:li>", li + 8);
                if (li_end == std::string_view::npos) break;
                try {
                    vals.push_back(std::stof(std::string(body.substr(li + 8, li_end - (li + 8)))));
                } catch (...) {}
                cur = li_end + 9;
            }
            if (vals.size() == 1) { out = {vals[0], vals[0], vals[0]}; return true; }
            if (vals.size() == 3) { out = {vals[0], vals[1], vals[2]}; return true; }
        }
    }
    return false;
}

GainMapParams parse_gain_map_xmp(std::span<const std::uint8_t> jpeg) {
    GainMapParams params;
    // Scan JPEG APP1 XMP segments ("http://ns.adobe.com/xap/1.0/\0")
    constexpr std::string_view kXmpSig("http://ns.adobe.com/xap/1.0/\0", 29);
    if (jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) return params;
    std::size_t pos = 2;
    while (pos + 4 <= jpeg.size() && jpeg[pos] == 0xFF) {
        const std::uint8_t marker = jpeg[pos + 1];
        if (marker == 0xDA || marker == 0xD9) break; // SOS or EOI
        const std::uint16_t len = static_cast<std::uint16_t>((jpeg[pos + 2] << 8) | jpeg[pos + 3]);
        if (len < 2 || pos + 2 + len > jpeg.size()) break;
        if (marker == 0xE1 && len > 2 + kXmpSig.size()) {
            const std::string_view seg(reinterpret_cast<const char*>(jpeg.data() + pos + 4), len - 2);
            if (seg.starts_with(kXmpSig)) {
                const std::string_view xml = seg.substr(kXmpSig.size());
                if (xml.find("hdr-gain-map") != std::string_view::npos || xml.find("hdrgm:") != std::string_view::npos) {
                    const bool has_max = parse_xmp_vec3(xml, "GainMapMax", params.gain_max);
                    parse_xmp_vec3(xml, "GainMapMin", params.gain_min);
                    parse_xmp_vec3(xml, "Gamma", params.gamma);
                    parse_xmp_vec3(xml, "OffsetSDR", params.offset_sdr);
                    parse_xmp_vec3(xml, "OffsetHDR", params.offset_hdr);
                    if (has_max) { params.found = true; return params; }
                }
            }
        }
        pos += 2 + len;
    }
    return params;
}

std::size_t find_secondary_jpeg(std::span<const std::uint8_t> bytes) {
    // Walk primary JPEG segments to SOS, then scan for EOI (FF D9) followed by secondary SOI (FF D8 FF).
    if (bytes.size() < 16 || bytes[0] != 0xFF || bytes[1] != 0xD8) return 0;
    std::size_t pos = 2;
    while (pos + 4 <= bytes.size() && bytes[pos] == 0xFF) {
        const std::uint8_t marker = bytes[pos + 1];
        if (marker == 0xDA) break;
        if (marker == 0xD9) return 0;
        const std::uint16_t len = static_cast<std::uint16_t>((bytes[pos + 2] << 8) | bytes[pos + 3]);
        if (len < 2 || pos + 2 + len > bytes.size()) return 0;
        pos += 2 + len;
    }
    for (std::size_t i = pos; i + 5 <= bytes.size(); ++i) {
        if (bytes[i] == 0xFF && bytes[i + 1] == 0xD9 &&
            bytes[i + 2] == 0xFF && bytes[i + 3] == 0xD8 && bytes[i + 4] == 0xFF) {
            return i + 2;
        }
    }
    return 0;
}

std::vector<float> decode_ultrahdr_or_sdr(std::span<const std::uint8_t> bytes,
                                          std::uint32_t& out_w, std::uint32_t& out_h,
                                          const std::string& label) {
    const std::size_t sec_off = find_secondary_jpeg(bytes);
    const std::size_t primary_len = sec_off ? sec_off : bytes.size();
    int bw = 0, bh = 0, bcomp = 0;
    std::unique_ptr<unsigned char, decltype(&stbi_image_free)> base(
        stbi_load_from_memory(bytes.data(), static_cast<int>(primary_len), &bw, &bh, &bcomp, 4),
        stbi_image_free);
    if (!base || bw <= 0 || bh <= 0 || bw > 16384 || bh > 8192) {
        throw std::runtime_error("invalid JPEG/PNG environment image " + label);
    }
    out_w = static_cast<std::uint32_t>(bw);
    out_h = static_cast<std::uint32_t>(bh);
    std::vector<float> rgba(static_cast<std::size_t>(out_w) * out_h * 4);

    if (sec_off > 0 && sec_off + 16 < bytes.size()) {
        const auto sec_span = bytes.subspan(sec_off);
        GainMapParams gm = parse_gain_map_xmp(sec_span);
        if (!gm.found) gm = parse_gain_map_xmp(bytes.subspan(0, primary_len));
        int gw = 0, gh = 0, gcomp = 0;
        std::unique_ptr<unsigned char, decltype(&stbi_image_free)> gain_img(
            gm.found ? stbi_load_from_memory(sec_span.data(), static_cast<int>(sec_span.size()), &gw, &gh, &gcomp, 4) : nullptr,
            stbi_image_free);
        if (gm.found && gain_img && gw > 0 && gh > 0 && gw <= 8192 && gh <= 4096) {
            const float inv_g[3] = {
                1.0f / std::max(gm.gamma[0], 1e-4f),
                1.0f / std::max(gm.gamma[1], 1e-4f),
                1.0f / std::max(gm.gamma[2], 1e-4f),
            };
            for (std::uint32_t y = 0; y < out_h; ++y) {
                const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(gh) / static_cast<float>(out_h) - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, gh - 1);
                const int y1 = std::min(y0 + 1, gh - 1);
                const float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
                for (std::uint32_t x = 0; x < out_w; ++x) {
                    const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(gw) / static_cast<float>(out_w) - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, gw - 1);
                    const int x1 = (x0 + 1) % gw;
                    const float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);
                    const unsigned char* bpx = base.get() + (static_cast<std::size_t>(y) * out_w + x) * 4;
                    const unsigned char* g00 = gain_img.get() + (static_cast<std::size_t>(y0) * gw + x0) * 4;
                    const unsigned char* g10 = gain_img.get() + (static_cast<std::size_t>(y0) * gw + x1) * 4;
                    const unsigned char* g01 = gain_img.get() + (static_cast<std::size_t>(y1) * gw + x0) * 4;
                    const unsigned char* g11 = gain_img.get() + (static_cast<std::size_t>(y1) * gw + x1) * 4;
                    float* dst = rgba.data() + (static_cast<std::size_t>(y) * out_w + x) * 4;
                    for (int c = 0; c < 3; ++c) {
                        const float s_lin = srgb_u8_to_linear(bpx[c]);
                        const float top = static_cast<float>(g00[c]) * (1.0f - fx) + static_cast<float>(g10[c]) * fx;
                        const float bot = static_cast<float>(g01[c]) * (1.0f - fx) + static_cast<float>(g11[c]) * fx;
                        const float g_norm = std::clamp((top * (1.0f - fy) + bot * fy) / 255.0f, 0.0f, 1.0f);
                        const float log_g = gm.gain_min[c] + std::pow(g_norm, inv_g[c]) * (gm.gain_max[c] - gm.gain_min[c]);
                        const float h_lin = (s_lin + gm.offset_sdr[c]) * std::exp2(log_g) - gm.offset_hdr[c];
                        dst[c] = (std::isfinite(h_lin) && h_lin > 0.0f) ? std::min(h_lin, 16384.0f) : 0.0f;
                    }
                    dst[3] = 1.0f;
                }
            }
            return rgba;
        }
    }

    // Fallback: standard SDR equirectangular JPEG/PNG -> linear float RGB.
    for (std::size_t i = 0; i < static_cast<std::size_t>(out_w) * out_h; ++i) {
        const unsigned char* src = base.get() + i * 4;
        rgba[i * 4 + 0] = srgb_u8_to_linear(src[0]);
        rgba[i * 4 + 1] = srgb_u8_to_linear(src[1]);
        rgba[i * 4 + 2] = srgb_u8_to_linear(src[2]);
        rgba[i * 4 + 3] = 1.0f;
    }
    return rgba;
}

} // namespace

void LoadedEnvironment::destroy(f::Engine* engine) {
    if (!engine) return;
    if (skybox) { engine->destroy(skybox); skybox = nullptr; }
    if (indirect_light) { engine->destroy(indirect_light); indirect_light = nullptr; }
    if (irradiance) { engine->destroy(irradiance); irradiance = nullptr; }
    if (reflections) { engine->destroy(reflections); reflections = nullptr; }
    if (skybox_cubemap) { engine->destroy(skybox_cubemap); skybox_cubemap = nullptr; }
    key.clear();
}

LoadedEnvironment load_environment(f::Engine& engine,
                                   const std::filesystem::path& spec,
                                   float intensity,
                                   bool software_adapter,
                                   PrefilterCachePtr* cache) {
    const std::string key = spec.string();
    if (key.empty()) {
        LoadedEnvironment env;
        float3 harmonics[9]{};
        harmonics[0] = {0.5f, 0.5f, 0.5f};
        env.indirect_light = f::IndirectLight::Builder()
            .irradiance(3, harmonics)
            .intensity(intensity)
            .build(engine);
        return env;
    }
    if (key.starts_with("procedural:")) {
        const std::string_view preset = std::string_view(key).substr(std::string_view("procedural:").size());
        // Fast path: use pre-baked Filament cmgen KTX1 + SH when shipped in share/frame3d/environments/.
        // Avoids 75ms GPU / 3000ms CPU runtime prefiltering with 1024-sample quality.
        std::string_view baked_name;
        if (preset == "neutral") baked_name = "neutral";
        else if (preset == "showroom" || preset == "softbox" || preset == "product") baked_name = "showroom";
        else if (preset == "gallery" || preset == "gallery-dark") baked_name = "gallery";
        if (!baked_name.empty()) {
            try {
                const auto candidate = data_directory() / "environments" / (std::string(baked_name) + ".ktx");
                std::error_code ec;
                if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                    LoadedEnvironment env = load_environment(engine, candidate, intensity, software_adapter, cache);
                    env.key = key;
                    env.is_procedural = true;
                    return env;
                }
            } catch (...) {
                // Fall back cleanly to runtime procedural synthesis if data dir is unavailable.
            }
        }
        const std::uint32_t w = software_adapter ? 256u : 512u;
        const std::uint32_t h = software_adapter ? 128u : 256u;
        auto pixels = synthesize_procedural_equirect(preset, w, h);
        LoadedEnvironment env = prefilter_equirect_float(engine, key, std::move(pixels), w, h, intensity, software_adapter, true, cache);
        env.is_procedural = true;
        return env;
    }

    const FileStamp spec_stamp = stamp_file(spec);
    const std::string ext = lowercase_ext(spec);
    if (ext == ".hdr") {
        const auto bytes = detail::read_file(spec);
        int w = 0, h = 0, comp = 0;
        std::unique_ptr<float, decltype(&stbi_image_free)> decoded(
            stbi_loadf_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4),
            stbi_image_free);
        if (!decoded || w <= 0 || h <= 0 || w > 16384 || h > 8192) {
            throw std::runtime_error("invalid Radiance HDR environment " + key);
        }
        std::vector<float> rgba(decoded.get(), decoded.get() + static_cast<std::size_t>(w) * h * 4);
        LoadedEnvironment env = prefilter_equirect_float(engine, key, std::move(rgba),
                                                         static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), intensity,
                                                         software_adapter, false, cache);
        env.file_stamps = {spec_stamp};
        return env;
    }
    if (ext == ".exr") {
        const auto bytes = detail::read_file(spec);
        float* raw_exr = nullptr;
        int w = 0, h = 0;
        const char* err = nullptr;
        const int rc = LoadEXRFromMemory(&raw_exr, &w, &h, bytes.data(), bytes.size(), &err);
        if (rc != TINYEXR_SUCCESS || !raw_exr || w <= 0 || h <= 0 || w > 16384 || h > 8192) {
            std::string msg = err ? err : "could not decode OpenEXR environment";
            if (err) FreeEXRErrorMessage(err);
            if (raw_exr) std::free(raw_exr);
            throw std::runtime_error("invalid OpenEXR environment " + key + ": " + msg);
        }
        std::vector<float> rgba(raw_exr, raw_exr + static_cast<std::size_t>(w) * h * 4);
        std::free(raw_exr);
        LoadedEnvironment env = prefilter_equirect_float(engine, key, std::move(rgba),
                                                         static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), intensity,
                                                         software_adapter, false, cache);
        env.file_stamps = {spec_stamp};
        return env;
    }
    if (ext == ".jpg" || ext == ".jpeg" || ext == ".png") {
        const auto bytes = detail::read_file(spec);
        std::uint32_t w = 0, h = 0;
        auto rgba = decode_ultrahdr_or_sdr(bytes, w, h, key);
        LoadedEnvironment env = prefilter_equirect_float(engine, key, std::move(rgba), w, h, intensity, software_adapter, false, cache);
        env.file_stamps = {spec_stamp};
        return env;
    }

    // Default: prefiltered KTX1 environment (+ optional .sh.txt sidecar). Transparently supports gzip-compressed KTX1.
    auto bytes = detail::read_file(spec, 64u * 1024 * 1024);
    if (bytes.size() >= 18 && bytes[0] == 0x1f && bytes[1] == 0x8b) {
        const std::size_t isize =
            static_cast<std::size_t>(bytes[bytes.size() - 4]) |
            (static_cast<std::size_t>(bytes[bytes.size() - 3]) << 8) |
            (static_cast<std::size_t>(bytes[bytes.size() - 2]) << 16) |
            (static_cast<std::size_t>(bytes[bytes.size() - 1]) << 24);
        if (isize == 0 || isize > 64u * 1024 * 1024) {
            throw std::runtime_error("invalid gzip KTX1 size in " + key);
        }
        std::vector<std::uint8_t> inflated(isize);
        std::unique_ptr<libdeflate_decompressor, decltype(&libdeflate_free_decompressor)> dec(
            libdeflate_alloc_decompressor(), libdeflate_free_decompressor);
        std::size_t actual = 0;
        if (!dec || libdeflate_gzip_decompress(dec.get(), bytes.data(), bytes.size(),
                                               inflated.data(), inflated.size(), &actual) != LIBDEFLATE_SUCCESS) {
            throw std::runtime_error("corrupt gzip KTX1 environment at " + key);
        }
        inflated.resize(actual);
        bytes = std::move(inflated);
    }
    constexpr std::array<std::uint8_t, 12> ktx_signature{
        0xab, 'K', 'T', 'X', ' ', '1', '1', 0xbb, 0x0d, 0x0a, 0x1a, 0x0a};
    if (bytes.size() < 64 || !std::equal(ktx_signature.begin(), ktx_signature.end(), bytes.begin())) {
        throw std::runtime_error("expected a prefiltered KTX1 environment at " + key);
    }
    auto* bundle = new image::Ktx1Bundle(bytes.data(), static_cast<std::uint32_t>(bytes.size()));
    if (!bundle->isCubemap() || bundle->getNumMipLevels() == 0) {
        delete bundle;
        throw std::runtime_error("invalid KTX1 environment " + key);
    }
    auto sh_path = spec;
    sh_path.replace_extension(".sh.txt");
    const FileStamp sh_stamp = stamp_file(sh_path);
    const bool has_sh = sh_stamp.exists;
    std::array<float3, 9> sh{};
    if (has_sh) sh = read_sh(sh_path);

    LoadedEnvironment env;
    env.key = key;
    env.file_stamps = {spec_stamp, sh_stamp};
    env.reflections = ktxreader::Ktx1Reader::createTexture(&engine, bundle, false);
    if (!env.reflections) {
        throw std::runtime_error("could not create environment texture from " + key);
    }
    f::IndirectLight::Builder ibl;
    ibl.reflections(env.reflections).intensity(intensity);
    if (has_sh) ibl.irradiance(3, sh.data());
    env.indirect_light = ibl.build(engine);
    env.skybox = f::Skybox::Builder().environment(env.reflections).intensity(intensity).build(engine);
    return env;
}

bool decode_exr_rgba8(std::span<const std::uint8_t> bytes, Image& out, bool linear_to_srgb) {
    if (bytes.size() < 8 || bytes[0] != 0x76 || bytes[1] != 0x2f || bytes[2] != 0x31 || bytes[3] != 0x01) {
        return false;
    }
    float* raw_exr = nullptr;
    int w = 0, h = 0;
    const char* err = nullptr;
    const int rc = LoadEXRFromMemory(&raw_exr, &w, &h, bytes.data(), bytes.size(), &err);
    if (err) FreeEXRErrorMessage(err);
    if (rc != TINYEXR_SUCCESS || !raw_exr || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        if (raw_exr) std::free(raw_exr);
        return false;
    }
    const std::size_t pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    out.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
    out.pixels.resize(pixels * 4);
    auto to_u8 = [&](float v, bool encode_srgb) -> std::uint8_t {
        if (!std::isfinite(v)) return 0;
        const float c = std::clamp(v, 0.0f, 1.0f);
        const float s = encode_srgb
            ? (c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f)
            : c;
        return static_cast<std::uint8_t>(std::lround(std::clamp(s, 0.0f, 1.0f) * 255.0f));
    };
    for (std::size_t i = 0; i < pixels; ++i) {
        out.pixels[i * 4 + 0] = to_u8(raw_exr[i * 4 + 0], linear_to_srgb);
        out.pixels[i * 4 + 1] = to_u8(raw_exr[i * 4 + 1], linear_to_srgb);
        out.pixels[i * 4 + 2] = to_u8(raw_exr[i * 4 + 2], linear_to_srgb);
        out.pixels[i * 4 + 3] = to_u8(raw_exr[i * 4 + 3], false);
    }
    std::free(raw_exr);
    return true;
}

} // namespace frame3d::detail

namespace frame3d {

std::vector<std::uint8_t> encode_depth_exr(Size size, std::span<const float> z) {
    if (!size.width || !size.height || size.width > 8192 || size.height > 8192) {
        throw std::invalid_argument("depth EXR dimensions must be between 1 and 8192");
    }
    if (z.size() != static_cast<std::size_t>(size.width) * size.height) {
        throw std::invalid_argument("depth buffer does not match image dimensions");
    }
    unsigned char* mem = nullptr;
    const char* err = nullptr;
    const int n = SaveEXRToMemory(
        z.data(), static_cast<int>(size.width), static_cast<int>(size.height),
        1, 0, &mem, &err);
    if (n <= 0 || !mem) {
        const std::string msg = err ? err : "could not encode depth EXR";
        if (err) FreeEXRErrorMessage(err);
        if (mem) std::free(mem);
        throw std::runtime_error(msg);
    }
    std::vector<std::uint8_t> out(mem, mem + n);
    std::free(mem);
    return out;
}

} // namespace frame3d
