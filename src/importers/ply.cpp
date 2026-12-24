#include "importer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace frame3d::importers {
namespace {

constexpr std::size_t max_ply_vertices = 10'000'000;
constexpr std::size_t max_ply_triangles = 10'000'000;
constexpr std::size_t max_ply_elements = 64;
constexpr std::size_t max_ply_properties = 128;

enum class PlyFormat { ascii, binary_le, binary_be };

enum class PlyType { i8, u8, i16, u16, i32, u32, f32, f64 };

struct PlyProperty {
    std::string name;
    bool is_list = false;
    PlyType count_type = PlyType::u8;
    PlyType value_type = PlyType::f32;
};

struct PlyElement {
    std::string name;
    std::size_t count = 0;
    std::vector<PlyProperty> properties;
};

PlyType parse_type(std::string_view token, std::string_view label) {
    if (token == "char" || token == "int8") return PlyType::i8;
    if (token == "uchar" || token == "uint8") return PlyType::u8;
    if (token == "short" || token == "int16") return PlyType::i16;
    if (token == "ushort" || token == "uint16") return PlyType::u16;
    if (token == "int" || token == "int32") return PlyType::i32;
    if (token == "uint" || token == "uint32") return PlyType::u32;
    if (token == "float" || token == "float32") return PlyType::f32;
    if (token == "double" || token == "float64") return PlyType::f64;
    throw std::runtime_error("unsupported PLY property type '" + std::string(token) + "' in " + std::string(label));
}

std::size_t type_size(PlyType t) {
    switch (t) {
        case PlyType::i8:
        case PlyType::u8: return 1;
        case PlyType::i16:
        case PlyType::u16: return 2;
        case PlyType::i32:
        case PlyType::u32:
        case PlyType::f32: return 4;
        case PlyType::f64: return 8;
    }
    return 0;
}

bool is_float_type(PlyType t) {
    return t == PlyType::f32 || t == PlyType::f64;
}

std::vector<std::string_view> split_ws(std::string_view line) {
    std::vector<std::string_view> tokens;
    std::size_t pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
        const std::size_t start = pos;
        while (pos < line.size() && !std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
        if (pos > start) tokens.push_back(line.substr(start, pos - start));
    }
    return tokens;
}

double read_binary_scalar(std::span<const std::uint8_t> bytes, std::size_t& offset,
                          PlyType type, bool big_endian, std::string_view label) {
    const std::size_t sz = type_size(type);
    if (offset + sz > bytes.size()) {
        throw std::runtime_error("truncated binary PLY data in " + std::string(label));
    }
    std::uint8_t buf[8]{};
    if (big_endian) {
        for (std::size_t i = 0; i < sz; ++i) buf[i] = bytes[offset + (sz - 1 - i)];
    } else {
        std::memcpy(buf, bytes.data() + offset, sz);
    }
    offset += sz;

    switch (type) {
        case PlyType::i8: {
            std::int8_t v = 0;
            std::memcpy(&v, buf, 1);
            return static_cast<double>(v);
        }
        case PlyType::u8: return static_cast<double>(buf[0]);
        case PlyType::i16: {
            std::int16_t v = 0;
            std::memcpy(&v, buf, 2);
            return static_cast<double>(v);
        }
        case PlyType::u16: {
            std::uint16_t v = 0;
            std::memcpy(&v, buf, 2);
            return static_cast<double>(v);
        }
        case PlyType::i32: {
            std::int32_t v = 0;
            std::memcpy(&v, buf, 4);
            return static_cast<double>(v);
        }
        case PlyType::u32: {
            std::uint32_t v = 0;
            std::memcpy(&v, buf, 4);
            return static_cast<double>(v);
        }
        case PlyType::f32: {
            float v = 0;
            std::memcpy(&v, buf, 4);
            return static_cast<double>(v);
        }
        case PlyType::f64: {
            double v = 0;
            std::memcpy(&v, buf, 8);
            return v;
        }
    }
    return 0.0;
}

double parse_ascii_number(std::string_view token, std::string_view label) {
    std::string buf(token);
    char* end = nullptr;
    const double v = std::strtod(buf.c_str(), &end);
    if (end == buf.c_str() || *end != '\0') {
        throw std::runtime_error("malformed ASCII PLY number '" + buf + "' in " + std::string(label));
    }
    return v;
}

std::string_view next_ascii_line(std::span<const std::uint8_t> bytes, std::size_t& offset) {
    while (offset < bytes.size()) {
        const std::size_t start = offset;
        while (offset < bytes.size() && bytes[offset] != '\n') ++offset;
        std::size_t end = offset;
        if (offset < bytes.size() && bytes[offset] == '\n') ++offset;
        if (end > start && bytes[end - 1] == '\r') --end;
        std::string_view line(reinterpret_cast<const char*>(bytes.data() + start), end - start);
        bool all_ws = true;
        for (char ch : line) {
            if (!std::isspace(static_cast<unsigned char>(ch))) { all_ws = false; break; }
        }
        if (!all_ws) return line;
    }
    return {};
}

std::uint8_t color_to_u8(double val, bool is_float) {
    if (!std::isfinite(val)) return 255;
    if (is_float) return static_cast<std::uint8_t>(std::lround(std::clamp(val, 0.0, 1.0) * 255.0));
    return static_cast<std::uint8_t>(std::lround(std::clamp(val, 0.0, 255.0)));
}

} // namespace

