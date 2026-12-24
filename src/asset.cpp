#include "detail.hpp"
#include "importers/importer.hpp"

#include <cgltf.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace frame3d {

namespace {
thread_local std::vector<std::filesystem::path>* g_dep_recorder = nullptr;

struct DependencyScope {
    std::vector<std::filesystem::path>* prev = nullptr;
    explicit DependencyScope(std::vector<std::filesystem::path>& deps) : prev(g_dep_recorder) {
        g_dep_recorder = &deps;
    }
    ~DependencyScope() { g_dep_recorder = prev; }
};

void record_dependency(const std::filesystem::path& path) {
    if (!g_dep_recorder) return;
    const auto logical = path.lexically_normal();
    if (std::find(g_dep_recorder->begin(), g_dep_recorder->end(), logical) == g_dep_recorder->end()) {
        g_dep_recorder->push_back(logical);
    }
}
} // namespace

detail::FileStamp detail::stamp_file(const std::filesystem::path& path) {
    FileStamp stamp;
    stamp.logical_path = path;
    std::error_code ec;
    const auto canon = std::filesystem::canonical(path, ec);
    if (ec) return stamp;
    stamp.canonical_path = canon;
#if !defined(_WIN32)
    struct stat st{};
    if (::stat(canon.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return stamp;
    stamp.exists = true;
    stamp.dev = static_cast<std::uint64_t>(st.st_dev);
    stamp.ino = static_cast<std::uint64_t>(st.st_ino);
    stamp.size = static_cast<std::uintmax_t>(st.st_size);
#if defined(__APPLE__)
    stamp.mtime_sec = static_cast<std::int64_t>(st.st_mtimespec.tv_sec);
    stamp.mtime_nsec = static_cast<std::int64_t>(st.st_mtimespec.tv_nsec);
#else
    stamp.mtime_sec = static_cast<std::int64_t>(st.st_mtim.tv_sec);
    stamp.mtime_nsec = static_cast<std::int64_t>(st.st_mtim.tv_nsec);
#endif
    return stamp;
#else
    if (!std::filesystem::is_regular_file(canon, ec) || ec) return stamp;
    const auto sz = std::filesystem::file_size(canon, ec);
    if (ec) return stamp;
    const auto mt = std::filesystem::last_write_time(canon, ec);
    if (ec) return stamp;
    stamp.exists = true;
    stamp.size = sz;
    stamp.mtime_nsec = static_cast<std::int64_t>(mt.time_since_epoch().count());
    return stamp;
#endif
}

std::string detail::decode_json_string(std::string_view raw) {
    if (raw.find('\\') == std::string_view::npos) return std::string(raw);
    auto append_utf8 = [](std::string& out, std::uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    };
    auto hex4 = [&](std::size_t pos, std::uint32_t& out) -> bool {
        if (pos + 4 > raw.size()) return false;
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const char c = raw[pos + k];
            std::uint32_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = static_cast<std::uint32_t>(c - 'A' + 10);
            else return false;
            v = (v << 4) | d;
        }
        out = v;
        return true;
    };
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '\\' || i + 1 >= raw.size()) {
            out.push_back(raw[i]);
            continue;
        }
        const char esc = raw[++i];
        switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!hex4(i + 1, cp)) {
                    out.push_back('\\');
                    out.push_back('u');
                    break;
                }
                i += 4;
                if (cp >= 0xD800u && cp <= 0xDBFFu && i + 6 < raw.size() &&
                    raw[i + 1] == '\\' && raw[i + 2] == 'u') {
                    std::uint32_t lo = 0;
                    if (hex4(i + 3, lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                        i += 6;
                    }
                }
                append_utf8(out, cp);
                break;
            }
            default:
                out.push_back('\\');
                out.push_back(esc);
                break;
        }
    }
    return out;
}

std::vector<std::uint8_t> detail::read_file(const std::filesystem::path& path, std::size_t max_bytes) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        throw std::runtime_error("cannot open regular file " + path.string());
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > max_bytes || size > std::numeric_limits<std::uint32_t>::max()) {
        throw std::runtime_error("unsupported file size for " + path.string());
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open " + path.string());
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        input.gcount() != static_cast<std::streamsize>(size)) {
        throw std::runtime_error("cannot read " + path.string());
    }
    record_dependency(path);
    return bytes;
}

namespace {

constexpr std::size_t max_external_resources = 2048;
constexpr std::size_t max_node_depth = 512;
constexpr std::uint32_t max_texture_edge = 16384;
constexpr std::uint64_t max_texture_pixels = 16384ull * 8192ull; // allows full 8K×8K (67.1M) & 16K×8K maps
constexpr std::size_t max_total_vertices = 20'000'000;
constexpr std::size_t max_total_indices = 60'000'000;

template<typename T>
std::vector<NamedItem> list(const T* items, std::size_t count) {
    std::vector<NamedItem> result;
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        result.push_back({i, items[i].name ? detail::decode_json_string(items[i].name) : std::string{}});
    }
    return result;
}

bool is_within(const std::filesystem::path& base, const std::filesystem::path& candidate) {
    auto b = base.begin();
    auto c = candidate.begin();
    for (; b != base.end(); ++b, ++c) {
        if (c == candidate.end() || *b != *c) return false;
    }
    return c != candidate.end();
}

} // namespace

std::vector<std::uint8_t> detail::read_contained_file(
    const std::filesystem::path& base_dir, std::string_view uri, std::size_t& total_bytes,
    bool decode_percent, bool normalize_backslashes) {
    std::string decoded(uri);
    if (decode_percent) decoded.resize(cgltf_decode_uri(decoded.data()));
    if (decoded.empty() || decoded.front() == '/' || decoded.front() == '\\' ||
        decoded.find(':') != std::string::npos || decoded.find('\0') != std::string::npos) {
        throw std::runtime_error("expected a relative local resource URI, got " + std::string(uri));
    }
    if (normalize_backslashes) {
        std::replace(decoded.begin(), decoded.end(), '\\', '/');
    } else if (decoded.find('\\') != std::string::npos) {
        throw std::runtime_error("expected a relative local resource URI, got " + std::string(uri));
    }
    const std::filesystem::path rel = detail::path_from_utf8(decoded);
    if (rel.has_root_path() || rel.is_absolute()) {
        throw std::runtime_error("expected a relative local resource URI, got " + std::string(uri));
    }
    for (const auto& part : rel) {
        if (part == "..") {
            throw std::runtime_error("resource URI cannot traverse outside the model directory: " + std::string(uri));
        }
    }
    std::error_code ec;
    const auto logical = base_dir / rel;
    const auto resolved = std::filesystem::canonical(logical, ec);
    if (ec) {
        throw std::runtime_error("cannot resolve resource " + std::string(uri));
    }
    if (!is_within(base_dir, resolved)) {
        throw std::runtime_error("resource escapes the model directory: " + std::string(uri));
    }
    if (total_bytes >= detail::max_asset_resource_bytes) {
        throw std::runtime_error("external resources exceed maximum allowed size");
    }
    const auto remaining = std::min(detail::max_file_bytes, detail::max_asset_resource_bytes - total_bytes);
    record_dependency(logical);
    auto bytes = detail::read_file(resolved, remaining);
    total_bytes += bytes.size();
    return bytes;
}

namespace {

std::uint16_t read_be16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[offset]) << 8) | bytes[offset + 1]);
}

std::uint32_t read_be32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) |
           static_cast<std::uint32_t>(bytes[offset + 3]);
}

std::uint16_t read_le16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset] | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::uint32_t read_le24(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16);
}

std::uint32_t read_le32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

void check_dimensions(std::uint32_t width, std::uint32_t height, std::string_view label) {
    if (width == 0 || height == 0 || width > max_texture_edge || height > max_texture_edge ||
        static_cast<std::uint64_t>(width) * height > max_texture_pixels) {
        throw std::runtime_error("unsupported texture dimensions in " + std::string(label));
    }
}

struct ImageProbe {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string mime_type;
};

