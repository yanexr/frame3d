#include "detail.hpp"

#include <cgltf.h>
#include <math/vec3.h>
#include <nlohmann/json.hpp>
#include <webp/decode.h>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <numbers>
#include <stdexcept>

extern "C" {
int stbi_info_from_memory(const unsigned char*, int, int*, int*, int*);
unsigned char* stbi_load_from_memory(const unsigned char*, int, int*, int*, int*, int);
void stbi_image_free(void*);
}

namespace frame3d {
MaterialShape material_shape(std::string_view name) {
    if (name == "sphere") return MaterialShape::sphere;
    if (name == "table") return MaterialShape::table;
    if (name == "drape") return MaterialShape::drape;
    if (name == "folds") return MaterialShape::folds;
    throw std::invalid_argument("material must be sphere, table, drape or folds");
}
} // namespace frame3d

namespace frame3d::detail {
namespace {

using nlohmann::json;
using filament::math::float3;
constexpr float pi = std::numbers::pi_v<float>;

std::string resource_name(const AssetData& data, std::string name) {
    while (data.resources.contains(name)) name.insert(0, "_");
    return name;
}

bool decode_map_rgba(std::span<const std::uint8_t> bytes, Image& out) {
    if (bytes.size() >= 12 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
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

// Files in a texture directory are deliberately opt-in. Match whole tokens only,
// reject ambiguous sets and let the normal glTF importer validate the resources.
json texture_set(AssetData& asset, const std::filesystem::path& directory, std::filesystem::path& discovered_height) {
    std::map<std::string, std::string> files;
    std::error_code ec;
    for (const auto& file : std::filesystem::directory_iterator(directory, ec)) {
        if (!file.is_regular_file(ec)) continue;
        auto name = path_to_utf8(file.path().filename());
        std::string s = name;
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (!s.ends_with(".jpg") && !s.ends_with(".jpeg") && !s.ends_with(".png") && !s.ends_with(".webp")) continue;
        for (auto& c : s) if (c == '-' || c == '.' || c == ' ') c = '_';
        s = "_" + s;
        const auto has = [&](const char* token) { return s.find(token) != std::string::npos; };
        std::string role;
        if (has("_diff_") || has("_diffuse_") || has("_albedo_") || has("_col_") ||
            has("_color_") || has("_basecolor_")) role = "base";
        else if (has("_arm_") || has("_orm_")) role = "orm";
        else if (has("_rough_") || has("_roughness_")) role = "roughness";
        else if (has("_metal_") || has("_metallic_") || has("_metalness_")) role = "metallic";
        else if (has("_ao_") || has("_ambientocclusion_")) role = "ao";
        else if (has("_emissive_") || has("_emission_")) role = "emissive";
        else if (has("_normalgl_") || has("_nor_gl_") || (has("_normal_") && !has("_dx_"))) role = "normal";
        else if (has("_normaldx_") || has("_nor_dx_") || (has("_normal_") && has("_dx_"))) role = "normal_dx";
        else if (has("_disp_") || has("_displacement_") || has("_height_") || has("_bump_")) role = "height";
        else continue;
        if (!files.emplace(role, name).second)
            throw std::invalid_argument("multiple " + role + " maps in texture directory");
    }
    if (!files.contains("base")) throw std::invalid_argument("texture directory needs one base color map");
    if (files.contains("height")) discovered_height = directory / path_from_utf8(files.at("height"));

    json doc = {{"asset", {{"version", "2.0"}}}};
    bool uses_webp = false;
    auto add_image_tex = [&](const std::string& uri) {
        const auto index = doc["images"].size();
        doc["images"].push_back({{"uri", uri}});
        std::string lower = uri;
        for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower.ends_with(".webp")) {
            uses_webp = true;
            doc["textures"].push_back({{"extensions", {{"EXT_texture_webp", {{"source", index}}}}}});
        } else {
            doc["textures"].push_back({{"source", index}});
        }
        return json{{"index", index}};
    };
    auto texture = [&](const char* key) { return add_image_tex(files.at(key)); };

    json pbr = {{"baseColorTexture", texture("base")}, {"metallicFactor", 0}, {"roughnessFactor", 0.72}};
    json mat;
    if (files.contains("orm")) {
        pbr["metallicRoughnessTexture"] = texture("orm");
        pbr["roughnessFactor"] = 1;
        pbr["metallicFactor"] = 1;
        mat["occlusionTexture"] = pbr.at("metallicRoughnessTexture");
    } else if (files.contains("metallic")) {
        // Pack separate metallic (+ optional roughness/AO) into a standard glTF ORM PNG in memory.
        std::size_t total_bytes = 0;
        const auto base_dir = std::filesystem::canonical(directory);
        Image m_img, r_img, a_img;
        const auto m_raw = read_contained_file(base_dir, files.at("metallic"), total_bytes, false, false);
        if (!decode_map_rgba(m_raw, m_img)) throw std::invalid_argument("could not decode metallic map");
        bool has_r = false, has_a = false;
        if (files.contains("roughness")) {
            const auto r_raw = read_contained_file(base_dir, files.at("roughness"), total_bytes, false, false);
            has_r = decode_map_rgba(r_raw, r_img);
        }
        if (files.contains("ao")) {
            const auto a_raw = read_contained_file(base_dir, files.at("ao"), total_bytes, false, false);
            has_a = decode_map_rgba(a_raw, a_img);
        }
        std::uint32_t w = m_img.size.width, h = m_img.size.height;
        if (has_r) { w = std::max(w, r_img.size.width); h = std::max(h, r_img.size.height); }
        if (has_a) { w = std::max(w, a_img.size.width); h = std::max(h, a_img.size.height); }
        w = std::min(w, 4096u); h = std::min(h, 4096u);
        auto sample = [&](const Image& img, std::uint32_t x, std::uint32_t y, int ch) {
            const std::uint32_t sx = std::min(img.size.width - 1, static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * img.size.width) / w));
            const std::uint32_t sy = std::min(img.size.height - 1, static_cast<std::uint32_t>((static_cast<std::uint64_t>(y) * img.size.height) / h));
            return img.pixels[(static_cast<std::size_t>(sy) * img.size.width + sx) * 4 + ch];
        };
        Image orm{{w, h}, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * h * 4, 255)};
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
                orm.pixels[i + 0] = has_a ? sample(a_img, x, y, 0) : 255;
                orm.pixels[i + 1] = has_r ? sample(r_img, x, y, 1) : 184;
                orm.pixels[i + 2] = sample(m_img, x, y, 0);
                orm.pixels[i + 3] = 255;
            }
        }
        const auto uri = resource_name(asset, "frame3d-orm.png");
        asset.resources[uri] = encode(orm, ImageFormat::png);
        pbr["metallicRoughnessTexture"] = add_image_tex(uri);
        pbr["metallicFactor"] = 1;
        pbr["roughnessFactor"] = 1;
        if (has_a) mat["occlusionTexture"] = pbr.at("metallicRoughnessTexture");
    } else if (files.contains("roughness")) {
        pbr["metallicRoughnessTexture"] = texture("roughness");
        pbr["roughnessFactor"] = 1;
    }
    if (files.contains("ao") && !mat.contains("occlusionTexture")) mat["occlusionTexture"] = texture("ao");
    if (files.contains("normal")) {
        mat["normalTexture"] = texture("normal");
    } else if (files.contains("normal_dx")) {
        // Flip DirectX normal green channel (+Y down -> OpenGL +Y up).
        std::size_t total_bytes = 0;
        const auto raw = read_contained_file(std::filesystem::canonical(directory), files.at("normal_dx"), total_bytes, false, false);
        Image nimg;
        if (!decode_map_rgba(raw, nimg)) throw std::invalid_argument("could not decode DirectX normal map");
        for (std::size_t i = 1; i < nimg.pixels.size(); i += 4) nimg.pixels[i] = static_cast<std::uint8_t>(255 - nimg.pixels[i]);
        const auto uri = resource_name(asset, "frame3d-normal-gl.png");
        asset.resources[uri] = encode(nimg, ImageFormat::png);
        mat["normalTexture"] = add_image_tex(uri);
    }
    if (files.contains("emissive")) {
        mat["emissiveTexture"] = texture("emissive");
        mat["emissiveFactor"] = {1, 1, 1};
    }
    mat["pbrMetallicRoughness"] = std::move(pbr);
    doc["materials"].push_back(std::move(mat));
    if (uses_webp) doc["extensionsUsed"] = json::array({"EXT_texture_webp"});
    return doc;
}

