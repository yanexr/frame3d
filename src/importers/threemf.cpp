#include "importer.hpp"

#include <libdeflate.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace frame3d::importers {
namespace {

constexpr std::size_t max_zip_entries = 2048;
constexpr std::size_t max_xml_bytes = 64u * 1024 * 1024;
constexpr std::size_t max_3mf_vertices = 10'000'000;
constexpr std::size_t max_3mf_triangles = 10'000'000;
constexpr std::size_t max_3mf_nodes = 65'536;
constexpr std::size_t max_3mf_expanded_triangles = 20'000'000;
constexpr std::size_t max_3mf_component_visits = 262'144;
constexpr std::size_t max_3mf_output_bytes = 256u * 1024 * 1024;
constexpr int max_component_depth = 32;

double parse_3mf_unit_scale(std::string_view raw) {
    std::string u;
    u.reserve(raw.size());
    for (unsigned char c : raw) {
        if (!std::isspace(c)) u.push_back(static_cast<char>(std::tolower(c)));
    }
    if (u.empty() || u == "millimeter") return 0.001;
    if (u == "micron") return 1e-6;
    if (u == "centimeter") return 0.01;
    if (u == "inch") return 0.0254;
    if (u == "foot") return 0.3048;
    if (u == "meter") return 1.0;
    return 0.001; // 3MF Core Spec default is millimeter
}

std::uint16_t read_le16(std::span<const std::uint8_t> b, std::size_t off) {
    return static_cast<std::uint16_t>(b[off] | (static_cast<std::uint16_t>(b[off + 1]) << 8));
}

std::uint32_t read_le32(std::span<const std::uint8_t> b, std::size_t off) {
    return static_cast<std::uint32_t>(b[off]) |
           (static_cast<std::uint32_t>(b[off + 1]) << 8) |
           (static_cast<std::uint32_t>(b[off + 2]) << 16) |
           (static_cast<std::uint32_t>(b[off + 3]) << 24);
}

std::string normalize_zip_path(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '\\') c = '/';
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    while (!out.empty() && out.front() == '/') out.erase(out.begin());
    return out;
}

struct ZipEntry {
    std::string name;
    std::uint16_t method = 0;
    std::uint32_t comp_size = 0;
    std::uint32_t uncomp_size = 0;
    std::uint32_t local_header_offset = 0;
};

class ZipArchive {
public:
    explicit ZipArchive(std::span<const std::uint8_t> bytes) : bytes_(bytes) {
        if (bytes.size() < 22) throw std::runtime_error("truncated 3MF/ZIP archive");
        // Locate End of Central Directory (signature 0x06054b50) within last 64 KiB + 22 bytes.
        const std::size_t search_start = bytes.size() > 65557 ? bytes.size() - 65557 : 0;
        std::optional<std::size_t> eocd;
        for (std::size_t i = bytes.size() - 22; ; --i) {
            if (read_le32(bytes, i) == 0x06054b50u) {
                const std::uint16_t comment_len = read_le16(bytes, i + 20);
                if (i + 22 + comment_len == bytes.size()) {
                    eocd = i;
                    break;
                }
            }
            if (i == search_start) break;
        }
        if (!eocd) throw std::runtime_error("invalid 3MF/ZIP archive (missing EOCD)");

        const std::uint16_t total_entries = read_le16(bytes, *eocd + 10);
        const std::uint32_t cd_size = read_le32(bytes, *eocd + 12);
        const std::uint32_t cd_offset = read_le32(bytes, *eocd + 16);
        if (total_entries > max_zip_entries ||
            static_cast<std::uint64_t>(cd_offset) + cd_size > bytes.size()) {
            throw std::runtime_error("invalid 3MF/ZIP central directory");
        }

        std::size_t pos = cd_offset;
        for (std::uint16_t idx = 0; idx < total_entries; ++idx) {
            if (pos + 46 > bytes.size() || read_le32(bytes, pos) != 0x02014b50u) {
                throw std::runtime_error("corrupt 3MF/ZIP central directory entry");
            }
            ZipEntry e;
            e.method = read_le16(bytes, pos + 10);
            e.comp_size = read_le32(bytes, pos + 20);
            e.uncomp_size = read_le32(bytes, pos + 24);
            const std::uint16_t name_len = read_le16(bytes, pos + 28);
            const std::uint16_t extra_len = read_le16(bytes, pos + 30);
            const std::uint16_t comment_len = read_le16(bytes, pos + 32);
            e.local_header_offset = read_le32(bytes, pos + 42);
            if (pos + 46 + name_len + extra_len + comment_len > bytes.size()) {
                throw std::runtime_error("truncated 3MF/ZIP central directory entry");
            }
            const std::string_view raw_name(reinterpret_cast<const char*>(bytes.data() + pos + 46), name_len);
            e.name = normalize_zip_path(raw_name);
            entries_.emplace(e.name, std::move(e));
            pos += 46 + name_len + extra_len + comment_len;
        }
    }

