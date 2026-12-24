#ifndef FRAME3D_C_H
#define FRAME3D_C_H

#include <stddef.h>
#include <stdint.h>

#define FRAME3D_C_API_VERSION 1u

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(FRAME3D_C_BUILDING_DLL)
#    define FRAME3D_API __declspec(dllexport)
#  elif defined(FRAME3D_C_USE_DLL)
#    define FRAME3D_API __declspec(dllimport)
#  else
#    define FRAME3D_API
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define FRAME3D_API __attribute__((visibility("default")))
#else
#  define FRAME3D_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct frame3d_asset frame3d_asset_t;
typedef struct frame3d_renderer frame3d_renderer_t;

typedef enum frame3d_status {
    FRAME3D_OK = 0,
    FRAME3D_ERR_INVALID_ARGUMENT = 1,
    FRAME3D_ERR_IO = 2,
    FRAME3D_ERR_RUNTIME = 3,
    FRAME3D_ERR_OUT_OF_MEMORY = 4
} frame3d_status_t;

typedef enum frame3d_device {
    FRAME3D_DEVICE_AUTO = 0,
    FRAME3D_DEVICE_GPU = 1,
    FRAME3D_DEVICE_CPU = 2
} frame3d_device_t;

typedef enum frame3d_image_format {
    FRAME3D_FORMAT_PNG = 0,
    FRAME3D_FORMAT_WEBP = 1,
    FRAME3D_FORMAT_JPEG = 2,
    FRAME3D_FORMAT_GIF = 3
} frame3d_image_format_t;

typedef enum frame3d_projection {
    FRAME3D_PROJECTION_ORTHOGRAPHIC = 0,
    FRAME3D_PROJECTION_PERSPECTIVE = 1
} frame3d_projection_t;

typedef enum frame3d_style {
    FRAME3D_STYLE_PBR = 0,
    FRAME3D_STYLE_CLAY = 1,
    FRAME3D_STYLE_WIREFRAME = 2,
    FRAME3D_STYLE_CLAY_WIRE = 3,
    FRAME3D_STYLE_NORMALS = 4,
    FRAME3D_STYLE_TOON = 5,
    FRAME3D_STYLE_UV_CHECKER = 6,
    FRAME3D_STYLE_PARTS = 7,
    FRAME3D_STYLE_PART_ID = 8,
    FRAME3D_STYLE_XRAY = 9,
    FRAME3D_STYLE_ZEBRA = 10,
    FRAME3D_STYLE_MATCAP = 11,
    FRAME3D_STYLE_DEPTH = 12,
    FRAME3D_STYLE_BLUEPRINT = 13,
    FRAME3D_STYLE_DEPTH_COLOR = 14,
    FRAME3D_STYLE_SILHOUETTE = 15,
    FRAME3D_STYLE_LINEWORK = 16
} frame3d_style_t;

typedef enum frame3d_floor_mode {
    FRAME3D_FLOOR_NONE = 0,
    FRAME3D_FLOOR_SHADOW_CATCHER = 1,
    FRAME3D_FLOOR_MATTE = 2,
    FRAME3D_FLOOR_SATIN = 3,
    FRAME3D_FLOOR_GLOSSY = 4
} frame3d_floor_mode_t;

typedef enum frame3d_backdrop_mode {
    FRAME3D_BACKDROP_SOLID = 0,
    FRAME3D_BACKDROP_RADIAL = 1,
    FRAME3D_BACKDROP_VERTICAL = 2,
    FRAME3D_BACKDROP_SMOKE = 3,
    FRAME3D_BACKDROP_SLIT = 4,
    FRAME3D_BACKDROP_ENVIRONMENT = 5
} frame3d_backdrop_mode_t;

typedef enum frame3d_tone_mapper {
    FRAME3D_TONE_MAPPER_ACES = 0,
    FRAME3D_TONE_MAPPER_AGX = 1,
    FRAME3D_TONE_MAPPER_PBR_NEUTRAL = 2,
    FRAME3D_TONE_MAPPER_LINEAR = 3
} frame3d_tone_mapper_t;

typedef enum frame3d_explode_mode {
    FRAME3D_EXPLODE_RADIAL = 0,
    FRAME3D_EXPLODE_AXIAL = 1,
    FRAME3D_EXPLODE_VERTICAL = 2,
    FRAME3D_EXPLODE_HORIZONTAL = 3
} frame3d_explode_mode_t;

typedef struct frame3d_renderer_options {
    uint32_t struct_size;
    frame3d_device_t device;
    uint32_t max_texture_size;
} frame3d_renderer_options_t;

typedef struct frame3d_adapter_info {
    char name[256];
    frame3d_device_t device;
} frame3d_adapter_info_t;