ImageProbe validate_image_header(std::span<const std::uint8_t> bytes, std::string_view label) {
    constexpr std::array<std::uint8_t, 8> png_magic{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (bytes.size() >= 24 && std::equal(png_magic.begin(), png_magic.end(), bytes.begin()) &&
        bytes[12] == 'I' && bytes[13] == 'H' && bytes[14] == 'D' && bytes[15] == 'R') {
        const auto w = read_be32(bytes, 16);
        const auto h = read_be32(bytes, 20);
        check_dimensions(w, h, label);
        return {w, h, "image/png"};
    }
    if (bytes.size() >= 4 && bytes[0] == 0xff && bytes[1] == 0xd8) {
        std::size_t pos = 2;
        while (pos + 1 < bytes.size()) {
            while (pos < bytes.size() && bytes[pos] != 0xff) ++pos;
            while (pos < bytes.size() && bytes[pos] == 0xff) ++pos;
            if (pos >= bytes.size()) break;
            const std::uint8_t marker = bytes[pos++];
            if (marker == 0xd9 || marker == 0xda) break;
            if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) continue;
            if (pos + 2 > bytes.size()) break;
            const std::size_t length = read_be16(bytes, pos);
            if (length < 2 || pos + length > bytes.size()) break;
            const bool is_sof = (marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7) ||
                                (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf);
            if (is_sof && length >= 7) {
                const auto w = read_be16(bytes, pos + 5);
                const auto h = read_be16(bytes, pos + 3);
                check_dimensions(w, h, label);
                return {w, h, "image/jpeg"};
            }
            pos += length;
        }
        return {0, 0, "image/jpeg"};
    }
    constexpr std::array<std::uint8_t, 12> ktx2_magic{
        0xab, 'K', 'T', 'X', ' ', '2', '0', 0xbb, 0x0d, 0x0a, 0x1a, 0x0a};
    if (bytes.size() >= 28 && std::equal(ktx2_magic.begin(), ktx2_magic.end(), bytes.begin())) {
        const auto width = read_le32(bytes, 20);
        const auto height = std::max<std::uint32_t>(1, read_le32(bytes, 24));
        check_dimensions(width, height, label);
        return {width, height, "image/ktx2"};
    }
    if (bytes.size() >= 30 && bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
        bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
        if (bytes[12] == 'V' && bytes[13] == 'P' && bytes[14] == '8' && bytes[15] == 'X') {
            const auto w = 1 + read_le24(bytes, 24);
            const auto h = 1 + read_le24(bytes, 27);
            check_dimensions(w, h, label);
            return {w, h, "image/webp"};
        }
        if (bytes[12] == 'V' && bytes[13] == 'P' && bytes[14] == '8' && bytes[15] == ' ') {
            const auto w = read_le16(bytes, 26) & 0x3fffu;
            const auto h = read_le16(bytes, 28) & 0x3fffu;
            check_dimensions(w, h, label);
            return {w, h, "image/webp"};
        }
        if (bytes[12] == 'V' && bytes[13] == 'P' && bytes[14] == '8' && bytes[15] == 'L') {
            const auto bits = read_le32(bytes, 21);
            const auto w = (bits & 0x3fffu) + 1;
            const auto h = ((bits >> 14) & 0x3fffu) + 1;
            check_dimensions(w, h, label);
            return {w, h, "image/webp"};
        }
    }
    return {};
}

std::vector<std::uint8_t> decode_data_uri_prefix(std::string_view uri, std::size_t max_decoded_bytes) {
    const auto comma = uri.find(',');
    if (comma == std::string_view::npos) return {};
    const auto header = uri.substr(0, comma);
    if (header.find(";base64") == std::string_view::npos) return {};
    const auto payload = uri.substr(comma + 1);

    auto b64_val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };

    std::vector<std::uint8_t> out;
    out.reserve(std::min<std::size_t>(max_decoded_bytes, (payload.size() * 3) / 4 + 4));
    std::uint32_t acc = 0;
    int bits = 0;
    for (unsigned char ch : payload) {
        if (ch == '=') break;
        const int v = b64_val(ch);
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((acc >> bits) & 0xffu));
            if (out.size() >= max_decoded_bytes) break;
        }
    }
    return out;
}

void validate_node_graph(const cgltf_data& data) {
    // Post-order DFS with memoized subtree heights: catches cycles in any component
    // and enforces max_node_depth regardless of node storage order (parent-first or child-first).
    std::vector<std::uint8_t> state(data.nodes_count, 0);
    std::vector<std::size_t> height(data.nodes_count, 0);
    std::vector<std::pair<std::size_t, std::size_t>> stack;
    for (std::size_t root = 0; root < data.nodes_count; ++root) {
        if (state[root] != 0) continue;
        state[root] = 1;
        stack.push_back({root, 0});
        while (!stack.empty()) {
            if (stack.size() > max_node_depth) {
                throw std::runtime_error("glTF node hierarchy exceeds maximum nesting depth");
            }
            auto& [node_index, child_cursor] = stack.back();
            const auto& node = data.nodes[node_index];
            if (child_cursor < node.children_count) {
                const auto* child = node.children[child_cursor++];
                const auto child_index = static_cast<std::size_t>(child - data.nodes);
                if (child_index >= data.nodes_count) {
                    throw std::runtime_error("glTF node child reference is out of range");
                }
                if (state[child_index] == 1) {
                    throw std::runtime_error("glTF node hierarchy contains a cycle");
                }
                if (state[child_index] == 0) {
                    state[child_index] = 1;
                    stack.push_back({child_index, 0});
                } else if (stack.size() + height[child_index] > max_node_depth) {
                    throw std::runtime_error("glTF node hierarchy exceeds maximum nesting depth");
                }
            } else {
                std::size_t h = 1;
                for (std::size_t c = 0; c < node.children_count; ++c) {
                    const auto child_index = static_cast<std::size_t>(node.children[c] - data.nodes);
                    h = std::max(h, 1 + height[child_index]);
                }
                if (h > max_node_depth) {
                    throw std::runtime_error("glTF node hierarchy exceeds maximum nesting depth");
                }
                height[node_index] = h;
                state[node_index] = 2;
                stack.pop_back();
            }
        }
    }
}

using Mat4 = std::array<double, 16>; // column-major

Mat4 mat4_identity() {
    return {1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1};
}

Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += a[k * 4 + row] * b[col * 4 + k];
            r[col * 4 + row] = s;
        }
    }
    return r;
}

Mat4 node_local_matrix(const cgltf_node& node) {
    if (node.has_matrix) {
        Mat4 m{};
        for (int i = 0; i < 16; ++i) m[i] = static_cast<double>(node.matrix[i]);
        return m;
    }
    const double tx = node.has_translation ? node.translation[0] : 0.0;
    const double ty = node.has_translation ? node.translation[1] : 0.0;
    const double tz = node.has_translation ? node.translation[2] : 0.0;
    const double sx = node.has_scale ? node.scale[0] : 1.0;
    const double sy = node.has_scale ? node.scale[1] : 1.0;
    const double sz = node.has_scale ? node.scale[2] : 1.0;
    double qx = node.has_rotation ? node.rotation[0] : 0.0;
    double qy = node.has_rotation ? node.rotation[1] : 0.0;
    double qz = node.has_rotation ? node.rotation[2] : 0.0;
    double qw = node.has_rotation ? node.rotation[3] : 1.0;
    const double qlen = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (qlen > 1e-12) { qx /= qlen; qy /= qlen; qz /= qlen; qw /= qlen; }
    else { qx = qy = qz = 0.0; qw = 1.0; }

    const double xx = qx * qx, yy = qy * qy, zz = qz * qz;
    const double xy = qx * qy, xz = qx * qz, yz = qy * qz;
    const double wx = qw * qx, wy = qw * qy, wz = qw * qz;

    return {
        (1.0 - 2.0 * (yy + zz)) * sx, (2.0 * (xy + wz)) * sx,       (2.0 * (xz - wy)) * sx,       0.0,
        (2.0 * (xy - wz)) * sy,       (1.0 - 2.0 * (xx + zz)) * sy, (2.0 * (yz + wx)) * sy,       0.0,
        (2.0 * (xz + wy)) * sz,       (2.0 * (yz - wx)) * sz,       (1.0 - 2.0 * (xx + yy)) * sz, 0.0,
        tx,                            ty,                            tz,                           1.0,
    };
}

