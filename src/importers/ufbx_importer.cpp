#include "importer.hpp"
#include "../detail.hpp"

#include <ufbx.h>
#include <webp/decode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>

extern "C" {
int stbi_info_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp);
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
void stbi_image_free(void* retval_from_stbi_load);
}

namespace frame3d::importers {
namespace {

constexpr std::size_t max_ufbx_memory = 256u * 1024 * 1024;
constexpr std::uint32_t max_node_depth = 512;
constexpr std::size_t max_total_triangles = 10'000'000;
constexpr std::size_t max_external_files = 2048;
constexpr std::size_t max_morph_targets = 64;

struct OpenFileContext {
    const std::optional<std::filesystem::path>* base_dir = nullptr;
    std::size_t* total_bytes = nullptr;
    std::size_t* file_count = nullptr;
    bool allow_obj_mtl = false;
    std::vector<std::filesystem::path> mtl_dirs;
    std::string error;
};

std::string normalize_rel_slashes(std::string_view raw) {
    std::string out(raw);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

bool is_safe_relative_local_path(std::string_view raw) {
    if (raw.empty() || raw.front() == '/' || raw.front() == '\\' ||
        raw.find(':') != std::string_view::npos || raw.find('\0') != std::string_view::npos) {
        return false;
    }
    const std::string normalized = normalize_rel_slashes(raw);
    const std::filesystem::path p(normalized);
    if (p.has_root_path() || p.is_absolute()) return false;
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> read_contained_if_present(
    const std::filesystem::path& base_dir, std::string_view rel, std::size_t& total_bytes) {
    if (!is_safe_relative_local_path(rel)) {
        // Delegate to read_contained_file to throw the canonical security error.
        (void)detail::read_contained_file(base_dir, rel, total_bytes, false, true);
    }
    const std::string normalized = normalize_rel_slashes(rel);
    std::error_code ec;
    const auto full = base_dir / std::filesystem::path(normalized);
    const auto status = std::filesystem::symlink_status(full, ec);
    if (ec || status.type() == std::filesystem::file_type::not_found) {
        return std::nullopt;
    }
    return detail::read_contained_file(base_dir, normalized, total_bytes, false, true);
}

bool open_file_callback(void* user, ufbx_stream* stream, const char* path, size_t path_len,
                        const ufbx_open_file_info* info) {
    auto* ctx = static_cast<OpenFileContext*>(user);
    if (!ctx || !info || !ctx->allow_obj_mtl || info->type != UFBX_OPEN_FILE_OBJ_MTL ||
        !ctx->base_dir || !ctx->base_dir->has_value()) {
        if (ctx && ctx->error.empty()) {
            ctx->error = "blocked external file access during import";
        }
        return false;
    }
    if (*ctx->file_count >= max_external_files) {
        if (ctx->error.empty()) ctx->error = "asset references too many external files";
        return false;
    }
    const std::string_view rel = (info->original_filename.data && info->original_filename.size > 0)
        ? std::string_view(static_cast<const char*>(info->original_filename.data), info->original_filename.size)
        : std::string_view(path ? path : "", path ? path_len : 0);
    try {
        auto maybe_bytes = read_contained_if_present(**ctx->base_dir, rel, *ctx->total_bytes);
        if (!maybe_bytes) return false;
        ++(*ctx->file_count);
        const auto mtl_parent = std::filesystem::path(normalize_rel_slashes(rel)).parent_path();
        if (!mtl_parent.empty()) ctx->mtl_dirs.push_back(mtl_parent);
        ufbx_open_memory_opts mem_opts{};
        return ufbx_open_memory_ctx(stream, info->context, maybe_bytes->data(), maybe_bytes->size(), &mem_opts, nullptr);
    } catch (const std::exception& error) {
        if (ctx->error.empty()) ctx->error = error.what();
        return false;
    }
}

std::string to_string(ufbx_string s) {
    return (s.data && s.length > 0) ? std::string(s.data, s.length) : std::string();
}

std::string sniff_image_mime(std::span<const std::uint8_t> bytes) {
    constexpr std::array<std::uint8_t, 8> png_magic{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (bytes.size() >= 8 && std::equal(png_magic.begin(), png_magic.end(), bytes.begin())) {
        return "image/png";
    }
    if (bytes.size() >= 3 && bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff) {
        return "image/jpeg";
    }
    if (bytes.size() >= 12 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
        return "image/webp";
    }
    return {};
}

bool decode_image_rgba(std::span<const std::uint8_t> bytes, Image& out_img, bool linear_to_srgb = false) {
    if (bytes.empty() || bytes.size() > 64u * 1024 * 1024) return false;
    if (bytes.size() >= 8 && bytes[0] == 0x76 && bytes[1] == 0x2f && bytes[2] == 0x31 && bytes[3] == 0x01) {
        return detail::decode_exr_rgba8(bytes, out_img, linear_to_srgb);
    }
    if (sniff_image_mime(bytes) == "image/webp") {
        int w = 0, h = 0;
        if (!WebPGetInfo(bytes.data(), bytes.size(), &w, &h) || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
            return false;
        }
        std::uint8_t* decoded = WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
        if (!decoded) return false;
        out_img.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
        out_img.pixels.assign(decoded, decoded + static_cast<std::size_t>(w) * h * 4);
        WebPFree(decoded);
        return true;
    }
    int w = 0, h = 0, c = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c) ||
        w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        return false;
    }
    std::unique_ptr<unsigned char, decltype(&stbi_image_free)> decoded(
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4), stbi_image_free);
    if (!decoded) return false;
    out_img.size = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
    out_img.pixels.assign(decoded.get(), decoded.get() + static_cast<std::size_t>(w) * h * 4);
    return true;
}

std::uint8_t sample_channel_nearest(const Image& img, std::uint32_t x, std::uint32_t y,
                                    std::uint32_t dst_w, std::uint32_t dst_h, int ch) {
    const std::uint32_t sx = std::min(img.size.width - 1,
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * img.size.width) / dst_w));
    const std::uint32_t sy = std::min(img.size.height - 1,
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(y) * img.size.height) / dst_h));
    return img.pixels[(static_cast<std::size_t>(sy) * img.size.width + sx) * 4 + ch];
}

