#pragma once

#include <frame3d/frame3d.hpp>

#include <map>

namespace frame3d::detail {

struct AssetData {
    std::filesystem::path path;
    std::vector<std::uint8_t> bytes;
    std::map<std::string, std::vector<std::uint8_t>, std::less<>> resources;
    std::vector<std::filesystem::path> dependencies;
    AssetInfo info;
};

struct FileStamp {
    std::filesystem::path logical_path;
    std::filesystem::path canonical_path;
    bool exists = false;
    std::uint64_t dev = 0;
    std::uint64_t ino = 0;
    std::uintmax_t size = 0;
    std::int64_t mtime_sec = 0;
    std::int64_t mtime_nsec = 0;
    bool operator==(const FileStamp&) const = default;
};

FileStamp stamp_file(const std::filesystem::path& path);
std::string decode_json_string(std::string_view raw);

std::size_t asset_memory_bytes(const Asset&) noexcept;
const std::vector<std::filesystem::path>& asset_dependencies(const Asset&) noexcept;
std::vector<std::uint8_t> tag_gltf_nodes_for_renderer(std::span<const std::uint8_t> bytes);

constexpr std::size_t max_file_bytes = 256u * 1024 * 1024;
constexpr std::size_t max_asset_resource_bytes = 512u * 1024 * 1024;

std::vector<std::uint8_t> read_file(const std::filesystem::path&, std::size_t max_bytes = max_file_bytes);
std::vector<std::uint8_t> read_contained_file(
    const std::filesystem::path& base_dir, std::string_view uri, std::size_t& total_bytes,
    bool decode_percent = false, bool normalize_backslashes = false);
bool decode_exr_rgba8(std::span<const std::uint8_t> bytes, Image& out, bool linear_to_srgb);
inline std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}
inline std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
void make_material_preview(AssetData&, const MaterialPreview&);
std::size_t pixel_bytes(Size);
void send_renderer_logs_to_stderr();
std::string serialize_asset_info_json(const AssetInfo& info, int indent = -1);

} // namespace frame3d::detail