std::optional<Bounds> compute_cpu_bounds(const cgltf_data& data, std::optional<std::size_t> default_scene) {
    struct LocalBox {
        bool valid = false;
        Vec3 min = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        Vec3 max = {-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    };
    std::vector<LocalBox> mesh_boxes(data.meshes_count);
    for (std::size_t m = 0; m < data.meshes_count; ++m) {
        auto& box = mesh_boxes[m];
        const auto& mesh = data.meshes[m];
        for (std::size_t p = 0; p < mesh.primitives_count; ++p) {
            const auto& prim = mesh.primitives[p];
            for (std::size_t a = 0; a < prim.attributes_count; ++a) {
                if (prim.attributes[a].type != cgltf_attribute_type_position) continue;
                const auto* acc = prim.attributes[a].data;
                if (!acc || acc->count == 0) continue;
                if (acc->has_min && acc->has_max) {
                    bool ok = true;
                    for (int k = 0; k < 3; ++k) {
                        if (!std::isfinite(acc->min[k]) || !std::isfinite(acc->max[k])) ok = false;
                    }
                    if (ok) {
                        for (int k = 0; k < 3; ++k) {
                            box.min[k] = std::min(box.min[k], static_cast<double>(acc->min[k]));
                            box.max[k] = std::max(box.max[k], static_cast<double>(acc->max[k]));
                        }
                        box.valid = true;
                    }
                } else if (!prim.has_draco_mesh_compression && acc->buffer_view && acc->buffer_view->buffer &&
                           acc->buffer_view->buffer->data) {
                    float v[3]{};
                    for (std::size_t i = 0; i < acc->count; ++i) {
                        if (!cgltf_accessor_read_float(acc, i, v, 3)) continue;
                        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) continue;
                        for (int k = 0; k < 3; ++k) {
                            box.min[k] = std::min(box.min[k], static_cast<double>(v[k]));
                            box.max[k] = std::max(box.max[k], static_cast<double>(v[k]));
                        }
                        box.valid = true;
                    }
                }
            }
        }
    }

    std::vector<std::pair<const cgltf_node*, Mat4>> stack;
    if (default_scene && *default_scene < data.scenes_count) {
        const auto& sc = data.scenes[*default_scene];
        for (std::size_t i = 0; i < sc.nodes_count; ++i) {
            if (sc.nodes[i]) stack.push_back({sc.nodes[i], mat4_identity()});
        }
    } else {
        for (std::size_t i = 0; i < data.nodes_count; ++i) {
            if (!data.nodes[i].parent) stack.push_back({&data.nodes[i], mat4_identity()});
        }
    }

    Vec3 wmin{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    Vec3 wmax{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    bool any = false;

    while (!stack.empty()) {
        const auto [node, parent_mat] = stack.back();
        stack.pop_back();
        const Mat4 world = mat4_mul(parent_mat, node_local_matrix(*node));
        if (node->mesh) {
            const auto mesh_idx = static_cast<std::size_t>(node->mesh - data.meshes);
            if (mesh_idx < mesh_boxes.size() && mesh_boxes[mesh_idx].valid) {
                const auto& lb = mesh_boxes[mesh_idx];
                for (int sx = 0; sx < 2; ++sx) {
                    for (int sy = 0; sy < 2; ++sy) {
                        for (int sz = 0; sz < 2; ++sz) {
                            const double cx = sx ? lb.max[0] : lb.min[0];
                            const double cy = sy ? lb.max[1] : lb.min[1];
                            const double cz = sz ? lb.max[2] : lb.min[2];
                            const double wx = world[0] * cx + world[4] * cy + world[8] * cz + world[12];
                            const double wy = world[1] * cx + world[5] * cy + world[9] * cz + world[13];
                            const double wz = world[2] * cx + world[6] * cy + world[10] * cz + world[14];
                            if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
                            wmin[0] = std::min(wmin[0], wx);
                            wmin[1] = std::min(wmin[1], wy);
                            wmin[2] = std::min(wmin[2], wz);
                            wmax[0] = std::max(wmax[0], wx);
                            wmax[1] = std::max(wmax[1], wy);
                            wmax[2] = std::max(wmax[2], wz);
                            any = true;
                        }
                    }
                }
            }
        }
        for (std::size_t c = 0; c < node->children_count; ++c) {
            if (node->children[c]) stack.push_back({node->children[c], world});
        }
    }

    if (!any) return std::nullopt;
    Bounds b;
    b.min = wmin;
    b.max = wmax;
    for (int k = 0; k < 3; ++k) {
        b.center[k] = 0.5 * (wmin[k] + wmax[k]);
        b.size[k] = wmax[k] - wmin[k];
    }
    return b;
}

void add_resource(detail::AssetData& asset, const std::optional<std::filesystem::path>& base_dir,
                  std::size_t& total_bytes, std::string_view decoded_uri) {
    if (decoded_uri.empty() || decoded_uri.starts_with("data:") || asset.resources.contains(decoded_uri)) return;
    if (!base_dir) {
        throw std::runtime_error("in-memory glTF asset cannot reference external resource " + std::string(decoded_uri));
    }
    if (asset.resources.size() >= max_external_resources) {
        throw std::runtime_error("glTF asset references too many external resources");
    }
    auto bytes = detail::read_contained_file(*base_dir, decoded_uri, total_bytes, true, false);
    asset.resources.emplace(std::string(decoded_uri), std::move(bytes));
}

double duration(const cgltf_animation& animation) {
    double seconds = 0;
    for (std::size_t i = 0; i < animation.samplers_count; ++i) {
        const auto* input = animation.samplers[i].input;
        if (!input || input->count == 0) continue;
        float last = input->has_max ? input->max[0] : 0;
        if (!input->has_max && input->buffer_view && input->buffer_view->buffer && input->buffer_view->buffer->data) {
            cgltf_accessor_read_float(input, input->count - 1, &last, 1);
        }
        if (std::isfinite(last) && last > 0) {
            seconds = std::max(seconds, static_cast<double>(last));
        }
    }
    return seconds;
}

void populate_gltf_metadata(const cgltf_data& data, std::string_view label, std::string format_name,
                            AssetInfo& info, bool populate_textures_from_headers) {
    info.format = std::move(format_name);
    info.meshes.reserve(data.meshes_count);
    std::size_t total_vertices = 0;
    std::size_t total_indices = 0;
    std::size_t total_triangles = 0;
    std::size_t total_primitives = 0;
    for (std::size_t m = 0; m < data.meshes_count; ++m) {
        const auto& mesh = data.meshes[m];
        std::size_t mesh_verts = 0;
        std::size_t mesh_tris = 0;
        for (std::size_t p = 0; p < mesh.primitives_count; ++p) {
            const auto& prim = mesh.primitives[p];
            std::size_t prim_verts = 0;
            for (std::size_t a = 0; a < prim.attributes_count; ++a) {
                const auto& attr = prim.attributes[a];
                if (!attr.data) continue;
                if (attr.type == cgltf_attribute_type_position) prim_verts = attr.data->count;
                else if (attr.type == cgltf_attribute_type_normal) info.stats.has_normals = true;
                else if (attr.type == cgltf_attribute_type_texcoord) info.stats.has_uvs = true;
                else if (attr.type == cgltf_attribute_type_color) info.stats.has_vertex_colors = true;
            }
            if (prim.targets_count > 0) info.stats.has_morph_targets = true;
            const std::size_t idx_count = prim.indices ? prim.indices->count : prim_verts;
            if (prim_verts > max_total_vertices - total_vertices ||
                idx_count > max_total_indices - total_indices) {
                throw std::runtime_error("glTF geometry exceeds maximum supported vertex/index limit in " +
                                         std::string(label));
            }
            total_vertices += prim_verts;
            total_indices += idx_count;
            std::size_t prim_tris = 0;
            if (prim.type == cgltf_primitive_type_triangles) prim_tris = idx_count / 3;
            else if (prim.type == cgltf_primitive_type_triangle_strip ||
                     prim.type == cgltf_primitive_type_triangle_fan) {
                prim_tris = idx_count >= 3 ? idx_count - 2 : 0;
            }
            mesh_verts += prim_verts;
            mesh_tris += prim_tris;
            total_triangles += prim_tris;
            ++total_primitives;
        }
        info.meshes.push_back({{m, mesh.name ? detail::decode_json_string(mesh.name) : std::string{}}, mesh_verts, mesh_tris, mesh.primitives_count});
    }

    if (populate_textures_from_headers) {
        info.textures.reserve(data.images_count);
        for (std::size_t i = 0; i < data.images_count; ++i) {
            const auto& image = data.images[i];
            std::string mime = image.mime_type ? detail::decode_json_string(image.mime_type) : std::string{};
            info.textures.push_back({i, image.name ? detail::decode_json_string(image.name) : std::string{}, std::move(mime), 0, 0});
        }
    }

    info.scenes = list(data.scenes, data.scenes_count);
    info.nodes.reserve(data.nodes_count);
    for (std::size_t i = 0; i < data.nodes_count; ++i) {
        const auto& node = data.nodes[i];
        std::optional<std::size_t> parent;
        if (node.parent) parent = static_cast<std::size_t>(node.parent - data.nodes);
        std::optional<std::size_t> mesh_id;
        if (node.mesh) mesh_id = static_cast<std::size_t>(node.mesh - data.meshes);
        info.nodes.push_back({{i, node.name ? detail::decode_json_string(node.name) : std::string{}}, parent, mesh_id, node.mesh != nullptr});
    }
    info.materials = list(data.materials, data.materials_count);
    info.variants = list(data.variants, data.variants_count);
    if (data.scene) info.default_scene = static_cast<std::size_t>(data.scene - data.scenes);
    else if (!info.scenes.empty()) info.default_scene = 0;
    for (std::size_t i = 0; i < data.animations_count; ++i) {
        const auto& animation = data.animations[i];
        info.clips.push_back({{i, animation.name ? detail::decode_json_string(animation.name) : std::string{}}, duration(animation)});
    }
    info.extensions_used.reserve(data.extensions_used_count);
    for (std::size_t i = 0; i < data.extensions_used_count; ++i) {
        if (data.extensions_used[i]) info.extensions_used.push_back(detail::decode_json_string(data.extensions_used[i]));
    }

    info.stats.vertex_count = total_vertices;
    info.stats.triangle_count = total_triangles;
    info.stats.mesh_count = data.meshes_count;
    info.stats.primitive_count = total_primitives;
    info.stats.texture_count = data.images_count;
    info.stats.has_skins = data.skins_count > 0;
    info.stats.has_textures = data.images_count > 0;
    info.bounds = compute_cpu_bounds(data, info.default_scene);
}

std::shared_ptr<detail::AssetData> parse_gltf(std::shared_ptr<detail::AssetData> asset,
                                              const std::optional<std::filesystem::path>& base_dir,
                                              std::string_view label,
                                              std::string format_name) {
    cgltf_options options{};
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&options, asset->bytes.data(), asset->bytes.size(), &parsed) != cgltf_result_success) {
        throw std::runtime_error("invalid GLB or glTF file " + std::string(label));
    }
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    std::size_t total_resource_bytes = 0;
    for (const auto& [name, bytes] : asset->resources) {
        if (bytes.size() > detail::max_asset_resource_bytes - total_resource_bytes)
            throw std::runtime_error("asset resources exceed maximum supported size");
        total_resource_bytes += bytes.size();
    }
    std::size_t declared_buffer_bytes = 0;
    std::vector<std::vector<std::uint8_t>> decoded_data_buffers;
    for (std::size_t i = 0; i < data->buffers_count; ++i) {
        auto& buffer = data->buffers[i];
        if (buffer.size > detail::max_file_bytes ||
            buffer.size > detail::max_asset_resource_bytes - declared_buffer_bytes) {
            throw std::runtime_error("glTF buffer exceeds maximum supported size in " + std::string(label));
        }
        declared_buffer_bytes += buffer.size;
        if (!buffer.uri) continue;
        const std::string decoded_uri = detail::decode_json_string(buffer.uri);
        if (decoded_uri.starts_with("data:")) {
            if (decoded_uri != buffer.uri) {
                auto raw = decode_data_uri_prefix(decoded_uri, detail::max_file_bytes);
                if (raw.size() < buffer.size) {
                    throw std::runtime_error("truncated glTF data URI buffer in " + std::string(label));
                }
                decoded_data_buffers.push_back(std::move(raw));
                buffer.data = decoded_data_buffers.back().data();
            }
            continue;
        }
        add_resource(*asset, base_dir, total_resource_bytes, decoded_uri);
        const auto found = asset->resources.find(decoded_uri);
        if (found != asset->resources.end()) {
            if (found->second.size() < buffer.size) {
                throw std::runtime_error("truncated glTF buffer " + decoded_uri);
            }
            buffer.data = found->second.data();
        }
    }
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success ||
        cgltf_validate(data.get()) != cgltf_result_success) {
        throw std::runtime_error("invalid glTF data in " + std::string(label));
    }
    validate_node_graph(*data);

    auto& info = asset->info;
    populate_gltf_metadata(*data, label, std::move(format_name), info, false);

    info.textures.reserve(data->images_count);
    for (std::size_t i = 0; i < data->images_count; ++i) {
        const auto& image = data->images[i];
        const std::string decoded_uri = image.uri ? detail::decode_json_string(image.uri) : std::string{};
        add_resource(*asset, base_dir, total_resource_bytes, decoded_uri);
        ImageProbe probe;
        if (!decoded_uri.empty() && decoded_uri.starts_with("data:")) {
            const auto decoded = decode_data_uri_prefix(decoded_uri, 65536);
            if (!decoded.empty()) probe = validate_image_header(decoded, label);
        } else if (!decoded_uri.empty()) {
            const auto found = asset->resources.find(decoded_uri);
            if (found != asset->resources.end()) {
                probe = validate_image_header(found->second, decoded_uri);
            }
        } else if (image.buffer_view && image.buffer_view->buffer && image.buffer_view->buffer->data) {
            const auto* start = static_cast<const std::uint8_t*>(image.buffer_view->buffer->data) +
                                image.buffer_view->offset;
            probe = validate_image_header({start, image.buffer_view->size}, label);
        }
        std::string mime = image.mime_type ? detail::decode_json_string(image.mime_type) : probe.mime_type;
        if (mime.empty()) mime = probe.mime_type;
        info.textures.push_back({i, image.name ? detail::decode_json_string(image.name) : std::string{}, std::move(mime), probe.width, probe.height});
    }
    info.stats.texture_count = info.textures.size();
    info.stats.has_textures = !info.textures.empty();
    return asset;
}

