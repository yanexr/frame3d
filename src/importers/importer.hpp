#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame3d::importers {

struct RawImage {
    std::string mime_type;
    std::vector<std::uint8_t> bytes;
};

struct RawMaterial {
    std::string name;
    std::array<float, 4> base_color = {0.76f, 0.78f, 0.80f, 1.0f};
    float metallic = 0.0f;
    float roughness = 0.55f;
    std::array<float, 3> emissive = {0.0f, 0.0f, 0.0f};
    bool double_sided = true;
    std::string alpha_mode = "OPAQUE";
    float alpha_cutoff = 0.5f;
    std::optional<std::size_t> base_color_texture;
    std::optional<std::size_t> normal_texture;
    std::optional<std::size_t> emissive_texture;
    std::optional<std::size_t> metallic_roughness_texture;
    std::optional<std::size_t> occlusion_texture;
};

struct RawMorphTarget {
    std::vector<std::array<float, 3>> position_deltas;
    std::vector<std::array<float, 3>> normal_deltas;
};

struct RawPrimitive {
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::array<std::uint8_t, 4>> colors;
    std::vector<std::array<std::uint16_t, 4>> joints;
    std::vector<std::array<float, 4>> weights;
    std::vector<std::uint32_t> indices; // Optional: omit for non-indexed triangle lists
    std::vector<RawMorphTarget> targets;
    std::optional<std::size_t> material;
    int mode = 4; // glTF primitive mode: 4 = TRIANGLES, 0 = POINTS
};

struct RawMesh {
    std::string name;
    std::vector<RawPrimitive> primitives;
    std::vector<float> morph_weights;
};

struct RawSkin {
    std::string name;
    std::vector<std::size_t> joints;
    std::vector<std::array<float, 16>> inverse_bind_matrices; // column-major 4x4
};

struct RawNode {
    std::string name;
    std::optional<std::size_t> mesh;
    std::optional<std::size_t> skin;
    std::vector<std::size_t> children;
    std::array<float, 3> translation = {0.0f, 0.0f, 0.0f};
    std::array<float, 4> rotation = {0.0f, 0.0f, 0.0f, 1.0f};
    std::array<float, 3> scale = {1.0f, 1.0f, 1.0f};
    std::optional<std::array<float, 16>> matrix; // optional column-major 4x4 (used instead of TRS when set)
};

struct RawChannel {
    std::size_t node = 0;
    std::string path; // "translation", "rotation", "scale", or "weights"
    std::vector<float> times;
    std::vector<float> values; // 3/key for T/S, 4/key for R, N_targets/key for weights
};

struct RawClip {
    std::string name;
    std::vector<RawChannel> channels;
};

struct RawScene {
    std::string name;
    std::vector<RawImage> images;
    std::vector<RawMaterial> materials;
    std::vector<RawMesh> meshes;
    std::vector<RawSkin> skins;
    std::vector<RawNode> nodes;
    std::vector<std::size_t> roots;
    std::vector<RawClip> clips;
};

std::vector<std::uint8_t> build_glb(const RawScene& scene);
std::vector<std::uint8_t> import_stl_to_glb(std::span<const std::uint8_t> bytes, std::string_view label);
std::vector<std::uint8_t> import_ply_to_glb(std::span<const std::uint8_t> bytes, std::string_view label);
std::vector<std::uint8_t> import_3mf_to_glb(std::span<const std::uint8_t> bytes, std::string_view label);
std::vector<std::uint8_t> import_ufbx_to_glb(
    std::span<const std::uint8_t> bytes,
    const std::optional<std::filesystem::path>& base_dir,
    std::string_view label,
    bool is_obj);
#ifdef FRAME3D_HAS_USDZ
std::vector<std::uint8_t> import_usdz_to_glb(
    std::span<const std::uint8_t> bytes,
    const std::optional<std::filesystem::path>& base_dir,
    std::string_view label);
#endif

} // namespace frame3d::importers