// Extract only the material library. Keep embedded image buffer views intact.
json library(AssetData& asset, std::filesystem::path& discovered_height) {
    if (asset.bytes.empty()) return texture_set(asset, asset.path, discovered_height);
    cgltf_options opts{};
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&opts, asset.bytes.data(), asset.bytes.size(), &parsed) != cgltf_result_success)
        throw std::runtime_error("cannot read material library");
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    auto source = json::parse(data->json, data->json + data->json_size);
    json doc;
    for (auto key : {"asset", "materials", "textures", "samplers", "images", "extensionsUsed", "extensionsRequired"})
        if (source.contains(key)) doc[key] = std::move(source[key]);
    if (doc.contains("images")) {
        for (auto& image : doc.at("images")) {
            if (!image.contains("bufferView")) continue;
            const auto idx = image.at("bufferView").get<std::size_t>();
            const auto& view = source.at("bufferViews").at(idx);
            const auto buf = view.at("buffer").get<std::size_t>();
            auto buffer = source.at("buffers").at(buf);
            if (!buffer.contains("uri")) {
                if (buf || !data->bin) throw std::runtime_error("missing embedded material buffer");
                const auto uri = resource_name(asset, "material-images.bin");
                const auto* begin = static_cast<const std::uint8_t*>(data->bin);
                asset.resources[uri].assign(begin, begin + data->bin_size);
                buffer["uri"] = uri;
            }
            if (!doc.contains("buffers")) doc["buffers"] = json::array();
            auto& buffers = doc["buffers"];
            auto it = std::find(buffers.begin(), buffers.end(), buffer);
            const auto dest = static_cast<std::size_t>(it - buffers.begin());
            if (it == buffers.end()) buffers.push_back(buffer);
            source["buffers"][buf] = std::move(buffer);
            image["bufferView"] = doc["bufferViews"].size();
            doc["bufferViews"].push_back(view);
            doc["bufferViews"].back()["buffer"] = dest;
        }
    }
    return doc;
}