    const std::unordered_map<std::string, ZipEntry>& entries() const noexcept { return entries_; }

    std::string read_text(const std::string& norm_path, std::size_t max_bytes = max_xml_bytes) const {
        const auto it = entries_.find(norm_path);
        if (it == entries_.end()) throw std::runtime_error("missing 3MF entry " + norm_path);
        const auto& e = it->second;
        if (e.uncomp_size > max_bytes) {
            throw std::runtime_error("3MF entry exceeds uncompressed size limit: " + norm_path);
        }
        if (static_cast<std::uint64_t>(e.local_header_offset) + 30 > bytes_.size() ||
            read_le32(bytes_, e.local_header_offset) != 0x04034b50u) {
            throw std::runtime_error("corrupt 3MF local file header for " + norm_path);
        }
        const std::uint16_t l_name = read_le16(bytes_, e.local_header_offset + 26);
        const std::uint16_t l_extra = read_le16(bytes_, e.local_header_offset + 28);
        const std::uint64_t data_off = static_cast<std::uint64_t>(e.local_header_offset) + 30 + l_name + l_extra;
        if (data_off + e.comp_size > bytes_.size()) {
            throw std::runtime_error("truncated 3MF entry data for " + norm_path);
        }
        const std::uint8_t* src = bytes_.data() + data_off;
        if (e.method == 0) {
            if (e.comp_size != e.uncomp_size) throw std::runtime_error("mismatched stored 3MF entry size");
            return std::string(reinterpret_cast<const char*>(src), e.uncomp_size);
        }
        if (e.method == 8) {
            std::string out(e.uncomp_size, '\0');
            std::unique_ptr<libdeflate_decompressor, decltype(&libdeflate_free_decompressor)> dec(
                libdeflate_alloc_decompressor(), libdeflate_free_decompressor);
            if (!dec) throw std::runtime_error("could not allocate deflate decompressor");
            std::size_t actual = 0;
            const auto rc = libdeflate_deflate_decompress(dec.get(), src, e.comp_size, out.data(), out.size(), &actual);
            if (rc != LIBDEFLATE_SUCCESS) {
                throw std::runtime_error("failed to decompress 3MF entry " + norm_path);
            }
            out.resize(actual);
            return out;
        }
        throw std::runtime_error("unsupported ZIP compression method in 3MF entry " + norm_path);
    }

private:
    std::span<const std::uint8_t> bytes_;
    std::unordered_map<std::string, ZipEntry> entries_;
};

// Lightweight zero-copy XML tag/attribute reader sufficient for 3MF Core + Materials + Production specs.
struct XmlAttr {
    std::string_view name;
    std::string_view value;
};

std::string_view local_name(std::string_view qname) {
    const auto colon = qname.find(':');
    return colon == std::string_view::npos ? qname : qname.substr(colon + 1);
}

std::optional<std::string_view> find_attr(const std::vector<XmlAttr>& attrs, std::string_view key) {
    for (const auto& a : attrs) {
        if (a.name == key || local_name(a.name) == key) return a.value;
    }
    return std::nullopt;
}