bool is_finite_vec3(const std::array<float, 3>& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

bool is_finite_quat(const std::array<float, 4>& q) {
    return std::isfinite(q[0]) && std::isfinite(q[1]) && std::isfinite(q[2]) && std::isfinite(q[3]);
}

std::array<float, 4> normalize_quat(const ufbx_quat& q) {
    std::array<float, 4> out{
        static_cast<float>(q.x), static_cast<float>(q.y),
        static_cast<float>(q.z), static_cast<float>(q.w)};
    if (!is_finite_quat(out)) return {0.0f, 0.0f, 0.0f, 1.0f};
    const float len = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
    if (len < 1e-12f) return {0.0f, 0.0f, 0.0f, 1.0f};
    return {out[0] / len, out[1] / len, out[2] / len, out[3] / len};
}

std::array<float, 3> sanitize_vec3(const ufbx_vec3& v, std::array<float, 3> fallback) {
    const std::array<float, 3> out{static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
    return is_finite_vec3(out) ? out : fallback;
}

std::array<float, 16> to_gltf_mat4(const ufbx_matrix& m) {
    std::array<float, 16> out{
        static_cast<float>(m.m00), static_cast<float>(m.m10), static_cast<float>(m.m20), 0.0f,
        static_cast<float>(m.m01), static_cast<float>(m.m11), static_cast<float>(m.m21), 0.0f,
        static_cast<float>(m.m02), static_cast<float>(m.m12), static_cast<float>(m.m22), 0.0f,
        static_cast<float>(m.m03), static_cast<float>(m.m13), static_cast<float>(m.m23), 1.0f,
    };
    for (float v : out) {
        if (!std::isfinite(v)) {
            return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        }
    }
    return out;
}

std::uint8_t to_u8_color(double v) {
    if (!std::isfinite(v)) return 255;
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
}

const ufbx_texture* resolve_file_texture(const ufbx_texture* tex) {
    if (!tex) return nullptr;
    if (tex->type == UFBX_TEXTURE_FILE) return tex;
    if (tex->file_textures.count > 0 && tex->file_textures.data[0]) return tex->file_textures.data[0];
    return nullptr;
}

std::string extract_safe_basename(std::string_view raw) {
    const std::size_t slash = raw.find_last_of("/\\");
    const std::string_view base = (slash == std::string_view::npos) ? raw : raw.substr(slash + 1);
    if (base.empty() || base == "." || base == ".." ||
        base.find(':') != std::string_view::npos || base.find('\0') != std::string_view::npos) {
        return {};
    }
    return std::string(base);
}

struct TexCacheKey {
    const ufbx_texture* tex = nullptr;
    bool is_srgb = false;
    bool operator==(const TexCacheKey&) const = default;
};

struct TexCacheKeyHash {
    std::size_t operator()(const TexCacheKey& k) const noexcept {
        return std::hash<const void*>{}(k.tex) ^ (k.is_srgb ? 0x9e3779b9u : 0u);
    }
};

std::optional<std::size_t> load_texture_image(
    const ufbx_texture* raw_tex,
    RawScene& out_scene,
    std::unordered_map<TexCacheKey, std::optional<std::size_t>, TexCacheKeyHash>& cache,
    const std::optional<std::filesystem::path>& base_dir,
    const std::vector<std::filesystem::path>& mtl_dirs,
    std::string_view asset_stem,
    std::size_t& total_external_bytes,
    std::size_t& external_file_count,
    bool is_obj,
    bool is_srgb) {
    const ufbx_texture* tex = resolve_file_texture(raw_tex);
    if (!tex) return std::nullopt;
    const TexCacheKey ckey{tex, is_srgb};
    if (auto it = cache.find(ckey); it != cache.end()) return it->second;

    std::vector<std::uint8_t> bytes;
    if (tex->content.data && tex->content.size > 0) {
        if (tex->content.size > detail::max_file_bytes ||
            tex->content.size > detail::max_asset_resource_bytes - total_external_bytes) {
            throw std::runtime_error("embedded texture exceeds maximum allowed size");
        }
        const auto* ptr = static_cast<const std::uint8_t*>(tex->content.data);
        bytes.assign(ptr, ptr + tex->content.size);
        total_external_bytes += bytes.size();
    } else if (base_dir.has_value()) {
        std::string_view rel = tex->relative_filename.length > 0
            ? std::string_view(tex->relative_filename.data, tex->relative_filename.length)
            : (is_obj && tex->filename.length > 0
                ? std::string_view(tex->filename.data, tex->filename.length)
                : std::string_view{});
        std::optional<std::vector<std::uint8_t>> maybe_bytes;
        if (!rel.empty()) {
            if (external_file_count >= max_external_files) {
                throw std::runtime_error("asset references too many external resources");
            }
            if (is_obj) {
                // OBJ strictly rejects traversal / absolute / drive paths.
                if (!is_safe_relative_local_path(rel)) {
                    (void)detail::read_contained_file(*base_dir, rel, total_external_bytes, false, true);
                }
                const std::string norm_rel = normalize_rel_slashes(rel);
                for (const auto& mtl_dir : mtl_dirs) {
                    const std::string joined = (mtl_dir / std::filesystem::path(norm_rel)).generic_string();
                    maybe_bytes = read_contained_if_present(*base_dir, joined, total_external_bytes);
                    if (maybe_bytes) break;
                }
                if (!maybe_bytes) {
                    maybe_bytes = read_contained_if_present(*base_dir, norm_rel, total_external_bytes);
                }
            } else if (is_safe_relative_local_path(rel)) {
                maybe_bytes = read_contained_if_present(*base_dir, normalize_rel_slashes(rel), total_external_bytes);
            }
        }
        // Real-world FBX files often embed an author's stale machine path (e.g. C:\Users\...\textures\foo.jpg)
        // or omit relative_filename. Safely check only the bare basename inside base_dir.
        if (!is_obj && !maybe_bytes) {
            std::string base_name = extract_safe_basename(rel);
            if (base_name.empty() && tex->filename.length > 0) {
                base_name = extract_safe_basename(std::string_view(tex->filename.data, tex->filename.length));
            }
            if (!base_name.empty()) {
                if (external_file_count >= max_external_files) {
                    throw std::runtime_error("asset references too many external resources");
                }
                std::vector<std::string> candidates = {
                    base_name,
                    "textures/" + base_name,
                    "Textures/" + base_name,
                };
                if (!asset_stem.empty()) {
                    candidates.push_back(std::string(asset_stem) + ".fbm/" + base_name);
                }
                for (const auto& cand : candidates) {
                    if (!is_safe_relative_local_path(cand)) continue;
                    maybe_bytes = read_contained_if_present(*base_dir, cand, total_external_bytes);
                    if (maybe_bytes) break;
                }
            }
        }
        if (maybe_bytes) {
            bytes = std::move(*maybe_bytes);
            ++external_file_count;
        }
    }

    std::optional<std::size_t> result;
    if (!bytes.empty()) {
        std::string mime = sniff_image_mime(bytes);
        if (!mime.empty()) {
            result = out_scene.images.size();
            out_scene.images.push_back({mime, std::move(bytes)});
        } else {
            // Transcode non-glTF image formats (EXR, TGA, BMP, PSD, GIF, etc.) to PNG.
            Image decoded;
            if (decode_image_rgba(bytes, decoded, is_srgb)) {
                result = out_scene.images.size();
                out_scene.images.push_back({"image/png", encode(decoded, ImageFormat::png)});
            }
        }
    }
    cache.emplace(ckey, result);
    return result;
}

RawMaterial convert_material(
    const ufbx_material* mat,
    RawScene& out_scene,
    std::unordered_map<TexCacheKey, std::optional<std::size_t>, TexCacheKeyHash>& tex_cache,
    const std::optional<std::filesystem::path>& base_dir,
    const std::vector<std::filesystem::path>& mtl_dirs,
    std::string_view asset_stem,
    std::size_t& total_external_bytes,
    std::size_t& external_file_count,
    bool is_obj) {
    RawMaterial out;
    out.name = to_string(mat->name);
    out.double_sided = true;

    auto map_texture = [&](const ufbx_material_map& map, bool is_srgb) -> std::optional<std::size_t> {
        if (!map.texture_enabled || !map.texture) return std::nullopt;
        return load_texture_image(map.texture, out_scene, tex_cache, base_dir, mtl_dirs, asset_stem,
                                  total_external_bytes, external_file_count, is_obj, is_srgb);
    };

    // Base color + texture (ufbx populates pbr.* for OBJ/MTL, PBR, and legacy FBX shaders)
    if (mat->pbr.base_color.has_value || mat->pbr.base_color.texture_enabled) {
        out.base_color_texture = map_texture(mat->pbr.base_color, true);
        if (mat->pbr.base_color.has_value) {
            const float factor = mat->pbr.base_factor.has_value
                ? static_cast<float>(mat->pbr.base_factor.value_real) : 1.0f;
            const auto& c = mat->pbr.base_color.value_vec4;
            out.base_color = {
                std::clamp(static_cast<float>(c.x) * factor, 0.0f, 1.0f),
                std::clamp(static_cast<float>(c.y) * factor, 0.0f, 1.0f),
                std::clamp(static_cast<float>(c.z) * factor, 0.0f, 1.0f),
                1.0f,
            };
        } else if (out.base_color_texture) {
            out.base_color = {1.0f, 1.0f, 1.0f, 1.0f};
        }
    } else if (mat->fbx.diffuse_color.has_value || mat->fbx.diffuse_color.texture_enabled) {
        out.base_color_texture = map_texture(mat->fbx.diffuse_color, true);
        if (mat->fbx.diffuse_color.has_value) {
            const float factor = mat->fbx.diffuse_factor.has_value
                ? static_cast<float>(mat->fbx.diffuse_factor.value_real) : 1.0f;
            const auto& c = mat->fbx.diffuse_color.value_vec4;
            out.base_color = {
                std::clamp(static_cast<float>(c.x) * factor, 0.0f, 1.0f),
                std::clamp(static_cast<float>(c.y) * factor, 0.0f, 1.0f),
                std::clamp(static_cast<float>(c.z) * factor, 0.0f, 1.0f),
                1.0f,
            };
        } else if (out.base_color_texture) {
            out.base_color = {1.0f, 1.0f, 1.0f, 1.0f};
        }
    }

    // Metallic & roughness
    if (mat->pbr.metalness.has_value) {
        out.metallic = std::clamp(static_cast<float>(mat->pbr.metalness.value_real), 0.0f, 1.0f);
    }
    if (mat->pbr.roughness.has_value) {
        float r = static_cast<float>(mat->pbr.roughness.value_real);
        if (mat->features.roughness_as_glossiness.enabled) r = 1.0f - r;
        out.roughness = std::clamp(r, 0.04f, 1.0f);
    } else if (mat->pbr.glossiness.has_value) {
        out.roughness = std::clamp(1.0f - static_cast<float>(mat->pbr.glossiness.value_real), 0.04f, 1.0f);
    } else if (mat->fbx.specular_exponent.has_value) {
        const float shininess = std::max(0.0f, static_cast<float>(mat->fbx.specular_exponent.value_real));
        out.roughness = std::clamp(std::sqrt(2.0f / (shininess + 2.0f)), 0.08f, 1.0f);
    }

    // Opacity / transparency
    float alpha = 1.0f;
    if (mat->pbr.opacity.has_value) {
        alpha = std::clamp(static_cast<float>(mat->pbr.opacity.value_real), 0.0f, 1.0f);
    } else if (mat->fbx.transparency_factor.has_value) {
        const float tf = std::clamp(static_cast<float>(mat->fbx.transparency_factor.value_real), 0.0f, 1.0f);
        if (mat->fbx.transparency_color.has_value) {
            const auto& tc = mat->fbx.transparency_color.value_vec3;
            const float avg = static_cast<float>((tc.x + tc.y + tc.z) / 3.0);
            alpha = std::clamp(1.0f - tf * avg, 0.0f, 1.0f);
        } else {
            alpha = 1.0f - tf;
        }
    }
    if (alpha < 0.999f) {
        out.base_color[3] = alpha;
        out.alpha_mode = "BLEND";
    }

    // Emission color & texture
    if (mat->pbr.emission_color.texture_enabled && mat->pbr.emission_color.texture) {
        out.emissive_texture = map_texture(mat->pbr.emission_color, true);
    } else if (mat->fbx.emission_color.texture_enabled && mat->fbx.emission_color.texture) {
        out.emissive_texture = map_texture(mat->fbx.emission_color, true);
    }
    if (mat->pbr.emission_color.has_value) {
        const float factor = mat->pbr.emission_factor.has_value
            ? static_cast<float>(mat->pbr.emission_factor.value_real) : 1.0f;
        const auto& e = mat->pbr.emission_color.value_vec3;
        out.emissive = {
            std::clamp(static_cast<float>(e.x) * factor, 0.0f, 1.0f),
            std::clamp(static_cast<float>(e.y) * factor, 0.0f, 1.0f),
            std::clamp(static_cast<float>(e.z) * factor, 0.0f, 1.0f),
        };
    } else if (mat->fbx.emission_color.has_value) {
        const float factor = mat->fbx.emission_factor.has_value
            ? static_cast<float>(mat->fbx.emission_factor.value_real) : 1.0f;
        const auto& e = mat->fbx.emission_color.value_vec3;
        out.emissive = {
            std::clamp(static_cast<float>(e.x) * factor, 0.0f, 1.0f),
            std::clamp(static_cast<float>(e.y) * factor, 0.0f, 1.0f),
            std::clamp(static_cast<float>(e.z) * factor, 0.0f, 1.0f),
        };
    }

    // Metallic, roughness, glossiness & ambient occlusion textures (pack into glTF ORM PNG when present)
    std::optional<std::size_t> metal_tex = map_texture(mat->pbr.metalness, false);
    std::optional<std::size_t> rough_tex = map_texture(mat->pbr.roughness, false);
    bool rough_is_gloss = mat->features.roughness_as_glossiness.enabled;
    if (!rough_tex && mat->pbr.glossiness.texture_enabled && mat->pbr.glossiness.texture) {
        rough_tex = map_texture(mat->pbr.glossiness, false);
        rough_is_gloss = true;
    }
    std::optional<std::size_t> ao_tex = map_texture(mat->pbr.ambient_occlusion, false);
    if (!ao_tex && mat->fbx.ambient_color.texture_enabled && mat->fbx.ambient_color.texture &&
        mat->fbx.ambient_color.texture != mat->pbr.base_color.texture &&
        mat->fbx.ambient_color.texture != mat->fbx.diffuse_color.texture) {
        ao_tex = map_texture(mat->fbx.ambient_color, false);
    }

    if (metal_tex || rough_tex || ao_tex) {
        if (metal_tex && rough_tex && *metal_tex == *rough_tex && !rough_is_gloss && (!ao_tex || *ao_tex == *metal_tex)) {
            // Already a single packed ORM/MR texture.
            out.metallic_roughness_texture = *metal_tex;
            if (ao_tex) out.occlusion_texture = *ao_tex;
            out.metallic = 1.0f;
            out.roughness = 1.0f;
        } else {
            Image metal_img, rough_img, ao_img;
            const bool has_m = metal_tex && decode_image_rgba(out_scene.images[*metal_tex].bytes, metal_img);
            const bool has_r = rough_tex && decode_image_rgba(out_scene.images[*rough_tex].bytes, rough_img);
            const bool has_a = ao_tex && decode_image_rgba(out_scene.images[*ao_tex].bytes, ao_img);
            if (has_m || has_r || has_a) {
                std::uint32_t w = 1, h = 1;
                if (has_m) { w = std::max(w, metal_img.size.width); h = std::max(h, metal_img.size.height); }
                if (has_r) { w = std::max(w, rough_img.size.width); h = std::max(h, rough_img.size.height); }
                if (has_a) { w = std::max(w, ao_img.size.width); h = std::max(h, ao_img.size.height); }
                w = std::min(w, 4096u);
                h = std::min(h, 4096u);
                const std::uint8_t def_r = static_cast<std::uint8_t>(std::lround(std::clamp(out.roughness, 0.04f, 1.0f) * 255.0f));
                const std::uint8_t def_m = static_cast<std::uint8_t>(std::lround(std::clamp(out.metallic, 0.0f, 1.0f) * 255.0f));
                Image orm{{w, h}, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 255)};
                for (std::uint32_t y = 0; y < h; ++y) {
                    for (std::uint32_t x = 0; x < w; ++x) {
                        const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
                        const std::uint8_t av = has_a ? sample_channel_nearest(ao_img, x, y, w, h, 0) : 255;
                        std::uint8_t rv = has_r ? sample_channel_nearest(rough_img, x, y, w, h, 1) : def_r;
                        if (has_r && rough_is_gloss) rv = static_cast<std::uint8_t>(255 - rv);
                        const std::uint8_t mv = has_m ? sample_channel_nearest(metal_img, x, y, w, h, 2) : def_m;
                        orm.pixels[idx + 0] = av;
                        orm.pixels[idx + 1] = rv;
                        orm.pixels[idx + 2] = mv;
                        orm.pixels[idx + 3] = 255;
                    }
                }
                const std::size_t orm_idx = out_scene.images.size();
                out_scene.images.push_back({"image/png", encode(orm, ImageFormat::png)});
                if (has_m || has_r) {
                    out.metallic_roughness_texture = orm_idx;
                    out.metallic = has_m ? 1.0f : out.metallic;
                    out.roughness = has_r ? 1.0f : out.roughness;
                }
                if (has_a) out.occlusion_texture = orm_idx;
            }
        }
    }

    // Opacity / transparency map (merge into baseColor alpha when present)
    std::optional<std::size_t> opacity_tex = map_texture(mat->pbr.opacity, false);
    bool opacity_is_inverted = false;
    if (!opacity_tex && mat->fbx.transparency_factor.texture_enabled && mat->fbx.transparency_factor.texture) {
        opacity_tex = map_texture(mat->fbx.transparency_factor, false);
        opacity_is_inverted = true;
    }
    if (opacity_tex) {
        Image op_img;
        if (decode_image_rgba(out_scene.images[*opacity_tex].bytes, op_img)) {
            Image base_img;
            const bool has_base = out.base_color_texture && decode_image_rgba(out_scene.images[*out.base_color_texture].bytes, base_img);
            const std::uint32_t w = std::min(has_base ? std::max(base_img.size.width, op_img.size.width) : op_img.size.width, 4096u);
            const std::uint32_t h = std::min(has_base ? std::max(base_img.size.height, op_img.size.height) : op_img.size.height, 4096u);
            const std::uint8_t br = to_u8_color(out.base_color[0]);
            const std::uint8_t bg = to_u8_color(out.base_color[1]);
            const std::uint8_t bb = to_u8_color(out.base_color[2]);
            Image merged{{w, h}, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 255)};
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
                    merged.pixels[idx + 0] = has_base ? sample_channel_nearest(base_img, x, y, w, h, 0) : br;
                    merged.pixels[idx + 1] = has_base ? sample_channel_nearest(base_img, x, y, w, h, 1) : bg;
                    merged.pixels[idx + 2] = has_base ? sample_channel_nearest(base_img, x, y, w, h, 2) : bb;
                    std::uint8_t a = sample_channel_nearest(op_img, x, y, w, h, 0);
                    if (opacity_is_inverted) a = static_cast<std::uint8_t>(255 - a);
                    merged.pixels[idx + 3] = a;
                }
            }
            out.base_color_texture = out_scene.images.size();
            out_scene.images.push_back({"image/png", encode(merged, ImageFormat::png)});
            if (!has_base) out.base_color = {1.0f, 1.0f, 1.0f, 1.0f};
            out.alpha_mode = "BLEND";
        }
    }

    // Normal map
    if (mat->pbr.normal_map.texture_enabled && mat->pbr.normal_map.texture) {
        out.normal_texture = map_texture(mat->pbr.normal_map, false);
    } else if (mat->fbx.normal_map.texture_enabled && mat->fbx.normal_map.texture) {
        out.normal_texture = map_texture(mat->fbx.normal_map, false);
    }

    return out;
}