std::string lowercase_extension(std::string_view label) {
    std::string ext = std::filesystem::path(label).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return ext;
}

bool looks_like_fbx(std::span<const std::uint8_t> bytes) {
    constexpr std::string_view binary_magic = "Kaydara FBX Binary  ";
    if (bytes.size() >= binary_magic.size() &&
        std::memcmp(bytes.data(), binary_magic.data(), binary_magic.size()) == 0) {
        return true;
    }
    const std::string_view head(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 256));
    return head.find("; FBX ") != std::string_view::npos;
}

bool looks_like_ply(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 4 && bytes[0] == 'p' && bytes[1] == 'l' && bytes[2] == 'y' &&
           (bytes[3] == '\n' || bytes[3] == '\r');
}

bool looks_like_glb(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 4 && bytes[0] == 'g' && bytes[1] == 'l' && bytes[2] == 'T' && bytes[3] == 'F';
}

bool looks_like_zip(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 4 && bytes[0] == 'P' && bytes[1] == 'K' &&
           ((bytes[2] == 3 && bytes[3] == 4) || (bytes[2] == 5 && bytes[3] == 6));
}

bool looks_like_usdz_zip(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 34 || bytes[0] != 'P' || bytes[1] != 'K' || bytes[2] != 3 || bytes[3] != 4) {
        return false;
    }
    const std::uint16_t name_len = read_le16(bytes, 26);
    if (name_len == 0 || 30u + name_len > bytes.size()) return false;
    std::string first_name(reinterpret_cast<const char*>(bytes.data() + 30), name_len);
    const std::string ext = lowercase_extension(first_name);
    return ext == ".usdc" || ext == ".usda" || ext == ".usd";
}