typedef struct frame3d_camera {
    double position[3];
    double target[3];
    double up[3];
    frame3d_projection_t projection;
    double vertical_fov_degrees;
    double orthographic_height;
    double near_plane;
    double far_plane;
} frame3d_camera_t;

typedef struct frame3d_directional_light {
    double direction[3];
    float color[3];
    float intensity;
    int cast_shadows;
} frame3d_directional_light_t;

typedef struct frame3d_spot_light {
    double position[3];
    double target[3];
    float color[3];
    float intensity;
    float falloff;
    float inner_cone_degrees;
    float outer_cone_degrees;
    int cast_shadows;
} frame3d_spot_light_t;

typedef struct frame3d_render_options {
    uint32_t struct_size;

    uint32_t width;
    uint32_t height;

    /* Orbit framing (used when use_camera == 0). */
    double azimuth_degrees;
    double elevation_degrees;
    double zoom;
    double padding;
    frame3d_projection_t projection;
    double vertical_fov_degrees;

    /* Explicit camera override (set use_camera != 0). */
    int use_camera;
    frame3d_camera_t camera;

    /* Scene, animation, variant, and node selection. */
    int has_scene;
    size_t scene;
    int has_clip;
    size_t clip;
    double time_seconds;
    int has_variant;
    size_t variant;
    const size_t* nodes;
    size_t node_count;

    /* Transform and explode overrides. */
    double object_rotation_degrees[3];
    double explode;
    frame3d_explode_mode_t explode_mode;
    int lock_camera_pivot;

    /* Surface style. */
    frame3d_style_t style;
    float style_base_color[3];
    float style_roughness;
    float style_metallic;

    /* Stage floor and backdrop. */
    frame3d_floor_mode_t floor_mode;
    float floor_color[3];
    float floor_roughness;
    float floor_clear_coat;
    float floor_reflection;
    float floor_shadow_opacity;
    float floor_scale;
    const char* floor_texture;
    float floor_texture_repeat;

    frame3d_backdrop_mode_t backdrop_mode;
    float backdrop_top_or_center[4];
    float backdrop_bottom_or_edge[4];
    float backdrop_falloff;

    /* Default environment is procedural:neutral. NULL or "" selects flat ambient light.
       The default solid background has alpha 0. Set transparent to force a cutout
       even with a non-solid backdrop. Only the strongest of up to 5 directional
       lights can cast shadows. */
    const char* environment;
    float indirect_intensity;
    float indirect_rotation_degrees;
    float background[4];
    int transparent;
    uint32_t shadow_map_size;
    float shadow_softness;
    const frame3d_directional_light_t* directional_lights;
    size_t directional_light_count;
    const frame3d_spot_light_t* spot_lights;
    size_t spot_light_count;

    /* Post-processing. */
    frame3d_tone_mapper_t tone_mapper;
    float exposure;
    float contrast;
    float saturation;
    uint8_t msaa;
    int ssao;
    float ssao_intensity;
    float ssao_radius;
    int bloom;
    float bloom_strength;
    int vignette;
    float vignette_strength;
    int dof;
    float dof_strength;

    /* Optional named presets (or custom .json file paths). Applied before explicit non-default overrides. */
    const char* preset;
    const char* lighting;
    const char* view;

    /* Extended style and floor strip controls. */
    int has_style_wire_color;
    float style_wire_color[4];
    float style_rim_color[3];
    float floor_strip_color[3];
    float floor_strip_rect[4];

    /* Optional bitmask of FRAME3D_OVERRIDE_* flags marking fields explicitly set by the caller.
       Allows overriding a preset field back to its default value (e.g. preset="blueprint" + style=PBR). */
    uint64_t override_mask;
} frame3d_render_options_t;