struct VertexKey {
    std::uint32_t v;
    std::uint32_t n;
    std::uint32_t uv;
    std::uint32_t c;
    bool operator==(const VertexKey&) const = default;
};

struct VertexKeyHash {
    std::size_t operator()(const VertexKey& k) const noexcept {
        std::size_t h = std::hash<std::uint32_t>{}(k.v);
        h ^= std::hash<std::uint32_t>{}(k.n) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= std::hash<std::uint32_t>{}(k.uv) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= std::hash<std::uint32_t>{}(k.c) + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};

struct BlendChannelBinding {
    std::uint32_t element_id = 0;
    float initial_weight = 0.0f;
    const ufbx_blend_shape* shape = nullptr;
    std::unordered_map<std::uint32_t, std::array<float, 3>> pos_offsets;
    std::unordered_map<std::uint32_t, std::array<float, 3>> norm_offsets;
};

struct ConvertedMeshResult {
    RawMesh mesh;
    std::vector<std::uint32_t> blend_channel_element_ids;
    std::vector<float> blend_initial_weights;
};

ConvertedMeshResult convert_mesh(
    const ufbx_mesh* mesh,
    const ufbx_node* owner_node,
    const std::unordered_map<const ufbx_material*, std::size_t>& mat_map,
    std::size_t default_material,
    std::size_t color_default_material,
    const ufbx_skin_deformer* skin,
    std::size_t& total_triangles,
    std::string_view label) {
    ConvertedMeshResult result;
    RawMesh& out = result.mesh;
    out.name = to_string(mesh->name);
    if (out.name.empty() && owner_node) out.name = to_string(owner_node->name);

    const bool has_normals = mesh->vertex_normal.exists;
    const bool has_uvs = mesh->vertex_uv.exists;
    const bool has_colors = mesh->vertex_color.exists;
    const bool has_skin = skin && skin->clusters.count > 0 && skin->clusters.count <= 65535 &&
                          skin->vertices.count == mesh->num_vertices;

    // Collect blend-shape channels (if any)
    std::vector<BlendChannelBinding> blend_channels;
    for (std::size_t d = 0; d < mesh->blend_deformers.count && blend_channels.size() < max_morph_targets; ++d) {
        const ufbx_blend_deformer* def = mesh->blend_deformers.data[d];
        if (!def) continue;
        for (std::size_t c = 0; c < def->channels.count && blend_channels.size() < max_morph_targets; ++c) {
            const ufbx_blend_channel* ch = def->channels.data[c];
            if (!ch) continue;
            const ufbx_blend_shape* shape = ch->target_shape;
            if (!shape && ch->keyframes.count > 0) shape = ch->keyframes.data[ch->keyframes.count - 1].shape;
            if (!shape || shape->num_offsets == 0) continue;
            BlendChannelBinding binding;
            binding.element_id = ch->element_id;
            binding.initial_weight = std::isfinite(ch->weight) ? static_cast<float>(ch->weight) : 0.0f;
            binding.shape = shape;
            binding.pos_offsets.reserve(shape->num_offsets);
            const bool shape_has_normals = shape->normal_offsets.count == shape->num_offsets;
            if (shape_has_normals) binding.norm_offsets.reserve(shape->num_offsets);
            for (std::size_t k = 0; k < shape->num_offsets; ++k) {
                const std::uint32_t vid = shape->offset_vertices.data[k];
                if (vid >= mesh->num_vertices) continue;
                const auto dp = sanitize_vec3(shape->position_offsets.data[k], {0.0f, 0.0f, 0.0f});
                binding.pos_offsets[vid] = dp;
                if (shape_has_normals) {
                    binding.norm_offsets[vid] = sanitize_vec3(shape->normal_offsets.data[k], {0.0f, 0.0f, 0.0f});
                }
            }
            if (!binding.pos_offsets.empty()) {
                result.blend_channel_element_ids.push_back(binding.element_id);
                result.blend_initial_weights.push_back(binding.initial_weight);
                out.morph_weights.push_back(binding.initial_weight);
                blend_channels.push_back(std::move(binding));
            }
        }
    }

    std::vector<std::uint32_t> tri_indices(std::max<std::size_t>(mesh->max_face_triangles * 3, 3));

    auto build_primitive = [&](const ufbx_uint32_list* face_indices, std::size_t num_faces,
                               std::optional<std::size_t> mat_idx) {
        RawPrimitive prim;
        prim.material = mat_idx.value_or(has_colors ? color_default_material : default_material);
        prim.targets.resize(blend_channels.size());
        std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash> vert_map;

        for (std::size_t fi = 0; fi < num_faces; ++fi) {
            const std::uint32_t face_id = face_indices ? face_indices->data[fi] : static_cast<std::uint32_t>(fi);
            const ufbx_face face = mesh->faces.data[face_id];
            if (face.num_indices < 3) continue;
            const std::uint32_t num_tris = ufbx_triangulate_face(tri_indices.data(), tri_indices.size(), mesh, face);
            if (total_triangles + num_tris > max_total_triangles) {
                throw std::runtime_error("mesh triangle count exceeds maximum supported limit in " + std::string(label));
            }
            total_triangles += num_tris;
            for (std::uint32_t t = 0; t < num_tris; ++t) {
                for (int k = 0; k < 3; ++k) {
                    const std::uint32_t corner = tri_indices[t * 3 + k];
                    const std::uint32_t vid = mesh->vertex_indices.data[corner];
                    const VertexKey key{
                        vid,
                        has_normals ? mesh->vertex_normal.indices.data[corner] : 0u,
                        has_uvs ? mesh->vertex_uv.indices.data[corner] : 0u,
                        has_colors ? mesh->vertex_color.indices.data[corner] : 0u,
                    };
                    auto [it, inserted] = vert_map.emplace(key, static_cast<std::uint32_t>(prim.positions.size()));
                    if (inserted) {
                        const ufbx_vec3 p = ufbx_get_vertex_vec3(&mesh->vertex_position, corner);
                        const std::array<float, 3> pos{
                            static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
                        if (!is_finite_vec3(pos)) {
                            throw std::runtime_error("mesh contains non-finite vertex positions in " + std::string(label));
                        }
                        prim.positions.push_back(pos);
                        if (has_normals) {
                            const ufbx_vec3 n = ufbx_get_vertex_vec3(&mesh->vertex_normal, corner);
                            const std::array<float, 3> nf{
                                static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
                            const float len = std::sqrt(nf[0] * nf[0] + nf[1] * nf[1] + nf[2] * nf[2]);
                            if (is_finite_vec3(nf) && len > 1e-12f) {
                                prim.normals.push_back({nf[0] / len, nf[1] / len, nf[2] / len});
                            } else {
                                prim.normals.push_back({0.0f, 1.0f, 0.0f});
                            }
                        }
                        if (has_uvs) {
                            const ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, corner);
                            const float u = std::isfinite(uv.x) ? static_cast<float>(uv.x) : 0.0f;
                            const float v = std::isfinite(uv.y) ? static_cast<float>(1.0 - uv.y) : 0.0f;
                            prim.uvs.push_back({u, v});
                        }
                        if (has_colors) {
                            const ufbx_vec4 col = ufbx_get_vertex_vec4(&mesh->vertex_color, corner);
                            prim.colors.push_back({
                                to_u8_color(col.x), to_u8_color(col.y), to_u8_color(col.z), to_u8_color(col.w)});
                        }
                        if (has_skin) {
                            const ufbx_skin_vertex sv = skin->vertices.data[vid];
                            std::array<std::uint16_t, 4> j{0, 0, 0, 0};
                            std::array<float, 4> w{0.0f, 0.0f, 0.0f, 0.0f};
                            float sum = 0.0f;
                            const std::uint32_t take = std::min<std::uint32_t>(sv.num_weights, 4u);
                            for (std::uint32_t wi = 0; wi < take; ++wi) {
                                const ufbx_skin_weight sw = skin->weights.data[sv.weight_begin + wi];
                                if (sw.cluster_index >= skin->clusters.count || !std::isfinite(sw.weight) || sw.weight <= 0.0) {
                                    continue;
                                }
                                j[wi] = static_cast<std::uint16_t>(sw.cluster_index);
                                w[wi] = static_cast<float>(sw.weight);
                                sum += w[wi];
                            }
                            if (sum > 1e-8f) {
                                for (float& v : w) v /= sum;
                            } else {
                                w[0] = 1.0f;
                            }
                            prim.joints.push_back(j);
                            prim.weights.push_back(w);
                        }
                        for (std::size_t b = 0; b < blend_channels.size(); ++b) {
                            const auto& bc = blend_channels[b];
                            auto pit = bc.pos_offsets.find(vid);
                            prim.targets[b].position_deltas.push_back(
                                pit != bc.pos_offsets.end() ? pit->second : std::array<float, 3>{0.0f, 0.0f, 0.0f});
                            if (!bc.norm_offsets.empty()) {
                                auto nit = bc.norm_offsets.find(vid);
                                prim.targets[b].normal_deltas.push_back(
                                    nit != bc.norm_offsets.end() ? nit->second : std::array<float, 3>{0.0f, 0.0f, 0.0f});
                            }
                        }
                    }
                    prim.indices.push_back(it->second);
                }
            }
        }
        if (!prim.positions.empty()) out.primitives.push_back(std::move(prim));
    };

    auto lookup_material = [&](std::uint32_t part_index) -> std::optional<std::size_t> {
        const ufbx_material* mat = nullptr;
        if (owner_node && part_index < owner_node->materials.count) {
            mat = owner_node->materials.data[part_index];
        } else if (part_index < mesh->materials.count) {
            mat = mesh->materials.data[part_index];
        }
        if (!mat) return std::nullopt;
        if (auto it = mat_map.find(mat); it != mat_map.end()) return it->second;
        return std::nullopt;
    };

    if (mesh->material_parts.count > 0) {
        for (std::size_t p = 0; p < mesh->material_parts.count; ++p) {
            const auto& part = mesh->material_parts.data[p];
            if (part.num_triangles == 0) continue;
            build_primitive(&part.face_indices, part.face_indices.count, lookup_material(part.index));
        }
    } else if (mesh->num_faces > 0) {
        build_primitive(nullptr, mesh->num_faces, lookup_material(0));
    }

    return result;
}

float sample_baked_prop_scalar(const ufbx_baked_prop& prop, double time, float fallback) {
    if (prop.keys.count == 0) return fallback;
    if (prop.keys.count == 1 || time <= prop.keys.data[0].time) {
        return static_cast<float>(prop.keys.data[0].value.x);
    }
    const std::size_t last = prop.keys.count - 1;
    if (time >= prop.keys.data[last].time) {
        return static_cast<float>(prop.keys.data[last].value.x);
    }
    // Binary search for interval
    std::size_t lo = 0, hi = last;
    while (lo + 1 < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (prop.keys.data[mid].time <= time) lo = mid;
        else hi = mid;
    }
    const double t0 = prop.keys.data[lo].time;
    const double t1 = prop.keys.data[hi].time;
    const double v0 = prop.keys.data[lo].value.x;
    const double v1 = prop.keys.data[hi].value.x;
    if (t1 <= t0) return static_cast<float>(v0);
    const double alpha = (time - t0) / (t1 - t0);
    return static_cast<float>(v0 + (v1 - v0) * alpha);
}

} // namespace

std::vector<std::uint8_t> import_ufbx_to_glb(
    std::span<const std::uint8_t> bytes,
    const std::optional<std::filesystem::path>& base_dir,
    std::string_view label,
    bool is_obj) {
    if (bytes.empty()) {
        throw std::runtime_error("empty " + std::string(is_obj ? "OBJ" : "FBX") + " file " + std::string(label));
    }

    std::size_t total_external_bytes = 0;
    std::size_t external_file_count = 0;
    OpenFileContext open_ctx{&base_dir, &total_external_bytes, &external_file_count, is_obj && base_dir.has_value(), {}, {}};

    ufbx_load_opts opts{};
    opts.temp_allocator.memory_limit = max_ufbx_memory;
    opts.result_allocator.memory_limit = max_ufbx_memory;
    opts.node_depth_limit = max_node_depth;
    opts.file_format = is_obj ? UFBX_FILE_FORMAT_OBJ : UFBX_FILE_FORMAT_FBX;
    opts.no_format_from_content = true;
    opts.no_format_from_extension = true;
    opts.generate_missing_normals = true;
    opts.normalize_normals = true;
    opts.clean_skin_weights = true;
    opts.use_blender_pbr_material = true;
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0;
    opts.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    opts.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_HELPER_NODES;
    opts.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
    opts.pivot_handling = UFBX_PIVOT_HANDLING_ADJUST_TO_PIVOT;
    opts.obj_split_groups = true;
    opts.load_external_files = is_obj && base_dir.has_value();
    opts.ignore_missing_external_files = true;
    opts.open_file_cb.fn = open_file_callback;
    opts.open_file_cb.user = &open_ctx;

    ufbx_error ufbx_err{};
    std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_memory(bytes.data(), bytes.size(), &opts, &ufbx_err), ufbx_free_scene);
    if (!open_ctx.error.empty()) {
        throw std::runtime_error(open_ctx.error);
    }
    if (!scene) {
        const std::string desc = ufbx_err.description.length > 0
            ? std::string(ufbx_err.description.data, ufbx_err.description.length)
            : "parse failed";
        throw std::runtime_error("invalid " + std::string(is_obj ? "OBJ" : "FBX") + " file " +
                                 std::string(label) + ": " + desc);
    }