bool parse_double(std::string_view sv, double& out) {
    std::string tmp(sv);
    char* end = nullptr;
    const double v = std::strtod(tmp.c_str(), &end);
    if (end == tmp.c_str() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool parse_uint32(std::string_view sv, std::uint32_t& out) {
    if (sv.empty()) return false;
    std::string tmp(sv);
    char* end = nullptr;
    const unsigned long v = std::strtoul(tmp.c_str(), &end, 10);
    if (end == tmp.c_str() || *end != '\0' || v > std::numeric_limits<std::uint32_t>::max()) return false;
    out = static_cast<std::uint32_t>(v);
    return true;
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

std::optional<std::array<float, 4>> parse_hex_color(std::string_view hex) {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 6 && hex.size() != 8) return std::nullopt;
    auto byte = [&](std::size_t off) -> int {
        auto val = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = val(hex[off]), lo = val(hex[off + 1]);
        return (hi >= 0 && lo >= 0) ? (hi * 16 + lo) : -1;
    };
    const int r = byte(0), g = byte(2), b = byte(4);
    const int a = hex.size() == 8 ? byte(6) : 255;
    if (r < 0 || g < 0 || b < 0 || a < 0) return std::nullopt;
    return std::array<float, 4>{
        srgb_to_linear(static_cast<float>(r) / 255.0f),
        srgb_to_linear(static_cast<float>(g) / 255.0f),
        srgb_to_linear(static_cast<float>(b) / 255.0f),
        static_cast<float>(a) / 255.0f,
    };
}

// 3MF 3x4 affine matrix (row-vector convention: p' = [p.x p.y p.z 1] * M)
struct Mat34 {
    double m[12] = {1, 0, 0,  0, 1, 0,  0, 0, 1,  0, 0, 0};
};

Mat34 parse_transform(std::string_view sv) {
    Mat34 mat;
    std::string tmp(sv);
    const char* cur = tmp.c_str();
    for (int i = 0; i < 12; ++i) {
        char* end = nullptr;
        const double v = std::strtod(cur, &end);
        if (end == cur || !std::isfinite(v)) return Mat34{};
        mat.m[i] = v;
        cur = end;
    }
    return mat;
}

// Multiply local-then-parent: result(p) = parent(local(p))
Mat34 mul_mat34(const Mat34& local, const Mat34& parent) {
    Mat34 r{};
    for (int row = 0; row < 4; ++row) {
        const double lx = local.m[row * 3 + 0];
        const double ly = local.m[row * 3 + 1];
        const double lz = local.m[row * 3 + 2];
        const double lw = (row == 3) ? 1.0 : 0.0;
        for (int col = 0; col < 3; ++col) {
            r.m[row * 3 + col] =
                lx * parent.m[0 * 3 + col] +
                ly * parent.m[1 * 3 + col] +
                lz * parent.m[2 * 3 + col] +
                lw * parent.m[3 * 3 + col];
        }
    }
    return r;
}

// Convert a 3MF Z-up 3x4 row-vector affine transform (in parent_unit_scale meters)
// into a glTF Y-up column-major 4x4 matrix: M_yup = C * M_col * C^-1 where C(x,y,z) = (x,z,-y).
std::array<float, 16> mat34_to_yup_col4(const Mat34& t, double translation_scale) {
    // Column-vector 4x4 in Z-up: col j = row j of 3x3 (since p' = p * A + trans => p'^T = A^T p^T + trans^T).
    // A^T has entry (row r, col c) = t.m[c * 3 + r].
    const double a00 = t.m[0], a01 = t.m[3], a02 = t.m[6];
    const double a10 = t.m[1], a11 = t.m[4], a12 = t.m[7];
    const double a20 = t.m[2], a21 = t.m[5], a22 = t.m[8];
    const double tx = t.m[9] * translation_scale;
    const double ty = t.m[10] * translation_scale;
    const double tz = t.m[11] * translation_scale;
    // C = [1 0 0; 0 0 1; 0 -1 0], C^-1 = [1 0 0; 0 0 -1; 0 1 0]
    // B = C * A^T * C^-1:
    // row 0 of B: ( a00,  a02, -a01)
    // row 1 of B: ( a20,  a22, -a21)
    // row 2 of B: (-a10, -a12,  a11)
    // C * trans = (tx, tz, -ty)
    return {
        static_cast<float>( a00), static_cast<float>( a20), static_cast<float>(-a10), 0.0f,
        static_cast<float>( a02), static_cast<float>( a22), static_cast<float>(-a12), 0.0f,
        static_cast<float>(-a01), static_cast<float>(-a21), static_cast<float>( a11), 0.0f,
        static_cast<float>(  tx), static_cast<float>(  tz), static_cast<float>( -ty), 1.0f,
    };
}

std::array<float, 3> local_point_zup_to_yup(const std::array<float, 3>& p, double unit_scale) {
    return {
        static_cast<float>(static_cast<double>(p[0]) * unit_scale),
        static_cast<float>(static_cast<double>(p[2]) * unit_scale),
        static_cast<float>(-static_cast<double>(p[1]) * unit_scale),
    };
}

struct ModelTri {
    std::uint32_t v1 = 0, v2 = 0, v3 = 0;
    std::optional<std::uint32_t> pid;
    std::optional<std::uint32_t> p1;
};

struct ModelComponent {
    std::uint32_t object_id = 0;
    std::string path; // optional external .model path inside the same 3MF archive
    Mat34 transform;
};

struct ModelObject {
    std::uint32_t id = 0;
    std::string name;
    std::optional<std::uint32_t> pid;
    std::optional<std::uint32_t> pindex;
    std::vector<std::array<float, 3>> vertices;
    std::vector<ModelTri> triangles;
    std::vector<ModelComponent> components;
};

struct BuildItem {
    std::uint32_t object_id = 0;
    std::string path;
    Mat34 transform;
};

struct ModelDoc {
    double unit_scale = 0.001; // 3MF default unit is millimeter
    std::unordered_map<std::uint32_t, std::vector<std::pair<std::string, std::array<float, 4>>>> palettes;
    std::unordered_map<std::uint32_t, ModelObject> objects;
    std::vector<BuildItem> build_items;
};

ModelDoc parse_model_xml(std::string_view xml, std::string_view label,
                         std::size_t& total_verts, std::size_t& total_tris) {
    ModelDoc doc;
    std::optional<std::uint32_t> current_palette;
    std::optional<std::uint32_t> current_object;
    std::vector<XmlAttr> attrs;
    attrs.reserve(16);

    std::size_t pos = 0;
    while (pos < xml.size()) {
        const std::size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) break;
        pos = lt + 1;
        if (pos >= xml.size()) break;

        // Skip comments, processing instructions, CDATA, DOCTYPE
        if (xml[pos] == '!') {
            if (xml.substr(pos).starts_with("!--")) {
                const auto end = xml.find("-->", pos + 3);
                pos = end == std::string_view::npos ? xml.size() : end + 3;
            } else {
                const auto end = xml.find('>', pos + 1);
                pos = end == std::string_view::npos ? xml.size() : end + 1;
            }
            continue;
        }
        if (xml[pos] == '?') {
            const auto end = xml.find("?>", pos + 1);
            pos = end == std::string_view::npos ? xml.size() : end + 2;
            continue;
        }

        const bool closing = xml[pos] == '/';
        if (closing) ++pos;

        const std::size_t name_start = pos;
        while (pos < xml.size() && !std::isspace(static_cast<unsigned char>(xml[pos])) &&
               xml[pos] != '>' && xml[pos] != '/') {
            ++pos;
        }
        const std::string_view tag = local_name(xml.substr(name_start, pos - name_start));

        attrs.clear();
        bool self_closing = false;
        while (pos < xml.size()) {
            while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos]))) ++pos;
            if (pos >= xml.size()) break;
            if (xml[pos] == '>') { ++pos; break; }
            if (xml[pos] == '/') {
                self_closing = true;
                ++pos;
                if (pos < xml.size() && xml[pos] == '>') ++pos;
                break;
            }
            const std::size_t an_start = pos;
            while (pos < xml.size() && xml[pos] != '=' && !std::isspace(static_cast<unsigned char>(xml[pos])) &&
                   xml[pos] != '>' && xml[pos] != '/') {
                ++pos;
            }
            const std::string_view aname = xml.substr(an_start, pos - an_start);
            while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos]))) ++pos;
            std::string_view aval;
            if (pos < xml.size() && xml[pos] == '=') {
                ++pos;
                while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos]))) ++pos;
                if (pos < xml.size() && (xml[pos] == '"' || xml[pos] == '\'')) {
                    const char quote = xml[pos++];
                    const std::size_t av_start = pos;
                    const std::size_t av_end = xml.find(quote, av_start);
                    if (av_end == std::string_view::npos) { pos = xml.size(); break; }
                    aval = xml.substr(av_start, av_end - av_start);
                    pos = av_end + 1;
                }
            }
            if (!aname.empty()) attrs.push_back({aname, aval});
        }

        if (closing) {
            if (tag == "basematerials" || tag == "colorgroup") current_palette.reset();
            else if (tag == "object") current_object.reset();
            continue;
        }

        if (tag == "model") {
            if (auto u = find_attr(attrs, "unit")) doc.unit_scale = parse_3mf_unit_scale(*u);
        } else if (tag == "basematerials" || tag == "colorgroup") {
            std::uint32_t id = 0;
            if (auto v = find_attr(attrs, "id"); v && parse_uint32(*v, id)) {
                current_palette = id;
                doc.palettes.try_emplace(id);
            }
            if (self_closing) current_palette.reset();
        } else if ((tag == "base" || tag == "color") && current_palette) {
            std::string name;
            if (auto n = find_attr(attrs, "name")) name = std::string(*n);
            auto color_attr = find_attr(attrs, "displaycolor");
            if (!color_attr) color_attr = find_attr(attrs, "color");
            const auto rgba = (color_attr ? parse_hex_color(*color_attr) : std::nullopt)
                .value_or(std::array<float, 4>{0.76f, 0.78f, 0.80f, 1.0f});
            doc.palettes[*current_palette].emplace_back(std::move(name), rgba);
        } else if (tag == "object") {
            std::uint32_t id = 0;
            if (auto v = find_attr(attrs, "id"); v && parse_uint32(*v, id)) {
                ModelObject obj;
                obj.id = id;
                if (auto n = find_attr(attrs, "name")) obj.name = std::string(*n);
                std::uint32_t tmp = 0;
                if (auto pid = find_attr(attrs, "pid"); pid && parse_uint32(*pid, tmp)) obj.pid = tmp;
                if (auto pi = find_attr(attrs, "pindex"); pi && parse_uint32(*pi, tmp)) obj.pindex = tmp;
                doc.objects[id] = std::move(obj);
                if (!self_closing) current_object = id;
            }
        } else if (tag == "vertex" && current_object) {
            double x = 0, y = 0, z = 0;
            const auto ax = find_attr(attrs, "x");
            const auto ay = find_attr(attrs, "y");
            const auto az = find_attr(attrs, "z");
            if (!ax || !ay || !az || !parse_double(*ax, x) || !parse_double(*ay, y) || !parse_double(*az, z)) {
                throw std::runtime_error("invalid 3MF vertex coordinate in " + std::string(label));
            }
            if (++total_verts > max_3mf_vertices) {
                throw std::runtime_error("3MF vertex count exceeds maximum supported limit in " + std::string(label));
            }
            doc.objects[*current_object].vertices.push_back(
                {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
        } else if (tag == "triangle" && current_object) {
            ModelTri t;
            const auto a1 = find_attr(attrs, "v1");
            const auto a2 = find_attr(attrs, "v2");
            const auto a3 = find_attr(attrs, "v3");
            if (!a1 || !a2 || !a3 || !parse_uint32(*a1, t.v1) || !parse_uint32(*a2, t.v2) || !parse_uint32(*a3, t.v3)) {
                throw std::runtime_error("invalid 3MF triangle index in " + std::string(label));
            }
            if (++total_tris > max_3mf_triangles) {
                throw std::runtime_error("3MF triangle count exceeds maximum supported limit in " + std::string(label));
            }
            std::uint32_t tmp = 0;
            if (auto pid = find_attr(attrs, "pid"); pid && parse_uint32(*pid, tmp)) t.pid = tmp;
            if (auto p1 = find_attr(attrs, "p1"); p1 && parse_uint32(*p1, tmp)) t.p1 = tmp;
            doc.objects[*current_object].triangles.push_back(t);
        } else if (tag == "component" && current_object) {
            std::uint32_t oid = 0;
            if (auto v = find_attr(attrs, "objectid"); v && parse_uint32(*v, oid)) {
                ModelComponent comp;
                comp.object_id = oid;
                if (auto p = find_attr(attrs, "path")) comp.path = normalize_zip_path(*p);
                if (auto tr = find_attr(attrs, "transform")) comp.transform = parse_transform(*tr);
                doc.objects[*current_object].components.push_back(std::move(comp));
            }
        } else if (tag == "item") {
            std::uint32_t oid = 0;
            if (auto v = find_attr(attrs, "objectid"); v && parse_uint32(*v, oid)) {
                BuildItem item;
                item.object_id = oid;
                if (auto p = find_attr(attrs, "path")) item.path = normalize_zip_path(*p);
                if (auto tr = find_attr(attrs, "transform")) item.transform = parse_transform(*tr);
                doc.build_items.push_back(std::move(item));
            }
        }
    }
    return doc;
}