bool looks_like_usd(std::span<const std::uint8_t> bytes) {
    if (bytes.size() >= 8 && std::memcmp(bytes.data(), "PXR-USDC", 8) == 0) return true;
    const std::string_view head(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 64));
    return head.find("#usda ") != std::string_view::npos;
}

bool looks_like_stl(std::span<const std::uint8_t> bytes) {
    if (bytes.size() >= 84) {
        const std::uint32_t tri_count = read_le32(bytes, 80);
        if (tri_count > 0 && tri_count <= max_total_indices / 3) {
            const std::uint64_t expected = 84ull + static_cast<std::uint64_t>(tri_count) * 50ull;
            if (bytes.size() == expected) return true;
        }
    }
    if (bytes.size() >= 15 && std::memcmp(bytes.data(), "solid", 5) == 0 &&
        (bytes[5] == ' ' || bytes[5] == '\t' || bytes[5] == '\r' || bytes[5] == '\n')) {
        const std::string_view head(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 512));
        if (head.find("facet") != std::string_view::npos) return true;
    }
    return false;
}

bool looks_like_gltf_json(std::span<const std::uint8_t> bytes) {
    for (std::size_t i = 0; i < std::min<std::size_t>(bytes.size(), 64); ++i) {
        const unsigned char c = bytes[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        return c == '{';
    }
    return false;
}

std::shared_ptr<detail::AssetData> load_asset_bytes(
    std::shared_ptr<detail::AssetData> asset,
    const std::optional<std::filesystem::path>& base_dir,
    std::string_view label, const MaterialPreview* preview = nullptr,
    bool auto_material_preview = true) {
    const std::string ext = lowercase_extension(label);
    if (preview && ext != ".glb" && ext != ".gltf" && !asset->bytes.empty())
        throw std::invalid_argument("material preview requires glTF, GLB or a texture directory");
    if (preview && asset->bytes.empty()) {
        detail::make_material_preview(*asset, *preview);
        return parse_gltf(std::move(asset), base_dir, label, "material");
    }
    if (ext == ".stl" || (ext.empty() && looks_like_stl(asset->bytes))) {
        asset->bytes = importers::import_stl_to_glb(asset->bytes, label);
        return parse_gltf(std::move(asset), std::nullopt, label, "stl");
    }
    if (ext == ".ply" || (ext.empty() && looks_like_ply(asset->bytes))) {
        asset->bytes = importers::import_ply_to_glb(asset->bytes, label);
        return parse_gltf(std::move(asset), std::nullopt, label, "ply");
    }
    if (ext == ".obj") {
        asset->bytes = importers::import_ufbx_to_glb(asset->bytes, base_dir, label, true);
        return parse_gltf(std::move(asset), std::nullopt, label, "obj");
    }
    if (ext == ".fbx" || (ext.empty() && looks_like_fbx(asset->bytes))) {
        asset->bytes = importers::import_ufbx_to_glb(asset->bytes, base_dir, label, false);
        return parse_gltf(std::move(asset), std::nullopt, label, "fbx");
    }
#ifdef FRAME3D_HAS_USDZ
    const bool is_usdz_stream = ext == ".usdz" || (ext.empty() && looks_like_usdz_zip(asset->bytes));
    if (is_usdz_stream || ext == ".usd" || ext == ".usda" || ext == ".usdc" ||
        (ext.empty() && looks_like_usd(asset->bytes))) {
        asset->bytes = importers::import_usdz_to_glb(asset->bytes, base_dir, label);
        return parse_gltf(std::move(asset), std::nullopt, label, is_usdz_stream ? "usdz" : "usd");
    }
#endif
    if (ext == ".3mf" || (ext.empty() && looks_like_zip(asset->bytes))) {
        asset->bytes = importers::import_3mf_to_glb(asset->bytes, label);
        return parse_gltf(std::move(asset), std::nullopt, label, "3mf");
    }
    if (ext == ".glb" || ext == ".gltf" || ext.empty()) {
        std::string fmt = ext == ".gltf" ? "gltf" : (looks_like_glb(asset->bytes) ? "glb" : "gltf");
        auto parsed = parse_gltf(std::move(asset), base_dir, label, std::move(fmt));
        // A geometry-free, single-material library is unambiguous. Never replace a model by name.
        if (!preview && (!auto_material_preview || !parsed->info.meshes.empty() || parsed->info.materials.size() != 1)) return parsed;
        detail::make_material_preview(*parsed, preview ? *preview : MaterialPreview{});
        parsed->info = {};
        return parse_gltf(std::move(parsed), std::nullopt, label, "material");
    }
    throw std::runtime_error("unsupported 3D format '" + ext + "' for " + std::string(label) +
                             " (supported: .glb, .gltf, .stl, .ply, .obj, .fbx, .3mf"
#ifdef FRAME3D_HAS_USDZ
                             ", .usdz, .usd, .usda, .usdc"
#endif
                             ")");
}

} // namespace

Asset::Asset(std::shared_ptr<const detail::AssetData> data) : data_(std::move(data)) {}

Asset Asset::load(const std::filesystem::path& path) {
    auto asset = std::make_shared<detail::AssetData>();
    DependencyScope dep_scope(asset->dependencies);
    asset->path = std::filesystem::absolute(path);
    asset->bytes = detail::read_file(asset->path);
    std::error_code ec;
    const auto base_dir = std::filesystem::canonical(asset->path.parent_path(), ec);
    if (ec) throw std::runtime_error("cannot resolve model directory for " + detail::path_to_utf8(path));
    return Asset(load_asset_bytes(std::move(asset), base_dir, detail::path_to_utf8(path)));
}

AssetInfo Asset::inspect(const std::filesystem::path& path) {
    auto asset = std::make_shared<detail::AssetData>();
    asset->path = std::filesystem::absolute(path);
    asset->bytes = detail::read_file(asset->path);
    std::error_code ec;
    const auto base_dir = std::filesystem::canonical(asset->path.parent_path(), ec);
    if (ec) throw std::runtime_error("cannot resolve model directory for " + detail::path_to_utf8(path));
    return load_asset_bytes(std::move(asset), base_dir, detail::path_to_utf8(path), nullptr, false)->info;
}

AssetInfo Asset::inspect_memory(std::span<const std::uint8_t> bytes, std::string_view label) {
    if (bytes.empty() || bytes.size() > detail::max_file_bytes) {
        throw std::runtime_error("unsupported in-memory asset size for " + std::string(label));
    }
    auto asset = std::make_shared<detail::AssetData>();
    asset->path = detail::path_from_utf8(label);
    asset->bytes.assign(bytes.begin(), bytes.end());
    return load_asset_bytes(std::move(asset), std::nullopt, label, nullptr, false)->info;
}

Asset Asset::load_material(const std::filesystem::path& path, const MaterialPreview& preview) {
    auto asset = std::make_shared<detail::AssetData>();
    DependencyScope dep_scope(asset->dependencies);
    asset->path = std::filesystem::absolute(path);
    const bool directory = std::filesystem::is_directory(asset->path);
    if (!directory) asset->bytes = detail::read_file(asset->path);
    const auto base = std::filesystem::canonical(directory ? asset->path : asset->path.parent_path());
    return Asset(load_asset_bytes(std::move(asset), base, detail::path_to_utf8(path), &preview));
}