    RawScene out;
    const auto stem = std::filesystem::path(label).stem().string();
    out.name = stem.empty() ? "scene" : stem;

    // Default fallback material at index 0; white vertex-color default at index 1 if needed.
    RawMaterial default_mat;
    default_mat.name = "default";
    default_mat.base_color = {0.76f, 0.78f, 0.80f, 1.0f};
    default_mat.metallic = 0.0f;
    default_mat.roughness = 0.55f;
    default_mat.double_sided = true;
    out.materials.push_back(std::move(default_mat));

    std::optional<std::size_t> vertex_color_default_mat;
    auto get_color_default_mat = [&]() -> std::size_t {
        if (!vertex_color_default_mat) {
            RawMaterial vmat;
            vmat.name = "vertex_color";
            vmat.base_color = {1.0f, 1.0f, 1.0f, 1.0f};
            vmat.metallic = 0.0f;
            vmat.roughness = 0.55f;
            vmat.double_sided = true;
            vertex_color_default_mat = out.materials.size();
            out.materials.push_back(std::move(vmat));
        }
        return *vertex_color_default_mat;
    };

    std::unordered_map<TexCacheKey, std::optional<std::size_t>, TexCacheKeyHash> tex_cache;
    std::unordered_map<const ufbx_material*, std::size_t> mat_map;
    for (std::size_t i = 0; i < scene->materials.count; ++i) {
        const ufbx_material* mat = scene->materials.data[i];
        if (!mat) continue;
        const std::size_t idx = out.materials.size();
        out.materials.push_back(convert_material(
            mat, out, tex_cache, base_dir, open_ctx.mtl_dirs, stem, total_external_bytes, external_file_count, is_obj));
        mat_map.emplace(mat, idx);
    }

