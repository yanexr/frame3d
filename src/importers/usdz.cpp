#include "importer.hpp"
#include "../detail.hpp"

#include <tinyusdz.hh>
#include <tydra/render-data.hh>
#include <webp/decode.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" {
int stbi_info_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp);
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
void stbi_image_free(void* retval_from_stbi_load);
}

namespace frame3d::importers {
namespace {

namespace tusd = tinyusdz;
namespace tydra = tinyusdz::tydra;

constexpr std::size_t max_usdz_triangles = 10'000'000;
constexpr std::size_t max_usdz_texture_bytes = 64u * 1024 * 1024;

std::string sniff_mime(std::span<const std::uint8_t> bytes) {
    constexpr std::array<std::uint8_t, 8> png{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (bytes.size() >= 8 && std::equal(png.begin(), png.end(), bytes.begin())) return "image/png";
    if (bytes.size() >= 3 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff) return "image/jpeg";
    if (bytes.size() >= 12 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') return "image/webp";
    return {};
}

bool is_exr_magic(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 8 && bytes[0] == 0x76 && bytes[1] == 0x2f && bytes[2] == 0x31 && bytes[3] == 0x01;
}

bool decode_rgba(std::span<const std::uint8_t> bytes, Image& out, bool linear_to_srgb = false) {
    if (bytes.empty() || bytes.size() > max_usdz_texture_bytes) return false;
    if (is_exr_magic(bytes)) {
        return detail::decode_exr_rgba8(bytes, out, linear_to_srgb);
    }
    if (sniff_mime(bytes) == "image/webp") {
        int w = 0, h = 0;
        if (!WebPGetInfo(bytes.data(), bytes.size(), &w, &h) || w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
        std::uint8_t* raw = WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
        if (!raw) return false;
        out.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
        out.pixels.assign(raw, raw + static_cast<std::size_t>(w) * h * 4);
        WebPFree(raw);
        return true;
    }
    int w = 0, h = 0, c = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c) ||
        w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    std::unique_ptr<unsigned char, decltype(&stbi_image_free)> raw(
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4), stbi_image_free);
    if (!raw) return false;
    out.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
    out.pixels.assign(raw.get(), raw.get() + static_cast<std::size_t>(w) * h * 4);
    return true;
}

std::uint8_t sample_ch(const Image& img, std::uint32_t x, std::uint32_t y,
                       std::uint32_t dw, std::uint32_t dh, int ch) {
    const std::uint32_t sx = std::min(img.size.width - 1,
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * img.size.width) / dw));
    const std::uint32_t sy = std::min(img.size.height - 1,
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(y) * img.size.height) / dh));
    return img.pixels[(static_cast<std::size_t>(sy) * img.size.width + sx) * 4 + ch];
}