std::array<float, 3> face_normal(const std::array<float, 3>& a,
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

std::vector<std::uint8_t> import_3mf_to_glb(std::span<const std::uint8_t> bytes, std::string_view label) {
    if (bytes.empty()) throw std::runtime_error("empty 3MF file " + std::string(label));
    ZipArchive zip(bytes);

    std::string main_model;
    if (zip.entries().contains("3d/3dmodel.model")) {
        main_model = "3d/3dmodel.model";
    } else {
        for (const auto& [name, _] : zip.entries()) {
            if (name.ends_with(".model")) { main_model = name; break; }
        }
    }
    if (main_model.empty()) {
        throw std::runtime_error("3MF archive does not contain a .model file: " + std::string(label));
    }

    std::size_t total_verts = 0;
    std::size_t total_tris = 0;
    std::unordered_map<std::string, ModelDoc> docs;
    auto load_doc = [&](const std::string& path) -> const ModelDoc& {
        auto it = docs.find(path);
        if (it != docs.end()) return it->second;
        const std::string xml = zip.read_text(path);
        auto [inserted, _] = docs.emplace(path, parse_model_xml(xml, label, total_verts, total_tris));
        return inserted->second;
    };

    const ModelDoc& root_doc = load_doc(main_model);

    RawScene scene;
    const auto stem = std::filesystem::path(label).stem().string();
    scene.name = stem.empty() ? "3mf" : stem;

    // Default neutral material at index 0.
    RawMaterial default_mat;
    default_mat.name = "3mf_default";
    default_mat.base_color = {0.76f, 0.78f, 0.80f, 1.0f};
    default_mat.metallic = 0.0f;
    default_mat.roughness = 0.50f;
    default_mat.double_sided = true;
    scene.materials.push_back(default_mat);

    std::unordered_map<std::string, std::size_t> mat_cache;
    auto resolve_material = [&](const std::string& doc_path, const ModelDoc& doc,
                                std::optional<std::uint32_t> pid, std::optional<std::uint32_t> pindex) -> std::size_t {
        if (!pid) return 0;
        const auto pit = doc.palettes.find(*pid);
        if (pit == doc.palettes.end()) return 0;
        const std::uint32_t idx = pindex.value_or(0);
        if (idx >= pit->second.size()) return 0;
        const std::string key = doc_path + "#" + std::to_string(*pid) + ":" + std::to_string(idx);
        if (auto it = mat_cache.find(key); it != mat_cache.end()) return it->second;
        RawMaterial m = default_mat;
        const auto& [mname, rgba] = pit->second[idx];
        m.name = mname.empty() ? ("mat_" + std::to_string(scene.materials.size())) : mname;
        m.base_color = rgba;
        if (rgba[3] < 0.999f) m.alpha_mode = "BLEND";
        const std::size_t out_idx = scene.materials.size();
        scene.materials.push_back(std::move(m));
        mat_cache.emplace(key, out_idx);
        return out_idx;
    };

    // Build each unique (doc_path, object_id) mesh at most once and instance it across nodes.
    std::unordered_map<std::string, std::size_t> mesh_cache;
    std::size_t estimated_output_bytes = 4096;
    auto get_or_build_mesh = [&](const std::string& doc_path, const ModelDoc& doc, const ModelObject& obj) -> std::optional<std::size_t> {
        if (obj.vertices.empty() || obj.triangles.empty()) return std::nullopt;
        const std::string key = doc_path + "#" + std::to_string(obj.id);
        if (auto it = mesh_cache.find(key); it != mesh_cache.end()) return it->second;
        // 3 vertices * (12 pos + 12 normal) = 72 bytes per triangle in BIN chunk.
        const std::size_t mesh_bytes = obj.triangles.size() * 72u;
        if (mesh_bytes > max_3mf_output_bytes || estimated_output_bytes > max_3mf_output_bytes - mesh_bytes) {
            throw std::runtime_error("3MF geometry exceeds maximum output size limit in " + std::string(label));
        }
        estimated_output_bytes += mesh_bytes;
        std::unordered_map<std::size_t, RawPrimitive> by_mat;
        for (const auto& tri : obj.triangles) {
            if (tri.v1 >= obj.vertices.size() || tri.v2 >= obj.vertices.size() || tri.v3 >= obj.vertices.size()) {
                throw std::runtime_error("3MF triangle vertex index out of range in " + std::string(label));
            }
            const auto p0 = local_point_zup_to_yup(obj.vertices[tri.v1], doc.unit_scale);
            const auto p1 = local_point_zup_to_yup(obj.vertices[tri.v2], doc.unit_scale);
            const auto p2 = local_point_zup_to_yup(obj.vertices[tri.v3], doc.unit_scale);
            const auto n = face_normal(p0, p1, p2);
            const auto pid = tri.pid ? tri.pid : obj.pid;
            const auto pindex = tri.p1 ? tri.p1 : obj.pindex;
            const std::size_t mat_id = resolve_material(doc_path, doc, pid, pindex);
            auto& prim = by_mat[mat_id];
            prim.material = mat_id;
            prim.positions.push_back(p0);
            prim.positions.push_back(p1);
            prim.positions.push_back(p2);
            prim.normals.push_back(n);
            prim.normals.push_back(n);
            prim.normals.push_back(n);
        }
        RawMesh mesh;
        mesh.name = obj.name.empty() ? ("part_" + std::to_string(obj.id)) : obj.name;
        for (auto& [_, prim] : by_mat) {
            if (!prim.positions.empty()) mesh.primitives.push_back(std::move(prim));
        }
        if (mesh.primitives.empty()) return std::nullopt;
        const std::size_t mesh_idx = scene.meshes.size();
        scene.meshes.push_back(std::move(mesh));
        mesh_cache.emplace(key, mesh_idx);
        return mesh_idx;
    };

    // Pass 1: Pre-budget expanded nodes, instanced triangles, component visits, missing object refs,
    // nesting depth, and cycles with DAG memoization before allocating or recursing in Pass 2.
    struct SubtreeCost {
        std::size_t nodes = 0;
        std::size_t tris = 0;
        std::size_t visits = 0;
        int max_depth = 0;
    };
    auto checked_add_limit = [](std::size_t& dst, std::size_t delta, std::size_t limit, const char* msg) {
        if (delta > limit || dst > limit - delta) throw std::runtime_error(msg);
        dst += delta;
    };
    std::unordered_map<std::string, SubtreeCost> budget_memo;
    std::vector<std::string> active_stack;
    auto check_budget = [&](auto&& self, const std::string& doc_path, std::uint32_t obj_id, int depth) -> SubtreeCost {
        if (depth > max_component_depth) {
            throw std::runtime_error("3MF component hierarchy exceeds maximum nesting depth");
        }
        const std::string key = doc_path + "#" + std::to_string(obj_id);
        if (std::find(active_stack.begin(), active_stack.end(), key) != active_stack.end()) {
            throw std::runtime_error("3MF component hierarchy contains a cycle");
        }
        if (auto mit = budget_memo.find(key); mit != budget_memo.end()) {
            if (depth + mit->second.max_depth > max_component_depth) {
                throw std::runtime_error("3MF component hierarchy exceeds maximum nesting depth");
            }
            return mit->second;
        }
        const ModelDoc& doc = load_doc(doc_path);
        const auto oit = doc.objects.find(obj_id);
        if (oit == doc.objects.end()) {
            throw std::runtime_error("missing 3MF object id " + std::to_string(obj_id) + " in " + doc_path);
        }
        const ModelObject& obj = oit->second;
        SubtreeCost cost;
        cost.visits = 1;
        if (!obj.vertices.empty() && !obj.triangles.empty()) {
            cost.nodes = 1;
            checked_add_limit(cost.tris, obj.triangles.size(), max_3mf_expanded_triangles,
                              "3MF expanded triangle count exceeds maximum supported limit");
        }
        if (!obj.components.empty()) {
            active_stack.push_back(key);
            for (const auto& comp : obj.components) {
                const std::string target_doc = comp.path.empty() ? doc_path : comp.path;
                const SubtreeCost child = self(self, target_doc, comp.object_id, depth + 1);
                if (depth + 1 + child.max_depth > max_component_depth) {
                    throw std::runtime_error("3MF component hierarchy exceeds maximum nesting depth");
                }
                checked_add_limit(cost.nodes, child.nodes, max_3mf_nodes,
                                  "3MF expanded node count exceeds maximum supported limit");
                checked_add_limit(cost.tris, child.tris, max_3mf_expanded_triangles,
                                  "3MF expanded triangle count exceeds maximum supported limit");
                checked_add_limit(cost.visits, child.visits, max_3mf_component_visits,
                                  "3MF component traversal count exceeds maximum supported limit");
                cost.max_depth = std::max(cost.max_depth, 1 + child.max_depth);
            }
            active_stack.pop_back();
        }
        budget_memo.emplace(key, cost);
        return cost;
    };

    SubtreeCost total_cost;
    auto accumulate_root = [&](const std::string& target_doc, std::uint32_t obj_id) {
        const SubtreeCost c = check_budget(check_budget, target_doc, obj_id, 0);
        checked_add_limit(total_cost.nodes, c.nodes, max_3mf_nodes,
                          "3MF expanded node count exceeds maximum supported limit");
        checked_add_limit(total_cost.tris, c.tris, max_3mf_expanded_triangles,
                          "3MF expanded triangle count exceeds maximum supported limit");
        checked_add_limit(total_cost.visits, c.visits, max_3mf_component_visits,
                          "3MF component traversal count exceeds maximum supported limit");
    };
    if (!root_doc.build_items.empty()) {
        for (const auto& item : root_doc.build_items) {
            const std::string target_doc = item.path.empty() ? main_model : item.path;
            accumulate_root(target_doc, item.object_id);
        }
    } else {
        for (const auto& [id, _] : root_doc.objects) {
            accumulate_root(main_model, id);
        }
    }

    auto scale_transform_translation = [](Mat34 t, double s) {
        t.m[9] *= s;
        t.m[10] *= s;
        t.m[11] *= s;
        return t;
    };

    // Pass 2: Emit instanced glTF nodes with Y-up meter transforms.
    auto emit_object = [&](auto&& self, const std::string& doc_path, std::uint32_t obj_id,
                           const Mat34& world_xform_meters, int depth) -> void {
        if (depth > max_component_depth) {
            throw std::runtime_error("3MF component hierarchy exceeds maximum nesting depth");
        }
        const ModelDoc& doc = load_doc(doc_path);
        const auto oit = doc.objects.find(obj_id);
        if (oit == doc.objects.end()) {
            throw std::runtime_error("missing 3MF object id " + std::to_string(obj_id) + " in " + doc_path);
        }
        const ModelObject& obj = oit->second;

        if (const auto mesh_idx = get_or_build_mesh(doc_path, doc, obj)) {
            const std::size_t node_idx = scene.nodes.size();
            RawNode node;
            node.name = scene.meshes[*mesh_idx].name;
            node.mesh = *mesh_idx;
            node.matrix = mat34_to_yup_col4(world_xform_meters, 1.0);
            scene.nodes.push_back(std::move(node));
            scene.roots.push_back(node_idx);
        }

        for (const auto& comp : obj.components) {
            const std::string target_doc = comp.path.empty() ? doc_path : comp.path;
            const Mat34 next_xform = mul_mat34(scale_transform_translation(comp.transform, doc.unit_scale), world_xform_meters);
            self(self, target_doc, comp.object_id, next_xform, depth + 1);
        }
    };

    if (!root_doc.build_items.empty()) {
        for (const auto& item : root_doc.build_items) {
            const std::string target_doc = item.path.empty() ? main_model : item.path;
            emit_object(emit_object, target_doc, item.object_id,
                        scale_transform_translation(item.transform, root_doc.unit_scale), 0);
        }
    } else {
        for (const auto& [id, _] : root_doc.objects) {
            emit_object(emit_object, main_model, id, Mat34{}, 0);
        }
    }

    if (scene.meshes.empty()) {
        throw std::runtime_error("3MF file contains no renderable triangles: " + std::string(label));
    }
    return build_glb(scene);
}

} // namespace frame3d::importers