    // Pass 1: Build complete node hierarchy first so skin joints can reference any node.
    std::unordered_map<std::uint32_t, std::size_t> typed_id_to_node;
    std::vector<const ufbx_node*> ordered_nodes;

    struct VisitFrame {
        const ufbx_node* node;
        std::optional<std::size_t> parent_idx;
    };
    std::vector<VisitFrame> stack;
    if (scene->root_node) {
        for (std::size_t i = scene->root_node->children.count; i > 0; --i) {
            stack.push_back({scene->root_node->children.data[i - 1], std::nullopt});
        }
    }
    while (!stack.empty()) {
        const auto [node, parent_idx] = stack.back();
        stack.pop_back();
        if (!node) continue;

        const std::size_t out_idx = out.nodes.size();
        RawNode rn;
        rn.name = to_string(node->name);
        rn.translation = sanitize_vec3(node->local_transform.translation, {0.0f, 0.0f, 0.0f});
        rn.rotation = normalize_quat(node->local_transform.rotation);
        rn.scale = sanitize_vec3(node->local_transform.scale, {1.0f, 1.0f, 1.0f});
        out.nodes.push_back(std::move(rn));
        ordered_nodes.push_back(node);
        typed_id_to_node.emplace(node->typed_id, out_idx);
        if (parent_idx) out.nodes[*parent_idx].children.push_back(out_idx);
        else out.roots.push_back(out_idx);

        for (std::size_t i = node->children.count; i > 0; --i) {
            stack.push_back({node->children.data[i - 1], out_idx});
        }
    }