struct Height {
    int w = 0, h = 0;
    std::unique_ptr<unsigned char, decltype(&stbi_image_free)> pixels{nullptr, stbi_image_free};

    explicit Height(const std::filesystem::path& path) {
        if (path.empty()) return;
        auto raw = read_file(path, 64u << 20);
        Image img;
        if (!decode_map_rgba(raw, img)) throw std::invalid_argument("invalid height map or dimensions above 8192");
        w = static_cast<int>(img.size.width);
        h = static_cast<int>(img.size.height);
        auto* gray = static_cast<unsigned char*>(std::malloc(static_cast<std::size_t>(w) * h));
        if (!gray) throw std::bad_alloc();
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) gray[i] = img.pixels[i * 4];
        pixels.reset(gray);
    }

    // Estimate a periodic height field from a tangent-space OpenGL normal map.
    // Box-filter the slopes, then solve the least-squares gradient fit on a
    // coarse-to-fine grid. Absolute scale is unknowable, so this is opt-in.
    std::vector<float> relief;
    void integrate(std::span<const std::uint8_t> bytes) {
        const bool is_webp = bytes.size() >= 12 &&
            bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
            bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P';
        if (!is_webp) {
            int cw = 0, ch = 0, cc = 0;
            if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &cw, &ch, &cc) || cc < 3 ||
                cw < 1 || ch < 1 || cw > 8192 || ch > 8192) {
                throw std::invalid_argument("normal relief requires an RGB PNG, JPEG, or WebP up to 8192 pixels per side");
            }
        }
        Image normal;
        if (!decode_map_rgba(bytes, normal) || normal.size.width < 1 || normal.size.height < 1) {
            throw std::invalid_argument("could not decode normal map (supply a PNG, JPEG, or WebP normal map or an explicit height map)");
        }
        const int width = static_cast<int>(normal.size.width);
        const int height = static_cast<int>(normal.size.height);
        constexpr int edge = 256;
        std::vector<float3> slopes(edge*edge);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto* rgb = normal.pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
                const float z = std::max(rgb[2]-127.5f, 35.f);
                auto& s = slopes[(y*edge/height)*edge + x*edge/width];
                s += float3{(127.5f-rgb[0])/z, (rgb[1]-127.5f)/z, 1};
            }
        }
        for (int n = 8; n <= edge; n *= 2) {
            const int step = edge/n;
            std::vector<float3> grid(n*n);
            for (int y = 0; y < edge; ++y)
                for (int x = 0; x < edge; ++x)
                    grid[(y/step)*n+x/step] += slopes[y*edge+x];
            for (auto& s : grid) s *= step/std::max(s.z,1.f);
            std::vector<float> next(n*n);
            if (!relief.empty()) {
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x)
                        next[y*n+x] = relief[(y/2)*(n/2)+x/2];
            }
            relief.swap(next);
            for (int k = 0; k < 32; ++k) {
                for (int i = 0; i < n*n; ++i) {
                    const int l = i%n ? i-1 : i+n-1, r = (i+1)%n ? i+1 : i-n+1;
                    const int u = (i+n*n-n)%(n*n), d = (i+n)%(n*n);
                    const float div = (grid[r].x-grid[l].x + grid[d].y-grid[u].y)*0.5f;
                    relief[i] = (relief[l]+relief[r]+relief[u]+relief[d]-div)*0.25f;
                }
            }
        }
        auto [lo,hi] = std::minmax_element(relief.begin(), relief.end());
        const float span = std::max(*hi-*lo, 1.f), mid = (*hi+*lo)*0.5f;
        for (float& v : relief) v = (v-mid)/span;
        w = h = edge;
    }

    float sample(float u, float v) const {
        if (!w) return 0;
        const float x = (u - std::floor(u)) * w, y = (v - std::floor(v)) * h;
        const int i = static_cast<int>(x), j = static_cast<int>(y);
        auto at = [&](int a, int b) {
            const auto idx = (b%h)*w + a%w;
            return pixels ? pixels.get()[idx] / 255.f - 0.5f : relief[idx];
        };
        return std::lerp(std::lerp(at(i,j), at(i+1,j), x-i), std::lerp(at(i,j+1), at(i+1,j+1), x-i), y-j);
    }
};