#define FRAME3D_OVERRIDE_AZIMUTH              (UINT64_C(1) << 0)
#define FRAME3D_OVERRIDE_ELEVATION            (UINT64_C(1) << 1)
#define FRAME3D_OVERRIDE_ZOOM                 (UINT64_C(1) << 2)
#define FRAME3D_OVERRIDE_PADDING              (UINT64_C(1) << 3)
#define FRAME3D_OVERRIDE_PROJECTION           (UINT64_C(1) << 4)
#define FRAME3D_OVERRIDE_FOV                  (UINT64_C(1) << 5)
#define FRAME3D_OVERRIDE_EXPLODE              (UINT64_C(1) << 6)
#define FRAME3D_OVERRIDE_EXPLODE_MODE         (UINT64_C(1) << 7)
#define FRAME3D_OVERRIDE_STYLE                (UINT64_C(1) << 8)
#define FRAME3D_OVERRIDE_STYLE_BASE_COLOR     (UINT64_C(1) << 9)
#define FRAME3D_OVERRIDE_STYLE_ROUGHNESS      (UINT64_C(1) << 10)
#define FRAME3D_OVERRIDE_STYLE_METALLIC       (UINT64_C(1) << 11)
#define FRAME3D_OVERRIDE_STYLE_RIM_COLOR      (UINT64_C(1) << 12)
#define FRAME3D_OVERRIDE_FLOOR_MODE           (UINT64_C(1) << 13)
#define FRAME3D_OVERRIDE_FLOOR_COLOR          (UINT64_C(1) << 14)
#define FRAME3D_OVERRIDE_FLOOR_ROUGHNESS      (UINT64_C(1) << 15)
#define FRAME3D_OVERRIDE_FLOOR_CLEAR_COAT     (UINT64_C(1) << 16)
#define FRAME3D_OVERRIDE_FLOOR_REFLECTION     (UINT64_C(1) << 17)
#define FRAME3D_OVERRIDE_FLOOR_SHADOW_OPACITY (UINT64_C(1) << 18)
#define FRAME3D_OVERRIDE_FLOOR_SCALE          (UINT64_C(1) << 19)
#define FRAME3D_OVERRIDE_FLOOR_TEXTURE_REPEAT (UINT64_C(1) << 20)
#define FRAME3D_OVERRIDE_FLOOR_STRIP_COLOR    (UINT64_C(1) << 21)
#define FRAME3D_OVERRIDE_FLOOR_STRIP_RECT     (UINT64_C(1) << 22)
#define FRAME3D_OVERRIDE_BACKDROP_MODE        (UINT64_C(1) << 23)
#define FRAME3D_OVERRIDE_BACKDROP_TOP         (UINT64_C(1) << 24)
#define FRAME3D_OVERRIDE_BACKDROP_BOTTOM      (UINT64_C(1) << 25)
#define FRAME3D_OVERRIDE_BACKDROP_FALLOFF     (UINT64_C(1) << 26)
#define FRAME3D_OVERRIDE_ENVIRONMENT          (UINT64_C(1) << 27)
#define FRAME3D_OVERRIDE_INDIRECT_INTENSITY   (UINT64_C(1) << 28)
#define FRAME3D_OVERRIDE_INDIRECT_ROTATION    (UINT64_C(1) << 29)
#define FRAME3D_OVERRIDE_BACKGROUND           (UINT64_C(1) << 30)
#define FRAME3D_OVERRIDE_SHADOW_MAP_SIZE      (UINT64_C(1) << 31)
#define FRAME3D_OVERRIDE_SHADOW_SOFTNESS      (UINT64_C(1) << 32)
#define FRAME3D_OVERRIDE_TONE_MAPPER          (UINT64_C(1) << 33)
#define FRAME3D_OVERRIDE_EXPOSURE             (UINT64_C(1) << 34)
#define FRAME3D_OVERRIDE_CONTRAST             (UINT64_C(1) << 35)
#define FRAME3D_OVERRIDE_SATURATION           (UINT64_C(1) << 36)
#define FRAME3D_OVERRIDE_MSAA                 (UINT64_C(1) << 37)
#define FRAME3D_OVERRIDE_SSAO                 (UINT64_C(1) << 38)
#define FRAME3D_OVERRIDE_SSAO_INTENSITY       (UINT64_C(1) << 39)
#define FRAME3D_OVERRIDE_SSAO_RADIUS          (UINT64_C(1) << 40)
#define FRAME3D_OVERRIDE_BLOOM                (UINT64_C(1) << 41)
#define FRAME3D_OVERRIDE_BLOOM_STRENGTH       (UINT64_C(1) << 42)
#define FRAME3D_OVERRIDE_VIGNETTE             (UINT64_C(1) << 43)
#define FRAME3D_OVERRIDE_VIGNETTE_STRENGTH    (UINT64_C(1) << 44)
#define FRAME3D_OVERRIDE_DOF                  (UINT64_C(1) << 45)
#define FRAME3D_OVERRIDE_DOF_STRENGTH         (UINT64_C(1) << 46)

/* Tightly packed, top-down, straight-alpha RGBA8 in sRGB. */
typedef struct frame3d_image {
    uint32_t width;
    uint32_t height;
    uint8_t* pixels;
    size_t byte_size;
} frame3d_image_t;

/* Owned byte buffer (encoded PNG/WebP or NUL-terminated UTF-8 JSON). */
typedef struct frame3d_buffer {
    uint8_t* data;
    size_t size;
} frame3d_buffer_t;