    // Pass 2: Convert meshes (with instancing cache), skins, and blend-shape bindings.
    struct MeshCacheKey {
        const ufbx_mesh* mesh;
        std::vector<const ufbx_material*> materials;
        bool operator<(const MeshCacheKey& o) const {
            if (mesh != o.mesh) return mesh < o.mesh;
            return materials < o.materials;
        }
    };
    struct CachedMeshInfo {
        std::size_t mesh_idx = 0;
        std::vector<std::uint32_t> blend_element_ids;
        std::vector<float> blend_initial_weights;
    };
    std::map<MeshCacheKey, CachedMeshInfo> mesh_cache;
    std::unordered_map<const ufbx_skin_deformer*, std::size_t> skin_cache;
    struct NodeBlendTarget {
        std::size_t node_idx;
        std::vector<std::uint32_t> element_ids;
        std::vector<float> initial_weights;
    };
    std::vector<NodeBlendTarget> node_blend_targets;
    std::size_t total_triangles = 0;

    for (std::size_t out_idx = 0; out_idx < ordered_nodes.size(); ++out_idx) {
        const ufbx_node* node = ordered_nodes[out_idx];
        if (!node->mesh || !node->visible) continue;

        const ufbx_skin_deformer* skin = nullptr;
        if (node->mesh->skin_deformers.count > 0) {
            const ufbx_skin_deformer* cand = node->mesh->skin_deformers.data[0];
            if (cand && cand->clusters.count > 0 && cand->clusters.count <= 65535 &&
                cand->vertices.count == node->mesh->num_vertices) {
                // Verify all cluster bone nodes exist in our node graph.
                bool all_bones_mapped = true;
                for (std::size_t c = 0; c < cand->clusters.count; ++c) {
                    const ufbx_skin_cluster* cl = cand->clusters.data[c];
                    if (!cl || !cl->bone_node || !typed_id_to_node.contains(cl->bone_node->typed_id)) {
                        all_bones_mapped = false;
                        break;
                    }
                }
                if (all_bones_mapped) skin = cand;
            }
        }

        MeshCacheKey key{node->mesh, {}};
        key.materials.reserve(node->materials.count);
        for (std::size_t m = 0; m < node->materials.count; ++m) {
            key.materials.push_back(node->materials.data[m]);
        }

        if (auto it = mesh_cache.find(key); it != mesh_cache.end()) {
            out.nodes[out_idx].mesh = it->second.mesh_idx;
            if (!it->second.blend_element_ids.empty()) {
                node_blend_targets.push_back({out_idx, it->second.blend_element_ids, it->second.blend_initial_weights});
            }
        } else {
            const std::size_t color_mat = node->mesh->vertex_color.exists ? get_color_default_mat() : 0;
            auto converted = convert_mesh(
                node->mesh, node, mat_map, 0, color_mat, skin, total_triangles, label);
            if (!converted.mesh.primitives.empty()) {
                const std::size_t mesh_idx = out.meshes.size();
                out.meshes.push_back(std::move(converted.mesh));
                out.nodes[out_idx].mesh = mesh_idx;
                if (!converted.blend_channel_element_ids.empty()) {
                    node_blend_targets.push_back(
                        {out_idx, converted.blend_channel_element_ids, converted.blend_initial_weights});
                }
                mesh_cache.emplace(std::move(key), CachedMeshInfo{
                    mesh_idx, std::move(converted.blend_channel_element_ids),
                    std::move(converted.blend_initial_weights)});
            }
        }

        if (skin && out.nodes[out_idx].mesh.has_value()) {
            auto sit = skin_cache.find(skin);
            if (sit != skin_cache.end()) {
                out.nodes[out_idx].skin = sit->second;
            } else {
                RawSkin rs;
                rs.name = to_string(skin->name);
                rs.joints.reserve(skin->clusters.count);
                rs.inverse_bind_matrices.reserve(skin->clusters.count);
                for (std::size_t c = 0; c < skin->clusters.count; ++c) {
                    const ufbx_skin_cluster* cl = skin->clusters.data[c];
                    rs.joints.push_back(typed_id_to_node.at(cl->bone_node->typed_id));
                    rs.inverse_bind_matrices.push_back(to_gltf_mat4(cl->geometry_to_bone));
                }
                const std::size_t skin_idx = out.skins.size();
                out.skins.push_back(std::move(rs));
                skin_cache.emplace(skin, skin_idx);
                out.nodes[out_idx].skin = skin_idx;
            }
        }
    }