std::string normalize_usdz_path(std::string_view raw) {
    std::string out(raw);
    std::replace(out.begin(), out.end(), '\\', '/');
    while (out.starts_with("./")) out.erase(0, 2);
    while (!out.empty() && out.front() == '/') out.erase(out.begin());
    return out;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

struct UsdLoaderCtx {
    const std::optional<std::filesystem::path>* base_dir = nullptr;
    bool is_usdz = false;
    std::span<const std::uint8_t> archive_bytes;
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> usdz_entries;
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> usdz_entries_lower;
    std::size_t total_bytes = 0;
};

// Keep raw compressed PNG/JPEG/WebP (and raw EXR, decoded later with material color-space awareness)
// in imageData (decoded = false) to avoid unnecessary decode/re-encode cycles.
bool raw_texture_loader(
    const tusd::value::AssetPath& asset_path,
    const tusd::AssetInfo& /*asset_info*/,
    const tusd::AssetResolutionResolver& /*resolver*/,
    tydra::TextureImage* image_out,
    std::vector<std::uint8_t>* image_data,
    void* userdata,
    std::string* /*warn*/,
    std::string* /*err*/) {
    if (!image_out || !image_data) return false;
    auto* ctx = static_cast<UsdLoaderCtx*>(userdata);
    const std::string raw_path = asset_path.GetAssetPath();
    if (raw_path.empty()) return false;

    std::vector<std::uint8_t> bytes;
    if (ctx && ctx->is_usdz) {
        const std::string norm = normalize_usdz_path(raw_path);
        std::optional<std::pair<std::size_t, std::size_t>> found;
        if (auto it = ctx->usdz_entries.find(norm); it != ctx->usdz_entries.end()) {
            found = it->second;
        } else if (auto lit = ctx->usdz_entries_lower.find(to_lower_ascii(norm)); lit != ctx->usdz_entries_lower.end()) {
            found = lit->second;
        }
        if (!found) return false;
        const auto [begin, end] = *found;
        if (begin >= end || end > ctx->archive_bytes.size()) return false;
        const std::size_t sz = end - begin;
        if (sz > max_usdz_texture_bytes || sz > detail::max_asset_resource_bytes - ctx->total_bytes) {
            return false;
        }
        bytes.assign(ctx->archive_bytes.data() + begin, ctx->archive_bytes.data() + end);
        ctx->total_bytes += bytes.size();
        image_out->asset_identifier = norm;
    } else if (ctx && ctx->base_dir && ctx->base_dir->has_value()) {
        try {
            bytes = detail::read_contained_file(**ctx->base_dir, raw_path, ctx->total_bytes, false, true);
            image_out->asset_identifier = raw_path;
        } catch (...) {
            return false;
        }
    } else {
        return false;
    }

    if (bytes.empty()) return false;
    if (sniff_mime(bytes).empty() && !is_exr_magic(bytes)) {
        Image decoded;
        if (!decode_rgba(bytes, decoded, false)) return false;
        bytes = encode(decoded, ImageFormat::png);
    }
    image_out->decoded = false;
    *image_data = std::move(bytes);
    return true;
}

std::array<float, 3> xform_point(const tusd::value::matrix4d& m, const tusd::value::float3& p, bool z_up, double meters_per_unit) {
    // USD uses row-vector convention: p' = [px, py, pz, 1] * M; convert authored USD units to glTF meters once.
    const double x = (p[0] * m.m[0][0] + p[1] * m.m[1][0] + p[2] * m.m[2][0] + m.m[3][0]) * meters_per_unit;
    const double y = (p[0] * m.m[0][1] + p[1] * m.m[1][1] + p[2] * m.m[2][1] + m.m[3][1]) * meters_per_unit;
    const double z = (p[0] * m.m[0][2] + p[1] * m.m[1][2] + p[2] * m.m[2][2] + m.m[3][2]) * meters_per_unit;
    if (z_up) return {static_cast<float>(x), static_cast<float>(z), static_cast<float>(-y)};
    return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
}

std::array<float, 3> xform_normal(const tusd::value::matrix4d& m, const tusd::value::float3& n, bool z_up) {
    // Transform by cofactor (adjugate transpose) of upper-left 3x3 for non-uniform scale correctness.
    const double a00 = m.m[0][0], a01 = m.m[0][1], a02 = m.m[0][2];
    const double a10 = m.m[1][0], a11 = m.m[1][1], a12 = m.m[1][2];
    const double a20 = m.m[2][0], a21 = m.m[2][1], a22 = m.m[2][2];
    const double c00 =  (a11 * a22 - a12 * a21), c01 = -(a10 * a22 - a12 * a20), c02 =  (a10 * a21 - a11 * a20);
    const double c10 = -(a01 * a22 - a02 * a21), c11 =  (a00 * a22 - a02 * a20), c12 = -(a00 * a21 - a01 * a20);
    const double c20 =  (a01 * a12 - a02 * a11), c21 = -(a00 * a12 - a02 * a10), c22 =  (a00 * a11 - a01 * a10);
    double nx = n[0] * c00 + n[1] * c10 + n[2] * c20;
    double ny = n[0] * c01 + n[1] * c11 + n[2] * c21;
    double nz = n[0] * c02 + n[1] * c12 + n[2] * c22;
    if (z_up) {
        const double ty = nz;
        const double tz = -ny;
        ny = ty;
        nz = tz;
    }
    const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (std::isfinite(len) && len > 1e-12) {
        return {static_cast<float>(nx / len), static_cast<float>(ny / len), static_cast<float>(nz / len)};
    }
    return {0.0f, 1.0f, 0.0f};
}

double matrix_det3(const tusd::value::matrix4d& m) {
    return m.m[0][0] * (m.m[1][1] * m.m[2][2] - m.m[1][2] * m.m[2][1]) -
           m.m[0][1] * (m.m[1][0] * m.m[2][2] - m.m[1][2] * m.m[2][0]) +
           m.m[0][2] * (m.m[1][0] * m.m[2][1] - m.m[1][1] * m.m[2][0]);
}

std::array<float, 3> compute_face_normal(const std::array<float, 3>& a,
                                         const std::array<float, 3>& b,
                                         const std::array<float, 3>& c) {
    const float abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
    const float acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
    const float nx = aby * acz - abz * acy;
    const float ny = abz * acx - abx * acz;
    const float nz = abx * acy - aby * acx;
    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (std::isfinite(len) && len > 1e-12f) return {nx / len, ny / len, nz / len};
    return {0.0f, 1.0f, 0.0f};
}

} // namespace