Asset Asset::load_memory(std::span<const std::uint8_t> bytes, std::string_view label) {
    if (bytes.empty() || bytes.size() > detail::max_file_bytes) {
        throw std::runtime_error("unsupported in-memory asset size for " + std::string(label));
    }
    auto asset = std::make_shared<detail::AssetData>();
    asset->path = detail::path_from_utf8(label);
    asset->bytes.assign(bytes.begin(), bytes.end());
    return Asset(load_asset_bytes(std::move(asset), std::nullopt, label));
}

std::size_t detail::asset_memory_bytes(const Asset& asset) noexcept {
    if (!asset.data_) return 0;
    std::size_t total = asset.data_->bytes.size();
    for (const auto& [_, buf] : asset.data_->resources) total += buf.size();
    return total;
}

const std::vector<std::filesystem::path>& detail::asset_dependencies(const Asset& asset) noexcept {
    static const std::vector<std::filesystem::path> empty;
    return asset.data_ ? asset.data_->dependencies : empty;
}

std::vector<std::uint8_t> detail::tag_gltf_nodes_for_renderer(std::span<const std::uint8_t> bytes) {
    using nlohmann::json;
    if (bytes.empty()) return {};
    const bool is_glb = bytes.size() >= 20 && looks_like_glb(bytes) &&
                        read_le32(bytes, 4) == 2 && read_le32(bytes, 16) == 0x4E4F534Au;
    try {
        if (is_glb) {
            const std::uint32_t json_len = read_le32(bytes, 12);
            if (json_len == 0 || 20ull + json_len > bytes.size()) return {};
            json doc = json::parse(bytes.data() + 20, bytes.data() + 20 + json_len);
            if (!doc.contains("nodes") || !doc["nodes"].is_array() || doc["nodes"].empty()) return {};
            for (std::size_t i = 0; i < doc["nodes"].size(); ++i) {
                if (doc["nodes"][i].is_object()) {
                    doc["nodes"][i]["name"] = "__f3d_n_" + std::to_string(i);
                }
            }
            const std::string text = doc.dump();
            std::size_t padded_len = (text.size() + 3u) & ~std::size_t{3};
            const std::size_t tail_off = 20u + json_len;
            const std::size_t tail_len = bytes.size() - tail_off;
            const std::size_t total_len = 20u + padded_len + tail_len;
            if (total_len > std::numeric_limits<std::uint32_t>::max()) return {};
            std::vector<std::uint8_t> out;
            out.reserve(total_len);
            auto write_u32 = [&](std::uint32_t v) {
                out.push_back(static_cast<std::uint8_t>(v & 0xffu));
                out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
                out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
                out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
            };
            out.insert(out.end(), {'g', 'l', 'T', 'F'});
            write_u32(2);
            write_u32(static_cast<std::uint32_t>(total_len));
            write_u32(static_cast<std::uint32_t>(padded_len));
            out.insert(out.end(), {'J', 'S', 'O', 'N'});
            out.insert(out.end(), text.begin(), text.end());
            while (out.size() < 20u + padded_len) out.push_back(' ');
            if (tail_len > 0) out.insert(out.end(), bytes.data() + tail_off, bytes.data() + bytes.size());
            return out;
        }
        json doc = json::parse(bytes.begin(), bytes.end());
        if (!doc.contains("nodes") || !doc["nodes"].is_array() || doc["nodes"].empty()) return {};
        for (std::size_t i = 0; i < doc["nodes"].size(); ++i) {
            if (doc["nodes"][i].is_object()) {
                doc["nodes"][i]["name"] = "__f3d_n_" + std::to_string(i);
            }
        }
        const std::string text = doc.dump();
        return std::vector<std::uint8_t>(text.begin(), text.end());
    } catch (...) {
        return {};
    }
}