    if (out.meshes.empty()) {
        throw std::runtime_error(std::string(is_obj ? "OBJ" : "FBX") + " file contains no renderable geometry: " +
                                 std::string(label));
    }

    // Pass 3: Bake FBX animations (node TRS + morph-target weights)
    if (!is_obj && scene->anim_stacks.count > 0) {
        for (std::size_t i = 0; i < scene->anim_stacks.count; ++i) {
            const ufbx_anim_stack* anim_stack = scene->anim_stacks.data[i];
            if (!anim_stack || !anim_stack->anim) continue;
            ufbx_bake_opts bake_opts{};
            bake_opts.temp_allocator.memory_limit = max_ufbx_memory / 2;
            bake_opts.result_allocator.memory_limit = max_ufbx_memory / 2;
            bake_opts.trim_start_time = true;
            bake_opts.resample_rate = 30.0;
            bake_opts.maximum_sample_rate = 60.0;
            std::unique_ptr<ufbx_baked_anim, decltype(&ufbx_free_baked_anim)> baked(
                ufbx_bake_anim(scene.get(), anim_stack->anim, &bake_opts, nullptr), ufbx_free_baked_anim);
            if (!baked) continue;

            RawClip clip;
            clip.name = to_string(anim_stack->name);
            for (std::size_t n = 0; n < baked->nodes.count; ++n) {
                const auto& bn = baked->nodes.data[n];
                auto it = typed_id_to_node.find(bn.typed_id);
                if (it == typed_id_to_node.end()) continue;
                const std::size_t gltf_node = it->second;

                auto add_vec3_channel = [&](const ufbx_baked_vec3_list& keys, bool constant, const char* path_name) {
                    if (constant || keys.count < 2) return;
                    RawChannel ch;
                    ch.node = gltf_node;
                    ch.path = path_name;
                    ch.times.reserve(keys.count);
                    ch.values.reserve(keys.count * 3);
                    float prev_t = -1.0f;
                    for (std::size_t k = 0; k < keys.count; ++k) {
                        const float t = static_cast<float>(std::max(0.0, keys.data[k].time));
                        if (!std::isfinite(t) || t <= prev_t) continue;
                        const auto v = sanitize_vec3(keys.data[k].value, path_name[0] == 's'
                            ? std::array<float, 3>{1.0f, 1.0f, 1.0f} : std::array<float, 3>{0.0f, 0.0f, 0.0f});
                        ch.times.push_back(t);
                        ch.values.insert(ch.values.end(), v.begin(), v.end());
                        prev_t = t;
                    }
                    if (ch.times.size() >= 2) clip.channels.push_back(std::move(ch));
                };

                add_vec3_channel(bn.translation_keys, bn.constant_translation, "translation");
                add_vec3_channel(bn.scale_keys, bn.constant_scale, "scale");

                if (!bn.constant_rotation && bn.rotation_keys.count >= 2) {
                    RawChannel ch;
                    ch.node = gltf_node;
                    ch.path = "rotation";
                    ch.times.reserve(bn.rotation_keys.count);
                    ch.values.reserve(bn.rotation_keys.count * 4);
                    float prev_t = -1.0f;
                    for (std::size_t k = 0; k < bn.rotation_keys.count; ++k) {
                        const float t = static_cast<float>(std::max(0.0, bn.rotation_keys.data[k].time));
                        if (!std::isfinite(t) || t <= prev_t) continue;
                        const auto q = normalize_quat(bn.rotation_keys.data[k].value);
                        ch.times.push_back(t);
                        ch.values.insert(ch.values.end(), q.begin(), q.end());
                        prev_t = t;
                    }
                    if (ch.times.size() >= 2) clip.channels.push_back(std::move(ch));
                }
            }

            // Blend-shape ("DeformPercent") morph weight animation channels
            if (!node_blend_targets.empty() && baked->elements.count > 0) {
                std::unordered_map<std::uint32_t, const ufbx_baked_prop*> deform_props;
                for (std::size_t e = 0; e < baked->elements.count; ++e) {
                    const auto& elem = baked->elements.data[e];
                    for (std::size_t p = 0; p < elem.props.count; ++p) {
                        const auto& prop = elem.props.data[p];
                        if (to_string(prop.name) == "DeformPercent" && !prop.constant_value && prop.keys.count >= 2) {
                            deform_props.emplace(elem.element_id, &prop);
                        }
                    }
                }
                for (const auto& target : node_blend_targets) {
                    std::vector<double> all_times;
                    for (std::uint32_t eid : target.element_ids) {
                        auto it = deform_props.find(eid);
                        if (it == deform_props.end()) continue;
                        for (std::size_t k = 0; k < it->second->keys.count; ++k) {
                            const double t = std::max(0.0, it->second->keys.data[k].time);
                            if (std::isfinite(t)) all_times.push_back(t);
                        }
                    }
                    if (all_times.size() < 2) continue;
                    std::sort(all_times.begin(), all_times.end());
                    std::vector<float> unique_times;
                    unique_times.reserve(all_times.size());
                    for (double t : all_times) {
                        const float tf = static_cast<float>(t);
                        if (unique_times.empty() || tf > unique_times.back()) unique_times.push_back(tf);
                    }
                    if (unique_times.size() < 2) continue;

                    RawChannel ch;
                    ch.node = target.node_idx;
                    ch.path = "weights";
                    ch.times = std::move(unique_times);
                    ch.values.reserve(ch.times.size() * target.element_ids.size());
                    for (float tf : ch.times) {
                        for (std::size_t b = 0; b < target.element_ids.size(); ++b) {
                            auto it = deform_props.find(target.element_ids[b]);
                            float w = target.initial_weights[b];
                            if (it != deform_props.end()) {
                                w = sample_baked_prop_scalar(*it->second, tf, w * 100.0f) * 0.01f;
                            }
                            ch.values.push_back(std::isfinite(w) ? w : 0.0f);
                        }
                    }
                    clip.channels.push_back(std::move(ch));
                }
            }

            if (!clip.channels.empty()) out.clips.push_back(std::move(clip));
        }
    }

    return build_glb(out);
}

} // namespace frame3d::importers