std::vector<std::uint8_t> import_usdz_to_glb(
    std::span<const std::uint8_t> bytes,
    const std::optional<std::filesystem::path>& base_dir,
    std::string_view label) {
    if (bytes.empty()) throw std::runtime_error("empty USD/USDZ file " + std::string(label));

    const bool is_zip = bytes.size() >= 4 && bytes[0] == 'P' && bytes[1] == 'K' &&
                        ((bytes[2] == 3 && bytes[3] == 4) || (bytes[2] == 5 && bytes[3] == 6));

    tusd::USDLoadOptions load_opts;
    load_opts.max_memory_limit_in_mb = 512;
    load_opts.max_allowed_asset_size_in_mb = 128;

    tusd::Stage stage;
    std::string warn, err;
    const bool loaded = is_zip
        ? tusd::LoadUSDZFromMemory(bytes.data(), bytes.size(), std::string(label), &stage, &warn, &err, load_opts)
        : tusd::LoadUSDFromMemory(bytes.data(), bytes.size(), std::string(label), &stage, &warn, &err, load_opts);
    if (!loaded) {
        throw std::runtime_error("invalid USD/USDZ file " + std::string(label) + (err.empty() ? "" : (": " + err)));
    }

    tydra::RenderSceneConverterEnv env(stage);
    env.usd_filename = std::string(label);
    env.mesh_config.triangulate = true;
    env.mesh_config.build_vertex_indices = true;
    env.mesh_config.compute_normals = true;
    env.mesh_config.compute_tangents_and_binormals = false;
    env.scene_config.load_texture_assets = true;

    UsdLoaderCtx loader_ctx;
    loader_ctx.base_dir = &base_dir;
    loader_ctx.is_usdz = is_zip;
    loader_ctx.archive_bytes = bytes;
    if (is_zip) {
        tusd::USDZAsset usdz_asset;
        std::string awarn, aerr;
        if (tusd::ReadUSDZAssetInfoFromMemory(bytes.data(), bytes.size(), true, &usdz_asset, &awarn, &aerr)) {
            for (const auto& [entry_name, range] : usdz_asset.asset_map) {
                const std::string norm = normalize_usdz_path(entry_name);
                loader_ctx.usdz_entries.emplace(norm, range);
                loader_ctx.usdz_entries_lower.emplace(to_lower_ascii(norm), range);
            }
        }
    }
    env.material_config.texture_image_loader_function = raw_texture_loader;
    env.material_config.texture_image_loader_function_userdata = &loader_ctx;
    env.material_config.preserve_texel_bitdepth = true;
    env.material_config.linearize_color_space = false;
    env.material_config.allow_missing_asset = true;
    env.material_config.allow_texture_load_failure = true;

    tydra::RenderScene rscene;
    tydra::RenderSceneConverter converter;
    if (!converter.ConvertToRenderScene(env, &rscene)) {
        const auto& cerr = converter.GetError();
        throw std::runtime_error("could not convert USD scene " + std::string(label) + (cerr.empty() ? "" : (": " + cerr)));
    }

    const bool z_up = (rscene.meta.upAxis == "Z" || rscene.meta.upAxis == "z");
    double meters_per_unit = stage.metas().metersPerUnit.authored()
        ? stage.metas().metersPerUnit.get_value()
        : 0.01; // OpenUSD default linear unit is centimeters (0.01 m/unit)
    if (!std::isfinite(meters_per_unit) || meters_per_unit <= 0.0) {
        meters_per_unit = 0.01;
    }

    RawScene out;
    const auto stem = std::filesystem::path(label).stem().string();
    out.name = stem.empty() ? "usd" : stem;

    // Default neutral material at index 0.
    RawMaterial default_mat;
    default_mat.name = "usd_default";
    default_mat.base_color = {0.76f, 0.78f, 0.80f, 1.0f};
    default_mat.metallic = 0.0f;
    default_mat.roughness = 0.50f;
    default_mat.double_sided = true;
    out.materials.push_back(default_mat);

    // Map (Tydra TextureImage index, is_srgb) -> RawScene image index.
    std::unordered_map<std::int64_t, std::size_t> img_map;
    auto resolve_tex_image = [&](int32_t tex_id, bool is_srgb) -> std::optional<std::size_t> {
        if (tex_id < 0 || static_cast<std::size_t>(tex_id) >= rscene.textures.size()) return std::nullopt;
        const auto& uvtex = rscene.textures[static_cast<std::size_t>(tex_id)];
        const std::int64_t img_id = uvtex.texture_image_id;
        if (img_id < 0 || static_cast<std::size_t>(img_id) >= rscene.images.size()) return std::nullopt;
        const std::int64_t cache_key = (img_id << 1) | (is_srgb ? 1 : 0);
        if (auto it = img_map.find(cache_key); it != img_map.end()) return it->second;
        const auto& timg = rscene.images[static_cast<std::size_t>(img_id)];
        if (timg.buffer_id < 0 || static_cast<std::size_t>(timg.buffer_id) >= rscene.buffers.size()) return std::nullopt;
        const auto& buf = rscene.buffers[static_cast<std::size_t>(timg.buffer_id)].data;
        if (buf.empty()) return std::nullopt;
        if (is_exr_magic(buf)) {
            Image decoded;
            if (!decode_rgba(buf, decoded, is_srgb)) return std::nullopt;
            const std::size_t out_idx = out.images.size();
            out.images.push_back({"image/png", encode(decoded, ImageFormat::png)});
            img_map.emplace(cache_key, out_idx);
            return out_idx;
        }
        const std::string mime = sniff_mime(buf);
        if (mime.empty()) return std::nullopt;
        const std::size_t out_idx = out.images.size();
        out.images.push_back({mime, buf});
        img_map.emplace(cache_key, out_idx);
        return out_idx;
    };

    auto tex_channel = [&](int32_t tex_id, int fallback_ch) -> int {
        if (tex_id < 0 || static_cast<std::size_t>(tex_id) >= rscene.textures.size()) return fallback_ch;
        switch (rscene.textures[static_cast<std::size_t>(tex_id)].connectedOutputChannel) {
            case tydra::UVTexture::Channel::R: return 0;
            case tydra::UVTexture::Channel::G: return 1;
            case tydra::UVTexture::Channel::B: return 2;
            case tydra::UVTexture::Channel::A: return 3;
            default: return fallback_ch;
        }
    };

    std::vector<std::size_t> mat_map(rscene.materials.size(), 0);
    for (std::size_t mi = 0; mi < rscene.materials.size(); ++mi) {
        const auto& rmat = rscene.materials[mi];
        const auto& s = rmat.surfaceShader;
        RawMaterial m;
        m.name = rmat.name.empty() ? ("usd_mat_" + std::to_string(mi)) : rmat.name;
        m.double_sided = true;

        if (s.diffuseColor.is_texture()) {
            m.base_color_texture = resolve_tex_image(s.diffuseColor.texture_id, true);
            m.base_color = {1.0f, 1.0f, 1.0f, 1.0f};
        } else {
            m.base_color = {
                std::clamp(s.diffuseColor.value[0], 0.0f, 1.0f),
                std::clamp(s.diffuseColor.value[1], 0.0f, 1.0f),
                std::clamp(s.diffuseColor.value[2], 0.0f, 1.0f),
                1.0f,
            };
        }

        m.metallic = std::clamp(s.metallic.value, 0.0f, 1.0f);
        m.roughness = std::clamp(s.roughness.value, 0.04f, 1.0f);

        const auto metal_tex = s.metallic.is_texture() ? resolve_tex_image(s.metallic.texture_id, false) : std::nullopt;
        const auto rough_tex = s.roughness.is_texture() ? resolve_tex_image(s.roughness.texture_id, false) : std::nullopt;
        const auto ao_tex = s.occlusion.is_texture() ? resolve_tex_image(s.occlusion.texture_id, false) : std::nullopt;
        if (metal_tex || rough_tex || ao_tex) {
            Image m_img, r_img, a_img;
            const bool has_m = metal_tex && decode_rgba(out.images[*metal_tex].bytes, m_img);
            const bool has_r = rough_tex && decode_rgba(out.images[*rough_tex].bytes, r_img);
            const bool has_a = ao_tex && decode_rgba(out.images[*ao_tex].bytes, a_img);
            if (has_m || has_r || has_a) {
                std::uint32_t w = 1, h = 1;
                if (has_m) { w = std::max(w, m_img.size.width); h = std::max(h, m_img.size.height); }
                if (has_r) { w = std::max(w, r_img.size.width); h = std::max(h, r_img.size.height); }
                if (has_a) { w = std::max(w, a_img.size.width); h = std::max(h, a_img.size.height); }
                w = std::min(w, 4096u); h = std::min(h, 4096u);
                const int m_ch = tex_channel(s.metallic.texture_id, 0);
                const int r_ch = tex_channel(s.roughness.texture_id, 0);
                const int a_ch = tex_channel(s.occlusion.texture_id, 0);
                const std::uint8_t dm = static_cast<std::uint8_t>(std::lround(m.metallic * 255.0f));
                const std::uint8_t dr = static_cast<std::uint8_t>(std::lround(m.roughness * 255.0f));
                Image orm{{w, h}, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 255)};
                for (std::uint32_t y = 0; y < h; ++y) {
                    for (std::uint32_t x = 0; x < w; ++x) {
                        const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
                        orm.pixels[idx + 0] = has_a ? sample_ch(a_img, x, y, w, h, a_ch) : 255;
                        orm.pixels[idx + 1] = has_r ? sample_ch(r_img, x, y, w, h, r_ch) : dr;
                        orm.pixels[idx + 2] = has_m ? sample_ch(m_img, x, y, w, h, m_ch) : dm;
                        orm.pixels[idx + 3] = 255;
                    }
                }
                const std::size_t orm_idx = out.images.size();
                out.images.push_back({"image/png", encode(orm, ImageFormat::png)});
                if (has_m || has_r) {
                    m.metallic_roughness_texture = orm_idx;
                    if (has_m) m.metallic = 1.0f;
                    if (has_r) m.roughness = 1.0f;
                }
                if (has_a) m.occlusion_texture = orm_idx;
            }
        }

        if (s.normal.is_texture()) {
            m.normal_texture = resolve_tex_image(s.normal.texture_id, false);
        }
        if (s.emissiveColor.is_texture()) {
            m.emissive_texture = resolve_tex_image(s.emissiveColor.texture_id, true);
            m.emissive = {1.0f, 1.0f, 1.0f};
        } else {
            m.emissive = {
                std::max(0.0f, s.emissiveColor.value[0]),
                std::max(0.0f, s.emissiveColor.value[1]),
                std::max(0.0f, s.emissiveColor.value[2]),
            };
        }

        if (s.opacity.is_texture()) {
            if (const auto op_tex = resolve_tex_image(s.opacity.texture_id, false)) {
                Image op_img;
                if (decode_rgba(out.images[*op_tex].bytes, op_img)) {
                    Image base_img;
                    const bool has_b = m.base_color_texture && decode_rgba(out.images[*m.base_color_texture].bytes, base_img);
                    const std::uint32_t w = std::min(has_b ? std::max(base_img.size.width, op_img.size.width) : op_img.size.width, 4096u);
                    const std::uint32_t h = std::min(has_b ? std::max(base_img.size.height, op_img.size.height) : op_img.size.height, 4096u);
                    const int op_ch = tex_channel(s.opacity.texture_id, 0);
                    Image merged{{w, h}, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 255)};
                    for (std::uint32_t y = 0; y < h; ++y) {
                        for (std::uint32_t x = 0; x < w; ++x) {
                            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
                            merged.pixels[idx + 0] = has_b ? sample_ch(base_img, x, y, w, h, 0) : static_cast<std::uint8_t>(std::lround(m.base_color[0] * 255.0f));
                            merged.pixels[idx + 1] = has_b ? sample_ch(base_img, x, y, w, h, 1) : static_cast<std::uint8_t>(std::lround(m.base_color[1] * 255.0f));
                            merged.pixels[idx + 2] = has_b ? sample_ch(base_img, x, y, w, h, 2) : static_cast<std::uint8_t>(std::lround(m.base_color[2] * 255.0f));
                            merged.pixels[idx + 3] = sample_ch(op_img, x, y, w, h, op_ch);
                        }
                    }
                    m.base_color_texture = out.images.size();
                    out.images.push_back({"image/png", encode(merged, ImageFormat::png)});
                    if (!has_b) m.base_color = {1.0f, 1.0f, 1.0f, 1.0f};
                    if (s.opacityThreshold.value > 0.0f) {
                        m.alpha_mode = "MASK";
                        m.alpha_cutoff = std::clamp(s.opacityThreshold.value, 0.0f, 1.0f);
                    } else {
                        m.alpha_mode = "BLEND";
                    }
                }
            }
        } else if (s.opacity.value < 0.999f) {
            m.base_color[3] = std::clamp(s.opacity.value, 0.0f, 1.0f);
            m.alpha_mode = "BLEND";
        }

        mat_map[mi] = out.materials.size();
        out.materials.push_back(std::move(m));
    }

    std::size_t total_tris = 0;

    auto emit_mesh_node = [&](const tydra::Node& node) {
        if (node.id < 0 || static_cast<std::size_t>(node.id) >= rscene.meshes.size()) return;
        const auto& rmesh = rscene.meshes[static_cast<std::size_t>(node.id)];
        const auto& indices = rmesh.faceVertexIndices();
        const auto& counts = rmesh.faceVertexCounts();
        if (rmesh.points.empty() || indices.empty()) return;

        // Build triangle list (triangulate any remaining polygons just in case).
        std::vector<std::array<std::uint32_t, 3>> tris;
        std::vector<std::size_t> tri_face_id;
        std::size_t cursor = 0;
        const bool flip_winding = (!rmesh.is_rightHanded) ^ (matrix_det3(node.global_matrix) < 0.0);
        if (!counts.empty()) {
            for (std::size_t fi = 0; fi < counts.size(); ++fi) {
                const std::uint32_t fc = counts[fi];
                if (cursor + fc > indices.size()) break;
                for (std::uint32_t k = 1; k + 1 < fc; ++k) {
                    if (++total_tris > max_usdz_triangles) {
                        throw std::runtime_error("USD mesh triangle count exceeds maximum supported limit");
                    }
                    const std::uint32_t i0 = indices[cursor];
                    const std::uint32_t i1 = indices[cursor + k];
                    const std::uint32_t i2 = indices[cursor + k + 1];
                    if (flip_winding) tris.push_back({i0, i2, i1});
                    else tris.push_back({i0, i1, i2});
                    tri_face_id.push_back(fi);
                }
                cursor += fc;
            }
        } else {
            for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
                if (++total_tris > max_usdz_triangles) {
                    throw std::runtime_error("USD mesh triangle count exceeds maximum supported limit");
                }
                if (flip_winding) tris.push_back({indices[i], indices[i + 2], indices[i + 1]});
                else tris.push_back({indices[i], indices[i + 1], indices[i + 2]});
                tri_face_id.push_back(i / 3);
            }
        }
        if (tris.empty()) return;

        // Assign per-face material (supports GeomSubset material bindings).
        std::size_t base_mat = 0;
        if (rmesh.material_id >= 0 && static_cast<std::size_t>(rmesh.material_id) < mat_map.size()) {
            base_mat = mat_map[static_cast<std::size_t>(rmesh.material_id)];
        } else if (rmesh.displayColor[0] != 0.18f || rmesh.displayColor[1] != 0.18f || rmesh.displayColor[2] != 0.18f) {
            RawMaterial dm = default_mat;
            dm.name = (rmesh.prim_name.empty() ? "mesh" : rmesh.prim_name) + "_display";
            dm.base_color = {
                std::clamp(rmesh.displayColor[0], 0.0f, 1.0f),
                std::clamp(rmesh.displayColor[1], 0.0f, 1.0f),
                std::clamp(rmesh.displayColor[2], 0.0f, 1.0f),
                std::clamp(rmesh.displayOpacity, 0.0f, 1.0f),
            };
            if (dm.base_color[3] < 0.999f) dm.alpha_mode = "BLEND";
            base_mat = out.materials.size();
            out.materials.push_back(std::move(dm));
        }

        std::unordered_map<std::size_t, std::size_t> face_mat_override;
        for (const auto& [_, subset] : rmesh.material_subsetMap) {
            if (subset.material_id < 0 || static_cast<std::size_t>(subset.material_id) >= mat_map.size()) continue;
            const std::size_t mid = mat_map[static_cast<std::size_t>(subset.material_id)];
            for (const int fi : subset.indices()) {
                if (fi >= 0) face_mat_override[static_cast<std::size_t>(fi)] = mid;
            }
        }

        const bool has_norm = (rmesh.normals.format == tydra::VertexAttributeFormat::Vec3 &&
                               rmesh.normals.data.size() >= rmesh.points.size() * 12);
        const tydra::VertexAttribute* uv_attr = nullptr;
        if (auto it = rmesh.texcoords.find(0); it != rmesh.texcoords.end() &&
            it->second.format == tydra::VertexAttributeFormat::Vec2 &&
            it->second.data.size() >= rmesh.points.size() * 8) {
            uv_attr = &it->second;
        }
        const bool has_vcol = (rmesh.vertex_colors.format == tydra::VertexAttributeFormat::Vec3 &&
                               rmesh.vertex_colors.data.size() >= rmesh.points.size() * 12);

        const auto* norm_ptr = has_norm ? reinterpret_cast<const float*>(rmesh.normals.data.data()) : nullptr;
        const auto* uv_ptr = uv_attr ? reinterpret_cast<const float*>(uv_attr->data.data()) : nullptr;
        const auto* vcol_ptr = has_vcol ? reinterpret_cast<const float*>(rmesh.vertex_colors.data.data()) : nullptr;

        std::map<std::size_t, RawPrimitive> by_mat;
        for (std::size_t ti = 0; ti < tris.size(); ++ti) {
            const auto [i0, i1, i2] = tris[ti];
            if (i0 >= rmesh.points.size() || i1 >= rmesh.points.size() || i2 >= rmesh.points.size()) continue;
            std::size_t mid = base_mat;
            if (auto it = face_mat_override.find(tri_face_id[ti]); it != face_mat_override.end()) mid = it->second;
            auto& prim = by_mat[mid];
            prim.material = mid;

            const auto p0 = xform_point(node.global_matrix, rmesh.points[i0], z_up, meters_per_unit);
            const auto p1 = xform_point(node.global_matrix, rmesh.points[i1], z_up, meters_per_unit);
            const auto p2 = xform_point(node.global_matrix, rmesh.points[i2], z_up, meters_per_unit);
            const auto fn = compute_face_normal(p0, p1, p2);
            const std::uint32_t corner_ids[3] = {i0, i1, i2};
            const std::array<float, 3> corner_pos[3] = {p0, p1, p2};
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t vi = corner_ids[k];
                prim.positions.push_back(corner_pos[k]);
                if (norm_ptr) {
                    const tusd::value::float3 rn{norm_ptr[vi * 3 + 0], norm_ptr[vi * 3 + 1], norm_ptr[vi * 3 + 2]};
                    prim.normals.push_back(xform_normal(node.global_matrix, rn, z_up));
                } else {
                    prim.normals.push_back(fn);
                }
                if (uv_ptr) {
                    const float u = std::isfinite(uv_ptr[vi * 2 + 0]) ? uv_ptr[vi * 2 + 0] : 0.0f;
                    const float v = std::isfinite(uv_ptr[vi * 2 + 1]) ? (1.0f - uv_ptr[vi * 2 + 1]) : 0.0f;
                    prim.uvs.push_back({u, v});
                }
                if (vcol_ptr) {
                    auto to_u8 = [](float f) -> std::uint8_t {
                        return static_cast<std::uint8_t>(std::lround(std::clamp(std::isfinite(f) ? f : 1.0f, 0.0f, 1.0f) * 255.0f));
                    };
                    prim.colors.push_back({
                        to_u8(vcol_ptr[vi * 3 + 0]),
                        to_u8(vcol_ptr[vi * 3 + 1]),
                        to_u8(vcol_ptr[vi * 3 + 2]),
                        255,
                    });
                }
            }
        }

        RawMesh mesh;
        mesh.name = !rmesh.prim_name.empty() ? rmesh.prim_name : (!node.prim_name.empty() ? node.prim_name : "usd_mesh");
        for (auto& [_, prim] : by_mat) {
            if (!prim.positions.empty()) mesh.primitives.push_back(std::move(prim));
        }
        if (!mesh.primitives.empty()) {
            const std::size_t mesh_idx = out.meshes.size();
            out.meshes.push_back(std::move(mesh));
            const std::size_t node_idx = out.nodes.size();
            out.nodes.push_back({
                out.meshes[mesh_idx].name, mesh_idx, std::nullopt, {},
                {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f},
            });
            out.roots.push_back(node_idx);
        }
    };

    auto walk = [&](auto&& self, const tydra::Node& node, int depth) -> void {
        if (depth > 256) return;
        if (node.nodeType == tydra::NodeType::Mesh) emit_mesh_node(node);
        for (const auto& child : node.children) self(self, child, depth + 1);
    };
    for (const auto& root : rscene.nodes) walk(walk, root, 0);

    if (out.meshes.empty()) {
        throw std::runtime_error("USD/USDZ file contains no renderable meshes: " + std::string(label));
    }
    return build_glb(out);
}

} // namespace frame3d::importers
