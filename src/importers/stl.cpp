#include "importer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace frame3d::importers {
namespace {

constexpr std::size_t max_stl_triangles = 10'000'000;

std::uint32_t read_le32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

float read_le_f32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    const std::uint32_t bits = read_le32(bytes, offset);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool is_finite_vec3(const std::array<float, 3>& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

std::array<float, 3> compute_face_normal(const std::array<float, 3>& a,
                                         const std::array<float, 3>& b,
                                         const std::array<float, 3>& c,
                                         const std::array<float, 3>& fallback) {
    const float abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
    const float acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
    const float nx = aby * acz - abz * acy;
    const float ny = abz * acx - abx * acz;
    const float nz = abx * acy - aby * acx;
    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (std::isfinite(len) && len > 1e-12f) {
        return {nx / len, ny / len, nz / len};
    }
    if (is_finite_vec3(fallback)) {
        const float flen = std::sqrt(fallback[0] * fallback[0] + fallback[1] * fallback[1] + fallback[2] * fallback[2]);
        if (std::isfinite(flen) && flen > 1e-12f) {
            return {fallback[0] / flen, fallback[1] / flen, fallback[2] / flen};
        }
    }
    return {0.0f, 1.0f, 0.0f};
}

void push_triangle(RawPrimitive& prim,
                   const std::array<float, 3>& a,
                   const std::array<float, 3>& b,
                   const std::array<float, 3>& c,
                   const std::array<float, 3>& fallback_normal,
                   std::string_view label) {
    if (!is_finite_vec3(a) || !is_finite_vec3(b) || !is_finite_vec3(c)) {
        throw std::runtime_error("STL contains non-finite vertex coordinates in " + std::string(label));
    }
    const auto normal = compute_face_normal(a, b, c, fallback_normal);
    prim.positions.push_back(a);
    prim.positions.push_back(b);
    prim.positions.push_back(c);
    prim.normals.push_back(normal);
    prim.normals.push_back(normal);
    prim.normals.push_back(normal);
}

bool parse_binary_stl(std::span<const std::uint8_t> bytes, RawPrimitive& prim, std::string_view label) {
    if (bytes.size() < 84) return false;
    const std::uint32_t tri_count = read_le32(bytes, 80);
    const std::uint64_t expected_size = 84ull + static_cast<std::uint64_t>(tri_count) * 50ull;
    if (expected_size != bytes.size()) return false;
    if (tri_count == 0) {
        throw std::runtime_error("binary STL contains no triangles in " + std::string(label));
    }
    if (tri_count > max_stl_triangles) {
        throw std::runtime_error("STL triangle count exceeds maximum supported limit in " + std::string(label));
    }
    prim.positions.reserve(static_cast<std::size_t>(tri_count) * 3);
    prim.normals.reserve(static_cast<std::size_t>(tri_count) * 3);
    for (std::uint32_t t = 0; t < tri_count; ++t) {
        const std::size_t off = 84 + static_cast<std::size_t>(t) * 50;
        const std::array<float, 3> stored_n{
            read_le_f32(bytes, off), read_le_f32(bytes, off + 4), read_le_f32(bytes, off + 8)};
        const std::array<float, 3> v0{
            read_le_f32(bytes, off + 12), read_le_f32(bytes, off + 16), read_le_f32(bytes, off + 20)};
        const std::array<float, 3> v1{
            read_le_f32(bytes, off + 24), read_le_f32(bytes, off + 28), read_le_f32(bytes, off + 32)};
        const std::array<float, 3> v2{
            read_le_f32(bytes, off + 36), read_le_f32(bytes, off + 40), read_le_f32(bytes, off + 44)};
        push_triangle(prim, v0, v1, v2, stored_n, label);
    }
    return true;
}

std::string_view trim_left(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    return sv;
}

bool starts_with_keyword(std::string_view line, std::string_view kw) {
    if (line.size() < kw.size()) return false;
    for (std::size_t i = 0; i < kw.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(line[i])) != kw[i]) return false;
    }
    return line.size() == kw.size() || std::isspace(static_cast<unsigned char>(line[kw.size()]));
}