std::vector<std::uint8_t> import_ply_to_glb(std::span<const std::uint8_t> bytes, std::string_view label) {
    if (bytes.size() < 12) throw std::runtime_error("invalid PLY file " + std::string(label));

    std::size_t offset = 0;
    const auto first_line = next_ascii_line(bytes, offset);
    if (first_line != "ply") {
        throw std::runtime_error("invalid PLY header in " + std::string(label));
    }

    std::optional<PlyFormat> format;
    std::vector<PlyElement> elements;
    bool ended_header = false;

    while (offset < bytes.size()) {
        const std::size_t start = offset;
        while (offset < bytes.size() && bytes[offset] != '\n') ++offset;
        std::size_t end = offset;
        if (offset < bytes.size() && bytes[offset] == '\n') ++offset;
        if (end > start && bytes[end - 1] == '\r') --end;
        const std::string_view line(reinterpret_cast<const char*>(bytes.data() + start), end - start);
        const auto tokens = split_ws(line);
        if (tokens.empty() || tokens[0] == "comment" || tokens[0] == "obj_info") continue;

        if (tokens[0] == "end_header") {
            ended_header = true;
            break;
        }
        if (tokens[0] == "format") {
            if (tokens.size() < 3) throw std::runtime_error("malformed PLY format line in " + std::string(label));
            if (tokens[1] == "ascii") format = PlyFormat::ascii;
            else if (tokens[1] == "binary_little_endian") format = PlyFormat::binary_le;
            else if (tokens[1] == "binary_big_endian") format = PlyFormat::binary_be;
            else throw std::runtime_error("unsupported PLY format '" + std::string(tokens[1]) + "' in " + std::string(label));
        } else if (tokens[0] == "element") {
            if (tokens.size() < 3 || elements.size() >= max_ply_elements) {
                throw std::runtime_error("malformed PLY element declaration in " + std::string(label));
            }
            const double count_d = parse_ascii_number(tokens[2], label);
            if (!std::isfinite(count_d) || count_d < 0 || count_d > static_cast<double>(max_ply_vertices)) {
                throw std::runtime_error("PLY element count exceeds supported limit in " + std::string(label));
            }
            elements.push_back({std::string(tokens[1]), static_cast<std::size_t>(count_d), {}});
        } else if (tokens[0] == "property") {
            if (elements.empty() || elements.back().properties.size() >= max_ply_properties) {
                throw std::runtime_error("malformed PLY property declaration in " + std::string(label));
            }
            if (tokens.size() >= 5 && tokens[1] == "list") {
                PlyProperty prop;
                prop.is_list = true;
                prop.count_type = parse_type(tokens[2], label);
                prop.value_type = parse_type(tokens[3], label);
                prop.name = std::string(tokens[4]);
                elements.back().properties.push_back(std::move(prop));
            } else if (tokens.size() >= 3) {
                PlyProperty prop;
                prop.is_list = false;
                prop.value_type = parse_type(tokens[1], label);
                prop.name = std::string(tokens[2]);
                elements.back().properties.push_back(std::move(prop));
            } else {
                throw std::runtime_error("malformed PLY property line in " + std::string(label));
            }
        }
    }

    if (!ended_header || !format) {
        throw std::runtime_error("incomplete PLY header in " + std::string(label));
    }

    RawPrimitive prim;
    bool has_normals = false;
    bool has_uvs = false;
    bool has_colors = false;
    const bool is_ascii = (*format == PlyFormat::ascii);
    const bool big_endian = (*format == PlyFormat::binary_be);

    for (const auto& elem : elements) {
        if (elem.name == "vertex") {
            int ix = -1, iy = -1, iz = -1;
            int inx = -1, iny = -1, inz = -1;
            int iu = -1, iv = -1;
            int ir = -1, ig = -1, ib = -1, ia = -1;
            for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                if (elem.properties[p].is_list) continue;
                const auto& n = elem.properties[p].name;
                if (n == "x") ix = static_cast<int>(p);
                else if (n == "y") iy = static_cast<int>(p);
                else if (n == "z") iz = static_cast<int>(p);
                else if (n == "nx") inx = static_cast<int>(p);
                else if (n == "ny") iny = static_cast<int>(p);
                else if (n == "nz") inz = static_cast<int>(p);
                else if (n == "u" || n == "s" || n == "texture_u") iu = static_cast<int>(p);
                else if (n == "v" || n == "t" || n == "texture_v") iv = static_cast<int>(p);
                else if (n == "red" || n == "r") ir = static_cast<int>(p);
                else if (n == "green" || n == "g") ig = static_cast<int>(p);
                else if (n == "blue" || n == "b") ib = static_cast<int>(p);
                else if (n == "alpha" || n == "a") ia = static_cast<int>(p);
            }
            if (ix < 0 || iy < 0 || iz < 0) {
                throw std::runtime_error("PLY vertex element missing x/y/z in " + std::string(label));
            }
            has_normals = (inx >= 0 && iny >= 0 && inz >= 0);
            has_uvs = (iu >= 0 && iv >= 0);
            has_colors = (ir >= 0 && ig >= 0 && ib >= 0);
            const bool color_is_float = has_colors && is_float_type(elem.properties[static_cast<std::size_t>(ir)].value_type);
            const bool alpha_is_float = (ia >= 0) && is_float_type(elem.properties[static_cast<std::size_t>(ia)].value_type);

            prim.positions.reserve(elem.count);
            if (has_normals) prim.normals.reserve(elem.count);
            if (has_uvs) prim.uvs.reserve(elem.count);
            if (has_colors) prim.colors.reserve(elem.count);

            std::vector<double> vals(elem.properties.size(), 0.0);
            for (std::size_t vi = 0; vi < elem.count; ++vi) {
                if (is_ascii) {
                    const auto line = next_ascii_line(bytes, offset);
                    const auto toks = split_ws(line);
                    std::size_t ti = 0;
                    for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                        if (elem.properties[p].is_list) {
                            if (ti >= toks.size()) throw std::runtime_error("truncated ASCII PLY vertex in " + std::string(label));
                            const std::size_t lc = static_cast<std::size_t>(std::max(0.0, parse_ascii_number(toks[ti++], label)));
                            if (ti + lc > toks.size()) throw std::runtime_error("truncated ASCII PLY list in " + std::string(label));
                            ti += lc;
                        } else {
                            if (ti >= toks.size()) throw std::runtime_error("truncated ASCII PLY vertex in " + std::string(label));
                            vals[p] = parse_ascii_number(toks[ti++], label);
                        }
                    }
                } else {
                    for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                        if (elem.properties[p].is_list) {
                            const double lc_d = read_binary_scalar(bytes, offset, elem.properties[p].count_type, big_endian, label);
                            if (lc_d < 0 || lc_d > 65536) throw std::runtime_error("invalid PLY list count in " + std::string(label));
                            const std::size_t lc = static_cast<std::size_t>(lc_d);
                            const std::size_t skip = lc * type_size(elem.properties[p].value_type);
                            if (offset + skip > bytes.size()) throw std::runtime_error("truncated binary PLY list in " + std::string(label));
                            offset += skip;
                        } else {
                            vals[p] = read_binary_scalar(bytes, offset, elem.properties[p].value_type, big_endian, label);
                        }
                    }
                }

                const std::array<float, 3> pos{
                    static_cast<float>(vals[static_cast<std::size_t>(ix)]),
                    static_cast<float>(vals[static_cast<std::size_t>(iy)]),
                    static_cast<float>(vals[static_cast<std::size_t>(iz)])};
                if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) {
                    throw std::runtime_error("PLY contains non-finite vertex coordinates in " + std::string(label));
                }
                prim.positions.push_back(pos);
                if (has_normals) {
                    const float nx = static_cast<float>(vals[static_cast<std::size_t>(inx)]);
                    const float ny = static_cast<float>(vals[static_cast<std::size_t>(iny)]);
                    const float nz = static_cast<float>(vals[static_cast<std::size_t>(inz)]);
                    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    if (std::isfinite(len) && len > 1e-12f) {
                        prim.normals.push_back({nx / len, ny / len, nz / len});
                    } else {
                        prim.normals.push_back({0.0f, 1.0f, 0.0f});
                    }
                }
                if (has_uvs) {
                    const float u = std::isfinite(vals[static_cast<std::size_t>(iu)])
                        ? static_cast<float>(vals[static_cast<std::size_t>(iu)]) : 0.0f;
                    const float v = std::isfinite(vals[static_cast<std::size_t>(iv)])
                        ? static_cast<float>(1.0 - vals[static_cast<std::size_t>(iv)]) : 0.0f;
                    prim.uvs.push_back({u, v});
                }
                if (has_colors) {
                    prim.colors.push_back({
                        color_to_u8(vals[static_cast<std::size_t>(ir)], color_is_float),
                        color_to_u8(vals[static_cast<std::size_t>(ig)], color_is_float),
                        color_to_u8(vals[static_cast<std::size_t>(ib)], color_is_float),
                        ia >= 0 ? color_to_u8(vals[static_cast<std::size_t>(ia)], alpha_is_float) : std::uint8_t{255},
                    });
                }
            }
        } else if (elem.name == "face") {
            int idx_prop = -1;
            for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                if (elem.properties[p].is_list &&
                    (elem.properties[p].name == "vertex_indices" || elem.properties[p].name == "vertex_index")) {
                    idx_prop = static_cast<int>(p);
                    break;
                }
            }
            if (idx_prop < 0) {
                // Fallback to first list property if named differently.
                for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                    if (elem.properties[p].is_list) { idx_prop = static_cast<int>(p); break; }
                }
            }
            std::vector<std::uint32_t> face_verts;
            std::size_t tri_count = 0;
            for (std::size_t fi = 0; fi < elem.count; ++fi) {
                face_verts.clear();
                if (is_ascii) {
                    const auto line = next_ascii_line(bytes, offset);
                    const auto toks = split_ws(line);
                    std::size_t ti = 0;
                    for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                        if (elem.properties[p].is_list) {
                            if (ti >= toks.size()) throw std::runtime_error("truncated ASCII PLY face in " + std::string(label));
                            const double lc_d = parse_ascii_number(toks[ti++], label);
                            if (lc_d < 0 || lc_d > 65536) throw std::runtime_error("invalid PLY face count in " + std::string(label));
                            const std::size_t lc = static_cast<std::size_t>(lc_d);
                            if (ti + lc > toks.size()) throw std::runtime_error("truncated ASCII PLY face indices in " + std::string(label));
                            for (std::size_t k = 0; k < lc; ++k) {
                                const double iv = parse_ascii_number(toks[ti++], label);
                                if (static_cast<int>(p) == idx_prop) {
                                    if (!std::isfinite(iv) || iv < 0 || iv >= static_cast<double>(prim.positions.size())) {
                                        throw std::runtime_error("PLY face index out of range in " + std::string(label));
                                    }
                                    face_verts.push_back(static_cast<std::uint32_t>(iv));
                                }
                            }
                        } else {
                            if (ti >= toks.size()) throw std::runtime_error("truncated ASCII PLY face in " + std::string(label));
                            ++ti;
                        }
                    }
                } else {
                    for (std::size_t p = 0; p < elem.properties.size(); ++p) {
                        if (elem.properties[p].is_list) {
                            const double lc_d = read_binary_scalar(bytes, offset, elem.properties[p].count_type, big_endian, label);
                            if (lc_d < 0 || lc_d > 65536) throw std::runtime_error("invalid PLY face count in " + std::string(label));
                            const std::size_t lc = static_cast<std::size_t>(lc_d);
                            for (std::size_t k = 0; k < lc; ++k) {
                                const double iv = read_binary_scalar(bytes, offset, elem.properties[p].value_type, big_endian, label);
                                if (static_cast<int>(p) == idx_prop) {
                                    if (!std::isfinite(iv) || iv < 0 || iv >= static_cast<double>(prim.positions.size())) {
                                        throw std::runtime_error("PLY face index out of range in " + std::string(label));
                                    }
                                    face_verts.push_back(static_cast<std::uint32_t>(iv));
                                }
                            }
                        } else {
                            (void)read_binary_scalar(bytes, offset, elem.properties[p].value_type, big_endian, label);
                        }
                    }
                }
                if (face_verts.size() >= 3) {
                    const std::size_t new_tris = face_verts.size() - 2;
                    if (tri_count + new_tris > max_ply_triangles) {
                        throw std::runtime_error("PLY triangle count exceeds maximum supported limit in " + std::string(label));
                    }
                    tri_count += new_tris;
                    for (std::size_t k = 1; k + 1 < face_verts.size(); ++k) {
                        prim.indices.push_back(face_verts[0]);
                        prim.indices.push_back(face_verts[k]);
                        prim.indices.push_back(face_verts[k + 1]);
                    }
                }
            }
        } else {
            // Skip unknown elements (e.g., edge, camera, custom metadata)
            for (std::size_t ei = 0; ei < elem.count; ++ei) {
                if (is_ascii) {
                    const auto line = next_ascii_line(bytes, offset);
                    if (line.empty()) throw std::runtime_error("truncated ASCII PLY element in " + std::string(label));
                } else {
                    for (const auto& prop : elem.properties) {
                        if (prop.is_list) {
                            const double lc_d = read_binary_scalar(bytes, offset, prop.count_type, big_endian, label);
                            if (lc_d < 0 || lc_d > 65536) throw std::runtime_error("invalid PLY list count in " + std::string(label));
                            const std::size_t skip = static_cast<std::size_t>(lc_d) * type_size(prop.value_type);
                            if (offset + skip > bytes.size()) throw std::runtime_error("truncated binary PLY data in " + std::string(label));
                            offset += skip;
                        } else {
                            const std::size_t skip = type_size(prop.value_type);
                            if (offset + skip > bytes.size()) throw std::runtime_error("truncated binary PLY data in " + std::string(label));
                            offset += skip;
                        }
                    }
                }
            }
        }
    }

    const bool is_point_cloud = prim.indices.empty();
    if (prim.positions.empty() || (!is_point_cloud && (prim.positions.size() < 3 || prim.indices.size() < 3))) {
        throw std::runtime_error("PLY file contains no renderable geometry: " + std::string(label));
    }

    // Generate smooth area-weighted vertex normals for triangle meshes if the PLY omitted normals.
    if (!is_point_cloud && !has_normals) {
        prim.normals.assign(prim.positions.size(), {0.0f, 0.0f, 0.0f});
        for (std::size_t i = 0; i + 2 < prim.indices.size(); i += 3) {
            const auto i0 = prim.indices[i];
            const auto i1 = prim.indices[i + 1];
            const auto i2 = prim.indices[i + 2];
            const auto& a = prim.positions[i0];
            const auto& b = prim.positions[i1];
            const auto& c = prim.positions[i2];
            const float abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
            const float acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
            const float nx = aby * acz - abz * acy;
            const float ny = abz * acx - abx * acz;
            const float nz = abx * acy - aby * acx;
            for (auto idx : {i0, i1, i2}) {
                prim.normals[idx][0] += nx;
                prim.normals[idx][1] += ny;
                prim.normals[idx][2] += nz;
            }
        }
        for (auto& n : prim.normals) {
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (std::isfinite(len) && len > 1e-12f) {
                n = {n[0] / len, n[1] / len, n[2] / len};
            } else {
                n = {0.0f, 1.0f, 0.0f};
            }
        }
    }

    const auto stem = std::filesystem::path(label).stem().string();
    const std::string node_name = stem.empty() ? "mesh" : stem;

    RawMaterial mat;
    mat.name = has_colors ? "ply_vertex_color" : "ply_default";
    mat.base_color = has_colors
        ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}
        : std::array<float, 4>{0.76f, 0.78f, 0.80f, 1.0f};
    mat.metallic = 0.0f;
    mat.roughness = 0.55f;
    mat.double_sided = true;

    prim.material = 0;
    if (is_point_cloud) prim.mode = 0; // glTF POINTS

    RawScene scene;
    scene.name = node_name;
    scene.materials.push_back(std::move(mat));
    scene.meshes.push_back({node_name, {std::move(prim)}, {}});
    scene.nodes.push_back({node_name, 0, std::nullopt, {}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}});
    scene.roots.push_back(0);
    return build_glb(scene);
}

} // namespace frame3d::importers
