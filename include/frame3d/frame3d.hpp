#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame3d {

class Asset;
namespace detail {
struct AssetData;
std::size_t asset_memory_bytes(const Asset&) noexcept;
const std::vector<std::filesystem::path>& asset_dependencies(const Asset&) noexcept;
}

using Vec3 = std::array<double, 3>;
using Color = std::array<float, 4>;

struct NamedItem {
    std::size_t id;
    std::string name;
};

struct Bounds {
    Vec3 min = {0, 0, 0};
    Vec3 max = {0, 0, 0};
    Vec3 center = {0, 0, 0};
    Vec3 size = {0, 0, 0};
};

struct Node : NamedItem {
    std::optional<std::size_t> parent;
    std::optional<std::size_t> mesh;
    bool has_mesh = false;
};

struct MeshInfo : NamedItem {
    std::size_t vertex_count = 0;
    std::size_t triangle_count = 0;
    std::size_t primitive_count = 0;
};

struct TextureInfo {
    std::size_t id = 0;
    std::string name;
    std::string mime_type;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct Clip : NamedItem {
    double duration_seconds;
};

struct AssetStats {
    std::size_t vertex_count = 0;
    std::size_t triangle_count = 0;
    std::size_t mesh_count = 0;
    std::size_t primitive_count = 0;
    std::size_t texture_count = 0;
    bool has_skins = false;
    bool has_morph_targets = false;
    bool has_uvs = false;
    bool has_normals = false;
    bool has_vertex_colors = false;
    bool has_textures = false;
};

struct AssetInfo {
    std::string format;
    std::optional<Bounds> bounds;
    AssetStats stats;
    std::vector<NamedItem> scenes;
    std::vector<Node> nodes;
    std::vector<MeshInfo> meshes;
    std::vector<NamedItem> materials;
    std::vector<TextureInfo> textures;
    std::vector<NamedItem> variants;
    std::vector<Clip> clips;
    std::vector<std::string> extensions_used;
    std::optional<std::size_t> default_scene;
};

enum class MaterialShape { sphere, table, drape, folds };

MaterialShape material_shape(std::string_view name);

struct MaterialPreview {
    MaterialShape shape = MaterialShape::sphere;
    std::size_t material_index = 0;
    float tiles = 1;
    std::filesystem::path height_map;
    float displacement = 0; // Without a height map, a nonzero value estimates relief from normals.
    bool operator==(const MaterialPreview&) const = default;
};

class Asset {
public:
    static Asset load(const std::filesystem::path& path);
    // Build an ordinary renderable asset from a glTF/GLB material or a PBR map directory.
    static Asset load_material(const std::filesystem::path& path, const MaterialPreview& options = {});
    static Asset load_memory(std::span<const std::uint8_t> bytes, std::string_view label = "<memory>");
    // Full metadata inspection (including texture dimensions) without auto-synthesizing preview geometry.
    static AssetInfo inspect(const std::filesystem::path& path);
    static AssetInfo inspect_memory(std::span<const std::uint8_t> bytes, std::string_view label = "<memory>");
    // Fast header-first metadata inspection (skips binary buffers/textures for .glb/.gltf/binary .stl).
    static AssetInfo inspect_fast(const std::filesystem::path& path);
    static AssetInfo inspect_memory_fast(std::span<const std::uint8_t> bytes, std::string_view label = "<memory>");
    const AssetInfo& info() const noexcept;
    // Pack this asset (including external glTF buffers/textures or imported formats) into a self-contained GLB.
    std::vector<std::uint8_t> to_glb() const;

private:
    explicit Asset(std::shared_ptr<const detail::AssetData>);
    std::shared_ptr<const detail::AssetData> data_;
    friend class Renderer;
    friend std::size_t detail::asset_memory_bytes(const Asset&) noexcept;
    friend const std::vector<std::filesystem::path>& detail::asset_dependencies(const Asset&) noexcept;
};

struct Size {
    std::uint32_t width = 256;
    std::uint32_t height = 256;
};

enum class Projection { orthographic, perspective };

struct Camera {
    Vec3 position;
    Vec3 target;
    Vec3 up = {0, 1, 0};
    Projection projection = Projection::perspective;
    double vertical_fov_degrees = 45;
    double orthographic_height = 2;
    double near_plane = 0.01;
    double far_plane = 100;
};

struct Orbit {
    double azimuth_degrees = 35;
    double elevation_degrees = 22;
    double zoom = 1;
    Projection projection = Projection::orthographic;
    double vertical_fov_degrees = 35;
    double padding = 1.12;
};

enum class Style {
    pbr,
    clay,
    wireframe,
    clay_wire,
    normals,
    toon,
    uv_checker,
    parts,
    part_id,
    xray,
    zebra,
    matcap,
    depth,
    blueprint,
    depth_color,
    silhouette,
    linework,
};

enum class ExplodeMode {
    radial,
    axial,
    vertical,
    horizontal,
};

struct StyleOptions {
    Style style = Style::pbr;
    std::array<float, 3> base_color = {0.68f, 0.66f, 0.63f};
    float roughness = 0.76f;
    float metallic = 0.0f;
    // Optional wireframe color; unset picks dark charcoal for clay_wire and bright silver-cyan for wireframe.
    std::optional<Color> wire_color;
    std::array<float, 3> rim_color = {0.95f, 0.96f, 1.0f};
};

enum class FloorMode {
    none,
    shadow_catcher,
    matte,
    satin,
    glossy,
};

struct Floor {
    FloorMode mode = FloorMode::none;
    std::array<float, 3> color = {0.06f, 0.065f, 0.075f};
    float roughness = 0.32f;
    float clear_coat = 0.0f;
    // Planar reflection intensity in [0, 1]. Negative selects a mode default (0.58 glossy, 0.28 satin, 0 matte).
    float reflection = -1.0f;
    float shadow_opacity = 0.65f;
    float scale = 16.0f;
    // Optional path to a real PNG/JPEG/WebP albedo texture tiled on the floor.
    std::filesystem::path texture;
    float texture_repeat = 4.0f;
    // Optional strip of light projected on the floor, linear RGB. Position and
    // half dimensions use asset radii, with the long axis along Z.
    std::array<float, 3> strip_color = {};
    std::array<float, 4> strip_rect = {0, 0, 0.4f, 2.0f};
};

enum class BackdropMode {
    solid,
    radial,
    vertical,
    smoke,
    slit,
    environment,
};

struct Backdrop {
    BackdropMode mode = BackdropMode::solid;
    Color top_or_center = {0.08f, 0.085f, 0.10f, 1.0f};
    Color bottom_or_edge = {0.012f, 0.013f, 0.016f, 1.0f};
    float falloff = 1.2f;
};

enum class ToneMapper {
    aces,
    agx,
    pbr_neutral,
    linear,
};

struct PostProcess {
    ToneMapper tone_mapper = ToneMapper::pbr_neutral;
    float exposure = 0.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    std::uint8_t msaa = 4;
    bool ssao = false;
    float ssao_intensity = 1.15f;
    float ssao_radius = 0.22f; // fraction of asset radius
    bool bloom = false;
    float bloom_strength = 0.12f;
    bool vignette = false;
    float vignette_strength = 0.35f;
    bool dof = false;
    float dof_strength = 0.35f;
};

struct Shot {
    Orbit orbit;
    std::optional<Camera> camera;
    double time_seconds = 0;
    Vec3 object_rotation_degrees = {0, 0, 0};
    double explode = 0;
    ExplodeMode explode_mode = ExplodeMode::radial;
    std::optional<StyleOptions> style;
};

struct DirectionalLight {
    Vec3 direction = {0.5, -1.0, -0.5};
    std::array<float, 3> color = {1.0f, 1.0f, 1.0f};
    float intensity = 65'000;
    bool cast_shadows = false;
    bool operator==(const DirectionalLight&) const = default;
};

struct SpotLight {
    // Position and target expressed as offsets from asset bounds center in multiples of asset radius.
    Vec3 position = {0.0, 2.2, 0.8};
    Vec3 target = {0.0, -0.8, 0.0};
    std::array<float, 3> color = {1.0f, 1.0f, 1.0f};
    float intensity = 90'000;
    float falloff = 5.5f; // in multiples of asset radius
    float inner_cone_degrees = 18.0f;
    float outer_cone_degrees = 44.0f;
    bool cast_shadows = false;
    bool operator==(const SpotLight&) const = default;
};

struct Lighting {
    // Path to a prefiltered KTX1 (.ktx), Radiance HDR (.hdr), OpenEXR (.exr), UltraHDR JPEG (.jpg), or "procedural:<name>".
    std::filesystem::path indirect_light = "procedural:neutral";
    float indirect_intensity = 30'000;
    Color background = {0, 0, 0, 0};
    float indirect_rotation_degrees = 0;
    // Up to 5 directionals. Only the strongest can cast shadows.
    std::vector<DirectionalLight> lights;
    std::vector<SpotLight> spot_lights;
    std::uint32_t shadow_map_size = 1024;
    // Angular bulb radius in radians for PCSS contact-hardening soft shadows (0 = crisp PCF).
    float shadow_softness = 0.06f;
};

struct RenderRequest {
    Size size;
    Lighting lighting;
    StyleOptions style;
    Floor floor;
    Backdrop backdrop;
    PostProcess post;
    std::optional<std::size_t> scene;
    std::optional<std::size_t> clip;
    std::vector<Shot> shots = {Shot{}};
    std::optional<std::size_t> variant;
    std::vector<std::size_t> nodes;
    // When false (default for stills/views), orbit shots optically center the 2D silhouette.
    // Set true for animations/sequences to lock one steady 3D pivot across all frames.
    bool lock_camera_pivot = false;
    // Optional callback invoked with the resolved camera for each rendered shot (for camera/intrinsics export).
    std::function<void(std::size_t, const Camera&)> on_camera;
    // Depth shots only. Linear camera Z in scene units, 0 = background. Valid during callback.
    // The final two arguments give the visualization range, independent of clipping planes.
    std::function<void(std::size_t, std::span<const float>, double, double)> on_depth;
};

// Deterministic RGB color assigned to a mesh part index in Style::parts (shaded=true) or Style::part_id (shaded=false).
std::array<std::uint8_t, 3> part_color(std::size_t part_index, bool shaded = true) noexcept;

// Tightly packed, top-down, straight-alpha RGBA8 in sRGB.
struct Image {
    Size size;
    std::vector<std::uint8_t> pixels;
};

enum class ImageFormat { png, webp, jpeg, gif };
std::vector<std::uint8_t> encode(const Image&, ImageFormat, float quality = 85);
std::vector<std::uint8_t> encode_animation(
    std::span<const Image> frames,
    ImageFormat format,
    float fps = 24.0f,
    float quality = 85.0f,
    std::uint16_t loop_count = 0);
// Encode single-channel 32-bit float camera-forward depth map to OpenEXR.
std::vector<std::uint8_t> encode_depth_exr(Size size, std::span<const float> z);

struct MotionPreset {
    std::string mode = "turntable";
    Orbit start;
    std::vector<double> elevations;
    double sweep_degrees = 0;
    double elevation_swing = 0;
    double end_elevation = 22;
    double start_zoom = 1;
    double end_zoom = 1;
    double explode_max = 0;
    std::optional<ExplodeMode> explode_mode;
    unsigned frames = 1;
};

struct ScenePreset {
    Lighting lighting;
    StyleOptions style;
    Floor floor;
    Backdrop backdrop;
    Orbit orbit;
    PostProcess post;
    double explode = 0.0;
    ExplodeMode explode_mode = ExplodeMode::radial;
};

std::filesystem::path data_directory();
Style parse_style(std::string_view name);
FloorMode parse_floor_mode(std::string_view name);
BackdropMode parse_backdrop_mode(std::string_view name);
ExplodeMode parse_explode_mode(std::string_view name);
ToneMapper parse_tone_mapper(std::string_view name);
Projection parse_projection(std::string_view name);
Orbit resolve_view(std::string_view name, const Orbit& base);
Lighting lighting_preset(const std::filesystem::path& data, std::string_view name);
MotionPreset motion_preset(const std::filesystem::path& data, std::string_view name);
ScenePreset scene_preset(const std::filesystem::path& data, std::string_view name, std::string_view material = {});

enum class Device { automatic, hardware, software };

struct RendererOptions {
    Device device = Device::automatic;
    // Maximum decoded texture edge in pixels. 0 selects an adapter-appropriate default.
    std::uint32_t max_texture_size = 0;
};

struct Adapter {
    std::string name;
    Device device;
};

// Construct, use, and destroy a renderer on the same thread.
// The renderer retains the most recently prepared asset.
class Renderer {
public:
    explicit Renderer(const RendererOptions& = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    const Adapter& adapter() const noexcept;
    Image render(const Asset&, const RenderRequest&);
    void render(const Asset&, const RenderRequest&,
                const std::function<void(std::size_t, Image&&)>& on_frame);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace frame3d