// The cloth caches retain the original flat sheet topology. Sample the cubic
// B-spline limit surface so normals and the unstrained UV grid stay continuous.
namespace cloth {
#include "cloth.hpp"
constexpr int edge = 65;
constexpr int stride = 7; // three signed little-endian coordinates, one visibility byte
static_assert(sizeof(drape) == edge*edge*stride && sizeof(folds) == sizeof(drape));

float3 sample(const unsigned char* grid, float u, float v) {
    auto point = [grid](int x, int y) {
        const auto* p = grid + (std::clamp(y,0,edge-1)*edge+std::clamp(x,0,edge-1))*stride;
        const auto read = [](const unsigned char* a) {
            return static_cast<std::int16_t>(a[0] | (a[1]<<8)) / 8192.f;
        };
        return float3{read(p),read(p+2),read(p+4)};
    };
    auto spline = [](float t, auto at) {
        const float s = t*(edge-1);
        const int i = int(s);
        const float a = s-i, b = 1-a;
        return (b*b*b*at(i-1) + (4-6*a*a+3*a*a*a)*at(i) +
                (4-6*b*b+3*b*b*b)*at(i+1) + a*a*a*at(i+2))/6.f;
    };
    return spline(v,[&](int j) { return spline(u,[&](int i) { return point(i,j); }); });
}

// Store visibility separately from base colour. Only use the second UV set
// when the source has neither an AO map nor a texture using that set.
bool add_occlusion(AssetData& data, json& doc, const unsigned char* grid) {
    auto& mat = doc["materials"][0];
    if (mat.contains("occlusionTexture")) return false;
    // A material with an authored UV selection keeps both original channels.
    std::vector<const json*> pending{&mat};
    while (!pending.empty()) {
        const auto* node = pending.back();
        pending.pop_back();
        if (node->contains("texCoord") && node->at("texCoord") == 1) return false;
        for (const auto& value : *node) if (value.is_structured()) pending.push_back(&value);
    }
    Image image{{edge,edge},{}};
    image.pixels.reserve(edge*edge*4);
    for (int i=0; i<edge*edge; ++i) {
        const auto a = grid[i*stride+6];
        image.pixels.insert(image.pixels.end(),{a,a,a,255});
    }
    const auto uri = resource_name(data, "frame3d-cloth-ao.png");
    data.resources[uri] = encode(image,ImageFormat::png);
    mat["occlusionTexture"] = {{"index",doc["textures"].size()},{"texCoord",1}};
    doc["textures"].push_back({{"source",doc["images"].size()}});
    doc["images"].push_back({{"uri",uri}});
    return true;
}
} // namespace cloth