/* Fast header-first metadata summary (zero GPU init, zero buffer decode for GLB/glTF/binary STL). */
typedef struct frame3d_quick_info {
    uint32_t struct_size;
    char format[16];
    uint64_t vertex_count;
    uint64_t triangle_count;
    uint64_t mesh_count;
    uint64_t material_count;
    uint64_t texture_count;
    uint64_t animation_count;
    int has_bounds;
    double bounds_size[3];
} frame3d_quick_info_t;

FRAME3D_API const char* frame3d_version(void);
FRAME3D_API uint32_t frame3d_c_api_version(void);
FRAME3D_API const char* frame3d_last_error(void);

FRAME3D_API frame3d_renderer_options_t frame3d_renderer_options_default(void);
FRAME3D_API frame3d_render_options_t frame3d_render_options_default(void);

FRAME3D_API frame3d_status_t frame3d_asset_load_file(
    const char* path,
    frame3d_asset_t** out_asset);

// Shape is sphere, table, drape or folds. Use tiles=1, height_map=NULL and displacement=0 for defaults.
FRAME3D_API frame3d_status_t frame3d_asset_load_material(
    const char* path, const char* shape, size_t material_index, float tiles,
    const char* height_map, float displacement, frame3d_asset_t** out_asset);

FRAME3D_API frame3d_status_t frame3d_asset_load_memory(
    const uint8_t* bytes,
    size_t byte_size,
    const char* label,
    frame3d_asset_t** out_asset);

FRAME3D_API frame3d_status_t frame3d_asset_info_json(
    const frame3d_asset_t* asset,
    frame3d_buffer_t* out_json);

FRAME3D_API frame3d_status_t frame3d_asset_to_glb(
    const frame3d_asset_t* asset,
    frame3d_buffer_t* out_glb);

/* Full metadata JSON inspection (including texture dimensions and MIME types, no preview synthesis). */
FRAME3D_API frame3d_status_t frame3d_inspect_file_json(
    const char* path,
    frame3d_buffer_t* out_json);

/* Fast header-first metadata JSON inspection (skips binary buffers/textures for GLB/glTF/binary STL). */
FRAME3D_API frame3d_status_t frame3d_inspect_file_fast_json(
    const char* path,
    frame3d_buffer_t* out_json);

/* Full in-memory metadata JSON inspection (no preview synthesis). */
FRAME3D_API frame3d_status_t frame3d_inspect_memory_json(
    const uint8_t* bytes,
    size_t byte_size,
    const char* label,
    frame3d_buffer_t* out_json);

FRAME3D_API frame3d_status_t frame3d_inspect_file_quick(
    const char* path,
    frame3d_quick_info_t* out_info);

FRAME3D_API frame3d_status_t frame3d_inspect_memory_quick(
    const uint8_t* bytes,
    size_t byte_size,
    const char* label,
    frame3d_quick_info_t* out_info);

FRAME3D_API void frame3d_asset_destroy(frame3d_asset_t* asset);

/* Construct, use, and destroy a renderer on the same thread. */
FRAME3D_API frame3d_status_t frame3d_renderer_create(
    const frame3d_renderer_options_t* options,
    frame3d_renderer_t** out_renderer);

FRAME3D_API frame3d_status_t frame3d_renderer_adapter_info(
    const frame3d_renderer_t* renderer,
    frame3d_adapter_info_t* out_info);

FRAME3D_API frame3d_status_t frame3d_renderer_render_rgba(
    frame3d_renderer_t* renderer,
    const frame3d_asset_t* asset,
    const frame3d_render_options_t* options,
    frame3d_image_t* out_image);

FRAME3D_API frame3d_status_t frame3d_renderer_render_encoded(
    frame3d_renderer_t* renderer,
    const frame3d_asset_t* asset,
    const frame3d_render_options_t* options,
    frame3d_image_format_t format,
    float webp_quality,
    frame3d_buffer_t* out_bytes);

FRAME3D_API frame3d_status_t frame3d_encode_image(
    const frame3d_image_t* image,
    frame3d_image_format_t format,
    float quality,
    frame3d_buffer_t* out_bytes);

FRAME3D_API frame3d_status_t frame3d_encode_animation(
    const frame3d_image_t* frames,
    size_t frame_count,
    frame3d_image_format_t format,
    float fps,
    float quality,
    uint16_t loop_count,
    frame3d_buffer_t* out_bytes);

FRAME3D_API void frame3d_image_free(frame3d_image_t* image);
FRAME3D_API void frame3d_buffer_free(frame3d_buffer_t* buffer);
FRAME3D_API void frame3d_renderer_destroy(frame3d_renderer_t* renderer);

#ifdef __cplusplus
}
#endif

#endif /* FRAME3D_C_H */