std::vector<std::uint8_t> Asset::to_glb() const {
    if (!data_ || data_->bytes.empty()) throw std::runtime_error("asset contains no geometry data");
    if (looks_like_glb(data_->bytes) && data_->resources.empty()) {
        return data_->bytes;
    }

    using nlohmann::json;
    cgltf_options opts{};
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&opts, data_->bytes.data(), data_->bytes.size(), &parsed) != cgltf_result_success) {
        throw std::runtime_error("cannot parse glTF JSON for GLB export");
    }
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> cg(parsed, cgltf_free);
    json doc = json::parse(cg->json, cg->json + cg->json_size);

    std::vector<std::uint8_t> bin;
    auto pad4 = [](std::vector<std::uint8_t>& buf, std::uint8_t fill) {
        while (buf.size() % 4 != 0) buf.push_back(fill);
    };
    auto append_bin = [&](std::span<const std::uint8_t> src) -> std::size_t {
        pad4(bin, 0);
        const std::size_t off = bin.size();
        bin.insert(bin.end(), src.begin(), src.end());
        return off;
    };

    // Merge all real buffers into a single GLB BIN chunk while preserving
    // EXT_meshopt_compression fallback placeholder buffers and remapping compressed ranges.
    std::vector<std::size_t> buffer_offsets;
    std::vector<bool> buffer_is_fallback;
    std::vector<std::size_t> fallback_slot;
    std::vector<json> preserved_fallbacks;
    std::vector<std::optional<std::size_t>> bv_fallback_slots;

    if (doc.contains("buffers") && doc["buffers"].is_array()) {
        const std::size_t nbuf = doc["buffers"].size();
        buffer_offsets.resize(nbuf, 0);
        buffer_is_fallback.resize(nbuf, false);
        fallback_slot.resize(nbuf, 0);

        // Per EXT_meshopt_compression, a URI-less fallback buffer may omit
        // extensions.EXT_meshopt_compression.fallback:true when EXT_meshopt_compression
        // is listed in extensionsRequired. Classify buffers from bufferView usage first.
        bool meshopt_required = false;
        if (doc.contains("extensionsRequired") && doc["extensionsRequired"].is_array()) {
            for (const auto& ext : doc["extensionsRequired"]) {
                if (ext.is_string() && ext.get<std::string>() == "EXT_meshopt_compression") {
                    meshopt_required = true;
                    break;
                }
            }
        }
        std::vector<bool> used_as_meshopt_outer(nbuf, false);
        std::vector<bool> used_as_plain_bv(nbuf, false);
        std::vector<bool> used_as_meshopt_source(nbuf, false);
        if (doc.contains("bufferViews") && doc["bufferViews"].is_array()) {
            for (const auto& bv : doc["bufferViews"]) {
                if (!bv.is_object() || !bv.contains("buffer") || !bv["buffer"].is_number_unsigned()) continue;
                const std::size_t bidx = bv["buffer"].get<std::size_t>();
                const bool has_meshopt = bv.contains("extensions") && bv["extensions"].is_object() &&
                    bv["extensions"].contains("EXT_meshopt_compression") &&
                    bv["extensions"]["EXT_meshopt_compression"].is_object();
                if (bidx < nbuf) {
                    if (has_meshopt) used_as_meshopt_outer[bidx] = true;
                    else used_as_plain_bv[bidx] = true;
                }
                if (has_meshopt) {
                    const auto& mext = bv["extensions"]["EXT_meshopt_compression"];
                    if (mext.contains("buffer") && mext["buffer"].is_number_unsigned()) {
                        const std::size_t src_idx = mext["buffer"].get<std::size_t>();
                        if (src_idx < nbuf) used_as_meshopt_source[src_idx] = true;
                    }
                }
            }
        }

        for (std::size_t i = 0; i < nbuf; ++i) {
            const auto& b = doc["buffers"][i];
            const bool explicit_fallback =
                b.contains("extensions") && b["extensions"].is_object() &&
                b["extensions"].contains("EXT_meshopt_compression") &&
                b["extensions"]["EXT_meshopt_compression"].is_object() &&
                b["extensions"]["EXT_meshopt_compression"].value("fallback", false);
            const bool implicit_fallback =
                meshopt_required && !(i == 0 && cg->bin && cg->bin_size > 0) &&
                used_as_meshopt_outer[i] && !used_as_plain_bv[i] && !used_as_meshopt_source[i];
            if (!b.contains("uri") && (explicit_fallback || implicit_fallback)) {
                buffer_is_fallback[i] = true;
                fallback_slot[i] = preserved_fallbacks.size();
                preserved_fallbacks.push_back(b);
                continue;
            }
            std::vector<std::uint8_t> buf_bytes;
            if (!b.contains("uri")) {
                if (i == 0 && cg->bin && cg->bin_size > 0) {
                    const auto* p = static_cast<const std::uint8_t*>(cg->bin);
                    buf_bytes.assign(p, p + cg->bin_size);
                } else {
                    throw std::runtime_error("missing buffer URI for GLB export at buffer " + std::to_string(i));
                }
            } else {
                const std::string uri = b.at("uri").get<std::string>();
                if (uri.starts_with("data:")) {
                    buf_bytes = decode_data_uri_prefix(uri, detail::max_file_bytes);
                } else if (auto it = data_->resources.find(uri); it != data_->resources.end()) {
                    buf_bytes = it->second;
                } else {
                    throw std::runtime_error("missing buffer resource for GLB export: " + uri);
                }
            }
            buffer_offsets[i] = append_bin(buf_bytes);
        }
        if (doc.contains("bufferViews") && doc["bufferViews"].is_array()) {
            bv_fallback_slots.resize(doc["bufferViews"].size());
            for (std::size_t vi = 0; vi < doc["bufferViews"].size(); ++vi) {
                auto& bv = doc["bufferViews"][vi];
                const std::size_t bidx = bv.at("buffer").get<std::size_t>();
                if (bidx >= nbuf) throw std::runtime_error("bufferView buffer index out of range");
                if (buffer_is_fallback[bidx]) {
                    bv_fallback_slots[vi] = fallback_slot[bidx];
                } else {
                    const std::size_t prev_off = bv.value("byteOffset", std::size_t{0});
                    bv["buffer"] = 0;
                    bv["byteOffset"] = buffer_offsets[bidx] + prev_off;
                }
                if (bv.contains("extensions") && bv["extensions"].is_object() &&
                    bv["extensions"].contains("EXT_meshopt_compression") &&
                    bv["extensions"]["EXT_meshopt_compression"].is_object()) {
                    auto& mext = bv["extensions"]["EXT_meshopt_compression"];
                    const std::size_t comp_bidx = mext.at("buffer").get<std::size_t>();
                    if (comp_bidx >= nbuf || buffer_is_fallback[comp_bidx]) {
                        throw std::runtime_error("invalid EXT_meshopt_compression compressed buffer reference");
                    }
                    const std::size_t comp_prev_off = mext.value("byteOffset", std::size_t{0});
                    mext["buffer"] = 0;
                    mext["byteOffset"] = buffer_offsets[comp_bidx] + comp_prev_off;
                }
            }
        }
    }

    // Embed external or data-URI images into bufferViews inside the BIN chunk.
    if (doc.contains("images") && doc["images"].is_array()) {
        if (!doc.contains("bufferViews")) doc["bufferViews"] = json::array();
        for (auto& img : doc["images"]) {
            if (!img.contains("uri")) continue;
            const std::string uri = img.at("uri").get<std::string>();
            std::vector<std::uint8_t> img_bytes;
            if (uri.starts_with("data:")) {
                img_bytes = decode_data_uri_prefix(uri, detail::max_file_bytes);
            } else if (auto it = data_->resources.find(uri); it != data_->resources.end()) {
                img_bytes = it->second;
            } else {
                throw std::runtime_error("missing image resource for GLB export: " + uri);
            }
            const auto probe = validate_image_header(img_bytes, uri);
            const std::size_t off = append_bin(img_bytes);
            const std::size_t bv_idx = doc["bufferViews"].size();
            doc["bufferViews"].push_back({
                {"buffer", 0},
                {"byteOffset", off},
                {"byteLength", img_bytes.size()},
            });
            img.erase("uri");
            img["bufferView"] = bv_idx;
            if (!img.contains("mimeType") || img["mimeType"].get<std::string>().empty()) {
                img["mimeType"] = probe.mime_type.empty() ? "application/octet-stream" : probe.mime_type;
            }
        }
    }

    pad4(bin, 0);
    const std::size_t fallback_base = bin.empty() ? 0 : 1;
    if (doc.contains("bufferViews") && doc["bufferViews"].is_array()) {
        for (std::size_t vi = 0; vi < bv_fallback_slots.size(); ++vi) {
            if (bv_fallback_slots[vi]) {
                doc["bufferViews"][vi]["buffer"] = fallback_base + *bv_fallback_slots[vi];
            }
        }
    }
    json out_buffers = json::array();
    if (!bin.empty()) out_buffers.push_back({{"byteLength", bin.size()}});
    for (auto& fb : preserved_fallbacks) out_buffers.push_back(std::move(fb));
    if (!out_buffers.empty()) {
        doc["buffers"] = std::move(out_buffers);
    } else {
        doc.erase("buffers");
    }

    const std::string json_text = doc.dump();
    std::vector<std::uint8_t> manifest(json_text.begin(), json_text.end());
    pad4(manifest, ' ');

    auto write_u32 = [](std::vector<std::uint8_t>& out, std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xffu));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
        out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
        out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
    };

    const std::uint32_t total = static_cast<std::uint32_t>(
        12 + 8 + manifest.size() + (bin.empty() ? 0 : 8 + bin.size()));
    std::vector<std::uint8_t> glb;
    glb.reserve(total);
    glb.insert(glb.end(), {'g', 'l', 'T', 'F'});
    write_u32(glb, 2);
    write_u32(glb, total);
    write_u32(glb, static_cast<std::uint32_t>(manifest.size()));
    glb.insert(glb.end(), {'J', 'S', 'O', 'N'});
    glb.insert(glb.end(), manifest.begin(), manifest.end());
    if (!bin.empty()) {
        write_u32(glb, static_cast<std::uint32_t>(bin.size()));
        glb.insert(glb.end(), {'B', 'I', 'N', '\0'});
        glb.insert(glb.end(), bin.begin(), bin.end());
    }
    return glb;
}

namespace {

constexpr std::uint32_t kGlbJsonChunkType = 0x4E4F534Au; // "JSON"
constexpr std::size_t kMaxFastGlbJsonBytes = 32u * 1024u * 1024u;

std::optional<AssetInfo> try_inspect_gltf_json_chunk(
    std::span<const std::uint8_t> json_bytes, std::string_view label, std::string format_name) {
    if (json_bytes.empty() || json_bytes.size() > kMaxFastGlbJsonBytes) return std::nullopt;
    cgltf_options options{};
    options.type = cgltf_file_type_gltf;
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&options, json_bytes.data(), json_bytes.size(), &parsed) != cgltf_result_success) {
        return std::nullopt;
    }
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    validate_node_graph(*data);
    AssetInfo info;
    populate_gltf_metadata(*data, label, std::move(format_name), info, true);
    return info;
}