struct Vertex {
    float3 pos, normal;
    float u, v;
};

void add_surface(json& doc, std::vector<std::uint8_t>& bytes, const MaterialPreview& preview,
                 const Height& height, bool support = false, bool cloth_ao = false) {
    const auto shape = support ? MaterialShape::sphere : preview.shape;
    const bool sphere = shape == MaterialShape::sphere;
    const bool hanging = shape == MaterialShape::drape;
    const bool fabric = hanging || shape == MaterialShape::folds;
    // A tangent-space normal map already encodes the slopes of a matching
    // height field. Use the original tangent frame to avoid applying them twice.
    const bool mapped = height.w && doc["materials"][0].contains("normalTexture");
    const int nx = support ? 64 : height.w ? 384 : sphere ? 128 : fabric ? 192 : 2;
    const int ny = sphere ? nx / 2 : nx;
    const float tiles = support ? 1.f : preview.tiles;
    std::vector<std::array<float,2>> ao_uv;
    if (cloth_ao) ao_uv.reserve((nx+1)*(ny+1));
    std::vector<Vertex> vertices;
    vertices.reserve((nx+1)*(ny+1));
    std::vector<std::uint32_t> indices;
    indices.reserve(nx*ny*6);
    float3 lo{10}, hi{-10};
    for (int j = 0; j <= ny; ++j) {
        for (int i = 0; i <= nx; ++i) {
            const float u = float(i)/nx, v = float(j)/ny;
            const float x = 2*u-1, z = 2*v-1;
            float tu = .5f + (u-.5f)*tiles*(sphere ? 2 : 1), tv = .5f + (v-.5f)*tiles;
            float3 p;
            if (sphere) {
                const float a = 2*pi*(u-0.5f), b = pi*v;
                const float s = (j == 0 || j == ny) ? 0.f : std::sin(b);
                p = {s*std::sin(a), std::cos(b), s*std::cos(a)};
                // Blend relief away at both poles and the UV cut for non-integral repeats.
                const float seam = tiles*2 == std::floor(tiles*2) ? 1.f : std::min(1.f, 24*std::min(u,1-u));
                p *= support ? 1.f : 1 + height.sample(tu,tv)*preview.displacement*seam*std::min(1.f, 6*s);
            } else if (fabric) {
                p = cloth::sample(hanging ? cloth::drape : cloth::folds,u,v);
                // Preserve the rest dimensions of each fabric blank.
                tu = .5f + (u-.5f)*tiles*(hanging ? 1.25f : 2.74f);
                tv = .5f + (v-.5f)*tiles*(hanging ? 1.54f : 2.74f);
                if (cloth_ao) {
                    const auto texel = [](float t) { return (.5f+t*(cloth::edge-1))/cloth::edge; };
                    ao_uv.push_back({texel(u),texel(v)});
                }
            } else {
                p = {x, preview.displacement * height.sample(tu,tv), z};
            }
            lo = min(lo,p);
            hi = max(hi,p);
            vertices.push_back({p, {}, tu, tv});
            if (i && j) {
                const auto k = static_cast<std::uint32_t>(vertices.size()-1);
                const auto prev = k-nx-1;
                if (!sphere || j > 1) indices.insert(indices.end(), {prev-1, k-1, prev});
                if (!sphere || j < ny) indices.insert(indices.end(), {prev, k-1, k});
            }
        }
    }
    for (int j = 0; j <= ny; ++j) {
        for (int i = 0; i <= nx; ++i) {
            auto& v = vertices[j*(nx+1)+i];
            if (mapped && shape == MaterialShape::table) {
                v.normal = {0,1,0};
                continue;
            }
            if (sphere && (mapped || !height.w || support || !j || j == ny)) {
                v.normal = normalize(v.pos);
                continue;
            }
            auto at = [&](int a, int b) {
                if (sphere) a = (a+nx)%nx;
                return vertices[std::clamp(b,0,ny)*(nx+1) + std::clamp(a,0,nx)].pos;
            };
            v.normal = normalize(cross(at(i,j+1)-at(i,j-1), at(i+1,j)-at(i-1,j)));
        }
    }
    auto append = [&](const auto& items) {
        const auto* begin = reinterpret_cast<const std::uint8_t*>(items.data());
        const auto length = items.size()*sizeof(items.front());
        const auto idx = doc["bufferViews"].size();
        doc["bufferViews"].push_back({{"buffer", doc["buffers"].size()},
                                      {"byteOffset",bytes.size()}, {"byteLength",length}});
        bytes.insert(bytes.end(), begin, begin+length);
        return idx;
    };
    // Write tightly-packed separate attribute bufferViews (no byteStride).
    // Filament's gltfio sizes strided POSITION buffers to (count-1)*stride+12, which triggers
    // Vulkan hardware robustness bounds-zeroing on the final vertex on AMD GPUs.
    std::vector<float3> positions;
    std::vector<float3> normals;
    std::vector<std::array<float,2>> uvs;
    positions.reserve(vertices.size());
    normals.reserve(vertices.size());
    uvs.reserve(vertices.size());
    for (const auto& v : vertices) {
        positions.push_back(v.pos);
        normals.push_back(v.normal);
        uvs.push_back({v.u, v.v});
    }
    const auto pos_view = append(positions);
    const auto nrm_view = append(normals);
    const auto uv_view = append(uvs);
    const auto first = doc["accessors"].size();
    auto attribute = [&](std::size_t bv, const char* type) {
        doc["accessors"].push_back({{"bufferView",bv},{"type",type},
                                    {"componentType",5126},{"count",vertices.size()}});
    };
    attribute(pos_view,"VEC3");
    doc["accessors"].back()["min"] = {lo.x,lo.y,lo.z};
    doc["accessors"].back()["max"] = {hi.x,hi.y,hi.z};
    attribute(nrm_view,"VEC3");
    attribute(uv_view,"VEC2");
    const auto index_view = append(indices);
    doc["accessors"].push_back({{"bufferView",index_view},{"type","SCALAR"},{"componentType",5125},
                                {"count",indices.size()}});
    json attrs = {{"POSITION",first},{"NORMAL",first+1},{"TEXCOORD_0",first+2},{"TEXCOORD_1",first+2}};
    if (cloth_ao) {
        attrs["TEXCOORD_1"] = doc["accessors"].size();
        const auto ao_view = append(ao_uv);
        doc["accessors"].push_back({{"bufferView",ao_view},{"type","VEC2"},
                                    {"componentType",5126},{"count",ao_uv.size()}});
    }
    doc["meshes"][0]["primitives"].push_back({{"attributes",attrs},{"indices",first+3},{"material",support ? 1 : 0}});
}

} // namespace