bool parse_three_floats(std::string_view rest, std::array<float, 3>& out) {
    std::string buf(rest);
    const char* cur = buf.c_str();
    for (int i = 0; i < 3; ++i) {
        char* end = nullptr;
        const float value = std::strtof(cur, &end);
        if (end == cur) return false;
        out[i] = value;
        cur = end;
    }
    while (*cur != '\0') {
        if (!std::isspace(static_cast<unsigned char>(*cur))) return false;
        ++cur;
    }
    return true;
}

void parse_ascii_stl(std::span<const std::uint8_t> bytes, RawPrimitive& prim, std::string_view label) {
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    bool saw_solid = false;
    std::array<float, 3> facet_normal{0.0f, 0.0f, 0.0f};
    std::vector<std::array<float, 3>> facet_verts;
    facet_verts.reserve(3);
    std::size_t tri_count = 0;

    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        pos = eol < text.size() ? eol + 1 : text.size();
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = trim_left(line);
        if (line.empty()) continue;

        if (!saw_solid) {
            if (!starts_with_keyword(line, "solid")) {
                throw std::runtime_error("invalid STL file " + std::string(label));
            }
            saw_solid = true;
            continue;
        }
        if (starts_with_keyword(line, "facet")) {
            facet_normal = {0.0f, 0.0f, 0.0f};
            auto rest = trim_left(line.substr(5));
            if (starts_with_keyword(rest, "normal")) {
                std::array<float, 3> n{};
                if (parse_three_floats(trim_left(rest.substr(6)), n)) facet_normal = n;
            }
        } else if (starts_with_keyword(line, "vertex")) {
            std::array<float, 3> v{};
            if (!parse_three_floats(trim_left(line.substr(6)), v)) {
                throw std::runtime_error("malformed ASCII STL vertex in " + std::string(label));
            }
            facet_verts.push_back(v);
        } else if (starts_with_keyword(line, "endloop") || starts_with_keyword(line, "endfacet")) {
            if (!facet_verts.empty()) {
                if (facet_verts.size() != 3) {
                    throw std::runtime_error("ASCII STL facet must have 3 vertices in " + std::string(label));
                }
                if (++tri_count > max_stl_triangles) {
                    throw std::runtime_error("STL triangle count exceeds maximum supported limit in " + std::string(label));
                }
                push_triangle(prim, facet_verts[0], facet_verts[1], facet_verts[2], facet_normal, label);
                facet_verts.clear();
            }
        }
    }

    if (!saw_solid || !facet_verts.empty() || prim.positions.empty()) {
        throw std::runtime_error("invalid or empty STL file " + std::string(label));
    }
}

} // namespace

std::vector<std::uint8_t> import_stl_to_glb(std::span<const std::uint8_t> bytes, std::string_view label) {
    if (bytes.empty()) throw std::runtime_error("empty STL file " + std::string(label));

    RawPrimitive prim;
    prim.material = 0;
    if (!parse_binary_stl(bytes, prim, label)) {
        parse_ascii_stl(bytes, prim, label);
    }

    const auto stem = std::filesystem::path(label).stem().string();
    const std::string node_name = stem.empty() ? "mesh" : stem;

    RawMaterial mat;
    mat.name = "stl_default";
    mat.base_color = {0.76f, 0.78f, 0.80f, 1.0f};
    mat.metallic = 0.0f;
    mat.roughness = 0.55f;
    mat.double_sided = true;

    RawScene scene;
    scene.name = node_name;
    scene.materials.push_back(std::move(mat));
    scene.meshes.push_back({node_name, {std::move(prim)}, {}});
    scene.nodes.push_back({node_name, 0, std::nullopt, {}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}});
    scene.roots.push_back(0);
    return build_glb(scene);
}

} // namespace frame3d::importers