std::optional<AssetInfo> try_inspect_binary_stl(std::span<const std::uint8_t> bytes, std::uint64_t total_file_size) {
    if (bytes.size() < 84) return std::nullopt;
    const std::uint32_t tri_count = read_le32(bytes, 80);
    if (tri_count == 0 || tri_count > max_total_indices / 3) return std::nullopt;
    const std::uint64_t expected_size = 84ull + static_cast<std::uint64_t>(tri_count) * 50ull;
    if (total_file_size != expected_size) return std::nullopt;
    AssetInfo info;
    info.format = "stl";
    info.stats.triangle_count = tri_count;
    info.stats.vertex_count = static_cast<std::size_t>(tri_count) * 3;
    info.stats.mesh_count = 1;
    info.stats.primitive_count = 1;
    info.stats.has_normals = true;
    info.meshes.push_back({{0, "stl"}, info.stats.vertex_count, info.stats.triangle_count, 1});
    if (bytes.size() >= expected_size && expected_size <= 8u * 1024u * 1024u) {
        Vec3 bmin{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        Vec3 bmax{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
        bool any = false;
        for (std::uint32_t i = 0; i < tri_count; ++i) {
            const std::size_t base = 84u + static_cast<std::size_t>(i) * 50u + 12u; // skip face normal
            for (int v = 0; v < 3; ++v) {
                float p[3];
                std::memcpy(p, bytes.data() + base + static_cast<std::size_t>(v) * 12u, 12u);
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
                bmin[0] = std::min(bmin[0], static_cast<double>(p[0]));
                bmin[1] = std::min(bmin[1], static_cast<double>(p[1]));
                bmin[2] = std::min(bmin[2], static_cast<double>(p[2]));
                bmax[0] = std::max(bmax[0], static_cast<double>(p[0]));
                bmax[1] = std::max(bmax[1], static_cast<double>(p[1]));
                bmax[2] = std::max(bmax[2], static_cast<double>(p[2]));
                any = true;
            }
        }
        if (any) {
            Bounds b;
            b.min = bmin;
            b.max = bmax;
            for (int k = 0; k < 3; ++k) {
                b.center[k] = 0.5 * (bmin[k] + bmax[k]);
                b.size[k] = bmax[k] - bmin[k];
            }
            info.bounds = b;
        }
    }
    return info;
}

} // namespace

AssetInfo Asset::inspect_fast(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        throw std::runtime_error("cannot open regular file " + path.string());
    }
    const auto file_size = std::filesystem::file_size(path, ec);
    if (ec || file_size == 0 || file_size > detail::max_file_bytes) {
        throw std::runtime_error("unsupported file size for " + path.string());
    }
    const std::string ext = lowercase_extension(detail::path_to_utf8(path));

    if (ext == ".glb") {
        std::ifstream input(path, std::ios::binary);
        if (input) {
            std::array<std::uint8_t, 20> hdr{};
            if (input.read(reinterpret_cast<char*>(hdr.data()), 20) && input.gcount() == 20 &&
                looks_like_glb(hdr) && read_le32(hdr, 4) == 2 && read_le32(hdr, 16) == kGlbJsonChunkType) {
                const std::uint32_t json_len = read_le32(hdr, 12);
                if (json_len > 0 && json_len <= kMaxFastGlbJsonBytes &&
                    static_cast<std::uint64_t>(json_len) + 20ull <= file_size) {
                    std::vector<std::uint8_t> json_buf(json_len);
                    if (input.read(reinterpret_cast<char*>(json_buf.data()), static_cast<std::streamsize>(json_len)) &&
                        input.gcount() == static_cast<std::streamsize>(json_len)) {
                        if (auto info = try_inspect_gltf_json_chunk(json_buf, detail::path_to_utf8(path), "glb")) {
                            return *info;
                        }
                    }
                }
            }
        }
    } else if (ext == ".gltf" && file_size <= kMaxFastGlbJsonBytes) {
        auto json_buf = detail::read_file(path, kMaxFastGlbJsonBytes);
        if (auto info = try_inspect_gltf_json_chunk(json_buf, detail::path_to_utf8(path), "gltf")) {
            return *info;
        }
    } else if (ext == ".stl" && file_size >= 84) {
        std::ifstream input(path, std::ios::binary);
        if (input) {
            const std::size_t to_read = file_size <= 8u * 1024u * 1024u
                ? static_cast<std::size_t>(file_size)
                : 84u;
            std::vector<std::uint8_t> buf(to_read);
            if (input.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(to_read)) &&
                input.gcount() == static_cast<std::streamsize>(to_read)) {
                if (auto info = try_inspect_binary_stl(buf, file_size)) {
                    return *info;
                }
            }
        }
    }
    return Asset::inspect(path);
}

AssetInfo Asset::inspect_memory_fast(std::span<const std::uint8_t> bytes, std::string_view label) {
    if (bytes.empty() || bytes.size() > detail::max_file_bytes) {
        throw std::runtime_error("unsupported in-memory asset size for " + std::string(label));
    }
    if (bytes.size() >= 20 && looks_like_glb(bytes) &&
        read_le32(bytes, 4) == 2 && read_le32(bytes, 16) == kGlbJsonChunkType) {
        const std::uint32_t json_len = read_le32(bytes, 12);
        if (json_len > 0 && json_len <= kMaxFastGlbJsonBytes &&
            static_cast<std::size_t>(json_len) + 20u <= bytes.size()) {
            if (auto info = try_inspect_gltf_json_chunk(bytes.subspan(20, json_len), label, "glb")) {
                return *info;
            }
        }
    }
    const std::string ext = lowercase_extension(label);
    if ((ext == ".gltf" || (ext.empty() && looks_like_gltf_json(bytes))) && bytes.size() <= kMaxFastGlbJsonBytes) {
        if (auto info = try_inspect_gltf_json_chunk(bytes, label, "gltf")) {
            return *info;
        }
    }
    if ((ext == ".stl" || ext.empty()) && bytes.size() >= 84) {
        if (auto info = try_inspect_binary_stl(bytes, bytes.size())) {
            return *info;
        }
    }
    return Asset::inspect_memory(bytes, label);
}

const AssetInfo& Asset::info() const noexcept { return data_->info; }

std::string detail::serialize_asset_info_json(const AssetInfo& info, int indent) {
    using nlohmann::json;
    auto named_items = [](const std::vector<NamedItem>& list) {
        auto result = json::array();
        for (const auto& item : list) result.push_back({{"id", item.id}, {"name", item.name}});
        return result;
    };
    auto clips = json::array();
    for (const auto& clip : info.clips) {
        clips.push_back({{"id", clip.id}, {"name", clip.name}, {"duration_seconds", clip.duration_seconds}});
    }
    auto nodes = json::array();
    for (const auto& node : info.nodes) {
        nodes.push_back({
            {"id", node.id},
            {"name", node.name},
            {"parent", node.parent ? json(*node.parent) : json(nullptr)},
            {"mesh", node.mesh ? json(*node.mesh) : json(nullptr)},
            {"has_mesh", node.has_mesh},
        });
    }
    auto meshes = json::array();
    for (const auto& mesh : info.meshes) {
        meshes.push_back({
            {"id", mesh.id},
            {"name", mesh.name},
            {"vertex_count", mesh.vertex_count},
            {"triangle_count", mesh.triangle_count},
            {"primitive_count", mesh.primitive_count},
        });
    }
    auto textures = json::array();
    for (const auto& tex : info.textures) {
        textures.push_back({
            {"id", tex.id},
            {"name", tex.name},
            {"mime_type", tex.mime_type},
            {"width", tex.width},
            {"height", tex.height},
        });
    }
    json bounds_json = nullptr;
    if (info.bounds) {
        bounds_json = {
            {"min", info.bounds->min},
            {"max", info.bounds->max},
            {"center", info.bounds->center},
            {"size", info.bounds->size},
        };
    }
    json payload{
        {"format", info.format},
        {"bounds", std::move(bounds_json)},
        {"stats", {
            {"vertex_count", info.stats.vertex_count},
            {"triangle_count", info.stats.triangle_count},
            {"mesh_count", info.stats.mesh_count},
            {"primitive_count", info.stats.primitive_count},
            {"texture_count", info.stats.texture_count},
            {"has_skins", info.stats.has_skins},
            {"has_morph_targets", info.stats.has_morph_targets},
            {"has_uvs", info.stats.has_uvs},
            {"has_normals", info.stats.has_normals},
            {"has_vertex_colors", info.stats.has_vertex_colors},
            {"has_textures", info.stats.has_textures},
        }},
        {"scenes", named_items(info.scenes)},
        {"nodes", std::move(nodes)},
        {"meshes", std::move(meshes)},
        {"materials", named_items(info.materials)},
        {"textures", std::move(textures)},
        {"variants", named_items(info.variants)},
        {"clips", std::move(clips)},
        {"extensions_used", info.extensions_used},
        {"default_scene", info.default_scene ? json(*info.default_scene) : json(nullptr)},
    };
    return indent >= 0 ? payload.dump(indent) : payload.dump();
}

} // namespace frame3d