void make_material_preview(AssetData& data, const MaterialPreview& preview) {
    if (preview.shape != MaterialShape::sphere && preview.shape != MaterialShape::table &&
        preview.shape != MaterialShape::drape && preview.shape != MaterialShape::folds)
        throw std::invalid_argument("invalid material shape");
    if (!std::isfinite(preview.tiles) || preview.tiles <= 0 || preview.tiles > 128 ||
        !std::isfinite(preview.displacement) || std::abs(preview.displacement) > 1)
        throw std::invalid_argument("tiles must be in (0,128] and displacement in [-1,1]");
    if ((!preview.height_map.empty() || preview.displacement != 0) && preview.shape != MaterialShape::sphere && preview.shape != MaterialShape::table)
        throw std::invalid_argument("height maps require sphere or table");
    std::filesystem::path discovered_height;
    auto doc = library(data, discovered_height);
    if (!doc.contains("materials") || preview.material_index >= doc.at("materials").size())
        throw std::invalid_argument("material index out of range");
    json material = doc.at("materials").at(preview.material_index);
    material["doubleSided"] = true;
    const bool hanging = preview.shape == MaterialShape::drape;
    const bool fabric = hanging || preview.shape == MaterialShape::folds;
    if (fabric && material.contains("extensions") && material["extensions"].contains("KHR_materials_sheen")) {
        // Narrow sheen lobes produce white spikes at grazing angles in tight folds.
        // Broaden only the preview's sheen, leaving base roughness and color intact.
        auto& sheen = material["extensions"]["KHR_materials_sheen"];
        sheen["sheenRoughnessFactor"] = std::max(0.4f, sheen.value("sheenRoughnessFactor", 0.f));
    }
    doc["materials"] = json::array({std::move(material)});
    doc["nodes"][0] = {{"mesh",0},{"name","Sample"}};
    doc["scenes"][0]["nodes"] = {0};
    doc["scene"] = 0;
    const auto uri = resource_name(data, "frame3d-swatch.bin");
    auto& bytes = data.resources[uri];
    const auto& effective_height = !preview.height_map.empty()
        ? preview.height_map
        : (preview.displacement != 0 ? discovered_height : std::filesystem::path{});
    Height height(effective_height);
    if (!height.w && preview.displacement != 0) {
        const auto& mat = doc.at("materials").at(0);
        if (!mat.contains("normalTexture")) throw std::invalid_argument("displacement needs a normal or height map");
        const auto tex_idx = mat.at("normalTexture").at("index").get<std::size_t>();
        if (!doc.contains("textures") || tex_idx >= doc.at("textures").size()) {
            throw std::invalid_argument("material normalTexture index out of range");
        }
        const auto& tex = doc.at("textures").at(tex_idx);
        std::optional<std::size_t> img_idx;
        if (tex.contains("source") && tex["source"].is_number_unsigned()) {
            img_idx = tex["source"].get<std::size_t>();
        } else if (tex.contains("extensions") && tex["extensions"].is_object() &&
                   tex["extensions"].contains("EXT_texture_webp") &&
                   tex["extensions"]["EXT_texture_webp"].is_object() &&
                   tex["extensions"]["EXT_texture_webp"].contains("source") &&
                   tex["extensions"]["EXT_texture_webp"]["source"].is_number_unsigned()) {
            img_idx = tex["extensions"]["EXT_texture_webp"]["source"].get<std::size_t>();
        }
        if (!img_idx || !doc.contains("images") || *img_idx >= doc.at("images").size()) {
            throw std::invalid_argument("normal relief requires a PNG, JPEG, or WebP normal map, or supply an explicit --height-map");
        }
        const auto& img = doc.at("images").at(*img_idx);
        if (img.contains("uri") && !img.at("uri").get<std::string>().starts_with("data:")) {
            const auto name = img.at("uri").get<std::string>();
            if (!data.resources.contains(name)) {
                std::size_t size = 0;
                std::error_code ec;
                const auto base_dir = std::filesystem::is_directory(data.path, ec)
                    ? std::filesystem::canonical(data.path)
                    : std::filesystem::canonical(data.path.parent_path());
                data.resources[name] = read_contained_file(base_dir, name, size, true);
            }
            height.integrate(data.resources.at(name));
        } else if (img.contains("bufferView")) {
            const auto& view = doc.at("bufferViews").at(img.at("bufferView").get<std::size_t>());
            const auto& buf = doc.at("buffers").at(view.at("buffer").get<std::size_t>());
            const auto& bytes_in = data.resources.at(buf.at("uri").get<std::string>());
            const auto offset = view.value("byteOffset",std::size_t{0}), len = view.at("byteLength").get<std::size_t>();
            if (offset > bytes_in.size() || len > bytes_in.size()-offset) throw std::invalid_argument("invalid image span");
            height.integrate({bytes_in.data()+offset,len});
        } else throw std::invalid_argument("use a separate height map with data URI normals");
    }
    const bool cloth_ao = fabric &&
        cloth::add_occlusion(data,doc,hanging ? cloth::drape : cloth::folds);
    add_surface(doc, bytes, preview, height, false, cloth_ao);
    if (preview.shape == MaterialShape::drape) {
        doc["materials"].push_back({{"name","Support"},{"pbrMetallicRoughness",{
            {"baseColorFactor",{0.022,0.023,0.026,1}},{"metallicFactor",0},{"roughnessFactor",0.85}}}});
        add_surface(doc, bytes, preview, height, true);
    }
    doc["buffers"].push_back({{"uri",uri},{"byteLength",bytes.size()}});
    // Discard external mesh buffers that are no longer part of the preview.
    std::erase_if(data.resources, [&](const auto& entry) {
        for (auto key : {"buffers","images"}) {
            if (doc.contains(key)) for (const auto& item : doc.at(key))
                if (item.contains("uri") && item.at("uri") == entry.first) return false;
        }
        return true;
    });
    const auto text = doc.dump();
    if (text.size() > max_file_bytes) throw std::runtime_error("material definition too large");
    data.bytes.assign(text.begin(), text.end());
}

} // namespace frame3d::detail
