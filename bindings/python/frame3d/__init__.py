"""Python bindings for Frame3D via the frozen C ABI (libframe3d)."""

from __future__ import annotations

import ctypes
import ctypes.util
import json
import os
import sys
from dataclasses import dataclass
from enum import IntEnum
from pathlib import Path
from typing import Any, Sequence

__all__ = [
    "AdapterInfo",
    "Asset",
    "BackdropMode",
    "Device",
    "ExplodeMode",
    "FloorMode",
    "Frame3DError",
    "ImageFormat",
    "Projection",
    "QuickInfo",
    "Renderer",
    "RgbaImage",
    "Style",
    "ToneMapper",
    "encode_animation",
    "encode_image",
    "inspect",
    "inspect_bytes",
    "quick_info",
    "quick_info_bytes",
    "version",
]


class Frame3DError(RuntimeError):
    """Raised when a Frame3D C API call fails."""

    def __init__(self, message: str, status: int = 3) -> None:
        super().__init__(message)
        self.status = status


class Device(IntEnum):
    AUTO = 0
    GPU = 1
    CPU = 2


class ImageFormat(IntEnum):
    PNG = 0
    WEBP = 1
    JPEG = 2
    GIF = 3


class Projection(IntEnum):
    ORTHOGRAPHIC = 0
    PERSPECTIVE = 1


class Style(IntEnum):
    PBR = 0
    CLAY = 1
    WIREFRAME = 2
    CLAY_WIRE = 3
    NORMALS = 4
    TOON = 5
    UV_CHECKER = 6
    PARTS = 7
    PART_ID = 8
    XRAY = 9
    ZEBRA = 10
    MATCAP = 11
    DEPTH = 12
    BLUEPRINT = 13
    DEPTH_COLOR = 14
    SILHOUETTE = 15
    LINEWORK = 16


class FloorMode(IntEnum):
    NONE = 0
    SHADOW_CATCHER = 1
    MATTE = 2
    SATIN = 3
    GLOSSY = 4


class BackdropMode(IntEnum):
    SOLID = 0
    RADIAL = 1
    VERTICAL = 2
    SMOKE = 3
    SLIT = 4
    ENVIRONMENT = 5


class ToneMapper(IntEnum):
    ACES = 0
    AGX = 1
    PBR_NEUTRAL = 2
    LINEAR = 3


class ExplodeMode(IntEnum):
    RADIAL = 0
    AXIAL = 1
    VERTICAL = 2
    HORIZONTAL = 3


class _RendererOptions(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("device", ctypes.c_int),
        ("max_texture_size", ctypes.c_uint32),
    ]


class _AdapterInfo(ctypes.Structure):
    _fields_ = [
        ("name", ctypes.c_char * 256),
        ("device", ctypes.c_int),
    ]


class _Camera(ctypes.Structure):
    _fields_ = [
        ("position", ctypes.c_double * 3),
        ("target", ctypes.c_double * 3),
        ("up", ctypes.c_double * 3),
        ("projection", ctypes.c_int),
        ("vertical_fov_degrees", ctypes.c_double),
        ("orthographic_height", ctypes.c_double),
        ("near_plane", ctypes.c_double),
        ("far_plane", ctypes.c_double),
    ]


class _DirectionalLight(ctypes.Structure):
    _fields_ = [
        ("direction", ctypes.c_double * 3),
        ("color", ctypes.c_float * 3),
        ("intensity", ctypes.c_float),
        ("cast_shadows", ctypes.c_int),
    ]


class _SpotLight(ctypes.Structure):
    _fields_ = [
        ("position", ctypes.c_double * 3),
        ("target", ctypes.c_double * 3),
        ("color", ctypes.c_float * 3),
        ("intensity", ctypes.c_float),
        ("falloff", ctypes.c_float),
        ("inner_cone_degrees", ctypes.c_float),
        ("outer_cone_degrees", ctypes.c_float),
        ("cast_shadows", ctypes.c_int),
    ]


class _RenderOptions(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("width", ctypes.c_uint32),
        ("height", ctypes.c_uint32),
        ("azimuth_degrees", ctypes.c_double),
        ("elevation_degrees", ctypes.c_double),
        ("zoom", ctypes.c_double),
        ("padding", ctypes.c_double),
        ("projection", ctypes.c_int),
        ("vertical_fov_degrees", ctypes.c_double),
        ("use_camera", ctypes.c_int),
        ("camera", _Camera),
        ("has_scene", ctypes.c_int),
        ("scene", ctypes.c_size_t),
        ("has_clip", ctypes.c_int),
        ("clip", ctypes.c_size_t),
        ("time_seconds", ctypes.c_double),
        ("has_variant", ctypes.c_int),
        ("variant", ctypes.c_size_t),
        ("nodes", ctypes.POINTER(ctypes.c_size_t)),
        ("node_count", ctypes.c_size_t),
        ("object_rotation_degrees", ctypes.c_double * 3),
        ("explode", ctypes.c_double),
        ("explode_mode", ctypes.c_int),
        ("lock_camera_pivot", ctypes.c_int),
        ("style", ctypes.c_int),
        ("style_base_color", ctypes.c_float * 3),
        ("style_roughness", ctypes.c_float),
        ("style_metallic", ctypes.c_float),
        ("floor_mode", ctypes.c_int),
        ("floor_color", ctypes.c_float * 3),
        ("floor_roughness", ctypes.c_float),
        ("floor_clear_coat", ctypes.c_float),
        ("floor_reflection", ctypes.c_float),
        ("floor_shadow_opacity", ctypes.c_float),
        ("floor_scale", ctypes.c_float),
        ("floor_texture", ctypes.c_char_p),
        ("floor_texture_repeat", ctypes.c_float),
        ("backdrop_mode", ctypes.c_int),
        ("backdrop_top_or_center", ctypes.c_float * 4),
        ("backdrop_bottom_or_edge", ctypes.c_float * 4),
        ("backdrop_falloff", ctypes.c_float),
        ("environment", ctypes.c_char_p),
        ("indirect_intensity", ctypes.c_float),
        ("indirect_rotation_degrees", ctypes.c_float),
        ("background", ctypes.c_float * 4),
        ("transparent", ctypes.c_int),
        ("shadow_map_size", ctypes.c_uint32),
        ("shadow_softness", ctypes.c_float),
        ("directional_lights", ctypes.POINTER(_DirectionalLight)),
        ("directional_light_count", ctypes.c_size_t),
        ("spot_lights", ctypes.POINTER(_SpotLight)),
        ("spot_light_count", ctypes.c_size_t),
        ("tone_mapper", ctypes.c_int),
        ("exposure", ctypes.c_float),
        ("contrast", ctypes.c_float),
        ("saturation", ctypes.c_float),
        ("msaa", ctypes.c_uint8),
        ("ssao", ctypes.c_int),
        ("ssao_intensity", ctypes.c_float),
        ("ssao_radius", ctypes.c_float),
        ("bloom", ctypes.c_int),
        ("bloom_strength", ctypes.c_float),
        ("vignette", ctypes.c_int),
        ("vignette_strength", ctypes.c_float),
        ("dof", ctypes.c_int),
        ("dof_strength", ctypes.c_float),
        ("preset", ctypes.c_char_p),
        ("lighting", ctypes.c_char_p),
        ("view", ctypes.c_char_p),
        ("has_style_wire_color", ctypes.c_int),
        ("style_wire_color", ctypes.c_float * 4),
        ("style_rim_color", ctypes.c_float * 3),
        ("floor_strip_color", ctypes.c_float * 3),
        ("floor_strip_rect", ctypes.c_float * 4),
        ("override_mask", ctypes.c_uint64),
    ]


_OVERRIDE_AZIMUTH = 1 << 0
_OVERRIDE_ELEVATION = 1 << 1
_OVERRIDE_ZOOM = 1 << 2
_OVERRIDE_PADDING = 1 << 3
_OVERRIDE_PROJECTION = 1 << 4
_OVERRIDE_FOV = 1 << 5
_OVERRIDE_EXPLODE = 1 << 6
_OVERRIDE_EXPLODE_MODE = 1 << 7
_OVERRIDE_STYLE = 1 << 8
_OVERRIDE_STYLE_BASE_COLOR = 1 << 9
_OVERRIDE_STYLE_ROUGHNESS = 1 << 10
_OVERRIDE_STYLE_METALLIC = 1 << 11
_OVERRIDE_STYLE_RIM_COLOR = 1 << 12
_OVERRIDE_FLOOR_MODE = 1 << 13
_OVERRIDE_FLOOR_COLOR = 1 << 14
_OVERRIDE_FLOOR_ROUGHNESS = 1 << 15
_OVERRIDE_FLOOR_CLEAR_COAT = 1 << 16
_OVERRIDE_FLOOR_REFLECTION = 1 << 17
_OVERRIDE_FLOOR_SHADOW_OPACITY = 1 << 18
_OVERRIDE_FLOOR_SCALE = 1 << 19
_OVERRIDE_FLOOR_TEXTURE_REPEAT = 1 << 20
_OVERRIDE_FLOOR_STRIP_COLOR = 1 << 21
_OVERRIDE_FLOOR_STRIP_RECT = 1 << 22
_OVERRIDE_BACKDROP_MODE = 1 << 23
_OVERRIDE_BACKDROP_TOP = 1 << 24
_OVERRIDE_BACKDROP_BOTTOM = 1 << 25
_OVERRIDE_BACKDROP_FALLOFF = 1 << 26
_OVERRIDE_ENVIRONMENT = 1 << 27
_OVERRIDE_INDIRECT_INTENSITY = 1 << 28
_OVERRIDE_INDIRECT_ROTATION = 1 << 29
_OVERRIDE_BACKGROUND = 1 << 30
_OVERRIDE_SHADOW_MAP_SIZE = 1 << 31
_OVERRIDE_SHADOW_SOFTNESS = 1 << 32
_OVERRIDE_TONE_MAPPER = 1 << 33
_OVERRIDE_EXPOSURE = 1 << 34
_OVERRIDE_CONTRAST = 1 << 35
_OVERRIDE_SATURATION = 1 << 36
_OVERRIDE_MSAA = 1 << 37
_OVERRIDE_SSAO = 1 << 38
_OVERRIDE_SSAO_INTENSITY = 1 << 39
_OVERRIDE_SSAO_RADIUS = 1 << 40
_OVERRIDE_BLOOM = 1 << 41
_OVERRIDE_BLOOM_STRENGTH = 1 << 42
_OVERRIDE_VIGNETTE = 1 << 43
_OVERRIDE_VIGNETTE_STRENGTH = 1 << 44
_OVERRIDE_DOF = 1 << 45
_OVERRIDE_DOF_STRENGTH = 1 << 46


class _Image(ctypes.Structure):
    _fields_ = [
        ("width", ctypes.c_uint32),
        ("height", ctypes.c_uint32),
        ("pixels", ctypes.POINTER(ctypes.c_uint8)),
        ("byte_size", ctypes.c_size_t),
    ]


class _Buffer(ctypes.Structure):
    _fields_ = [
        ("data", ctypes.POINTER(ctypes.c_uint8)),
        ("size", ctypes.c_size_t),
    ]


class _QuickInfo(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("format", ctypes.c_char * 16),
        ("vertex_count", ctypes.c_uint64),
        ("triangle_count", ctypes.c_uint64),
        ("mesh_count", ctypes.c_uint64),
        ("material_count", ctypes.c_uint64),
        ("texture_count", ctypes.c_uint64),
        ("animation_count", ctypes.c_uint64),
        ("has_bounds", ctypes.c_int),
        ("bounds_size", ctypes.c_double * 3),
    ]


_LIB: ctypes.CDLL | None = None


def _load_library() -> ctypes.CDLL:
    global _LIB
    if _LIB is not None:
        return _LIB

    candidates: list[str] = []
    if env_lib := os.environ.get("FRAME3D_LIB"):
        candidates.append(env_lib)

    pkg_dir = Path(__file__).resolve().parent
    if sys.platform == "win32":
        names = ["frame3d.dll"]
    elif sys.platform == "darwin":
        names = ["libframe3d.dylib", "libframe3d.2.dylib"]
    else:
        names = ["libframe3d.so.2", "libframe3d.so"]

    for base in (pkg_dir, Path("/usr/local/lib"), Path("/build")):
        for name in names:
            p = base / name
            if p.is_file():
                candidates.append(str(p))

    found = ctypes.util.find_library("frame3d")
    if found:
        candidates.append(found)
    candidates.extend(names)

    last_err: Exception | None = None
    lib: ctypes.CDLL | None = None
    for cand in candidates:
        try:
            lib = ctypes.CDLL(cand)
            break
        except OSError as exc:
            last_err = exc
    if lib is None:
        raise Frame3DError(
            f"Could not load libframe3d shared library (set FRAME3D_LIB=/path/to/libframe3d.so): {last_err}"
        )

    lib.frame3d_version.restype = ctypes.c_char_p
    lib.frame3d_c_api_version.restype = ctypes.c_uint32
    lib.frame3d_last_error.restype = ctypes.c_char_p
    lib.frame3d_renderer_options_default.restype = _RendererOptions
    lib.frame3d_render_options_default.restype = _RenderOptions

    lib.frame3d_asset_load_file.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)]
    lib.frame3d_asset_load_file.restype = ctypes.c_int
    lib.frame3d_asset_load_material.argtypes = [
        ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_float, ctypes.c_char_p,
        ctypes.c_float, ctypes.POINTER(ctypes.c_void_p),
    ]
    lib.frame3d_asset_load_material.restype = ctypes.c_int
    lib.frame3d_asset_load_memory.argtypes = [
        ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p)
    ]
    lib.frame3d_asset_load_memory.restype = ctypes.c_int
    lib.frame3d_asset_info_json.argtypes = [ctypes.c_void_p, ctypes.POINTER(_Buffer)]
    lib.frame3d_asset_info_json.restype = ctypes.c_int
    lib.frame3d_asset_to_glb.argtypes = [ctypes.c_void_p, ctypes.POINTER(_Buffer)]
    lib.frame3d_asset_to_glb.restype = ctypes.c_int
    lib.frame3d_inspect_file_json.argtypes = [ctypes.c_char_p, ctypes.POINTER(_Buffer)]
    lib.frame3d_inspect_file_json.restype = ctypes.c_int
    lib.frame3d_inspect_file_fast_json.argtypes = [ctypes.c_char_p, ctypes.POINTER(_Buffer)]
    lib.frame3d_inspect_file_fast_json.restype = ctypes.c_int
    lib.frame3d_inspect_memory_json.argtypes = [
        ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.c_char_p, ctypes.POINTER(_Buffer)
    ]
    lib.frame3d_inspect_memory_json.restype = ctypes.c_int
    lib.frame3d_inspect_file_quick.argtypes = [ctypes.c_char_p, ctypes.POINTER(_QuickInfo)]
    lib.frame3d_inspect_file_quick.restype = ctypes.c_int
    lib.frame3d_inspect_memory_quick.argtypes = [
        ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.c_char_p, ctypes.POINTER(_QuickInfo)
    ]
    lib.frame3d_inspect_memory_quick.restype = ctypes.c_int
    lib.frame3d_asset_destroy.argtypes = [ctypes.c_void_p]

    lib.frame3d_renderer_create.argtypes = [ctypes.POINTER(_RendererOptions), ctypes.POINTER(ctypes.c_void_p)]
    lib.frame3d_renderer_create.restype = ctypes.c_int
    lib.frame3d_renderer_adapter_info.argtypes = [ctypes.c_void_p, ctypes.POINTER(_AdapterInfo)]
    lib.frame3d_renderer_adapter_info.restype = ctypes.c_int
    lib.frame3d_renderer_render_rgba.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(_RenderOptions), ctypes.POINTER(_Image)
    ]
    lib.frame3d_renderer_render_rgba.restype = ctypes.c_int
    lib.frame3d_renderer_render_encoded.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(_RenderOptions),
        ctypes.c_int, ctypes.c_float, ctypes.POINTER(_Buffer)
    ]
    lib.frame3d_renderer_render_encoded.restype = ctypes.c_int
    lib.frame3d_encode_image.argtypes = [
        ctypes.POINTER(_Image), ctypes.c_int, ctypes.c_float, ctypes.POINTER(_Buffer)
    ]
    lib.frame3d_encode_image.restype = ctypes.c_int
    lib.frame3d_encode_animation.argtypes = [
        ctypes.POINTER(_Image), ctypes.c_size_t, ctypes.c_int,
        ctypes.c_float, ctypes.c_float, ctypes.c_uint16, ctypes.POINTER(_Buffer)
    ]
    lib.frame3d_encode_animation.restype = ctypes.c_int
    lib.frame3d_image_free.argtypes = [ctypes.POINTER(_Image)]
    lib.frame3d_buffer_free.argtypes = [ctypes.POINTER(_Buffer)]
    lib.frame3d_renderer_destroy.argtypes = [ctypes.c_void_p]

    _LIB = lib
    return lib


def _check(lib: ctypes.CDLL, status: int) -> None:
    if status != 0:
        msg = (lib.frame3d_last_error() or b"Frame3D error").decode("utf-8", errors="replace")
        raise Frame3DError(msg, status=status)


def version() -> str:
    return _load_library().frame3d_version().decode("utf-8")


@dataclass(frozen=True)
class QuickInfo:
    format: str
    vertex_count: int
    triangle_count: int
    mesh_count: int
    material_count: int
    texture_count: int
    animation_count: int
    bounds_size: tuple[float, float, float] | None


def inspect(path: str | os.PathLike[str], *, fast: bool = False) -> dict[str, Any]:
    """Metadata inspection (no GPU init). Set fast=True to skip binary buffers/textures on GLB/glTF/binary STL."""
    lib = _load_library()
    buf = _Buffer()
    fn = lib.frame3d_inspect_file_fast_json if fast else lib.frame3d_inspect_file_json
    _check(lib, fn(os.fsencode(path), ctypes.byref(buf)))
    try:
        raw = ctypes.string_at(buf.data, buf.size)
        return json.loads(raw.decode("utf-8"))
    finally:
        lib.frame3d_buffer_free(ctypes.byref(buf))


def inspect_bytes(data: bytes | bytearray | memoryview, label: str = "<memory>") -> dict[str, Any]:
    """Full metadata inspection from an in-memory buffer (no GPU init, no preview synthesis)."""
    lib = _load_library()
    raw = bytes(data)
    arr = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
    buf = _Buffer()
    _check(lib, lib.frame3d_inspect_memory_json(arr, len(raw), label.encode("utf-8"), ctypes.byref(buf)))
    try:
        text = ctypes.string_at(buf.data, buf.size)
        return json.loads(text.decode("utf-8"))
    finally:
        lib.frame3d_buffer_free(ctypes.byref(buf))


def _quick_info_from_c(info: _QuickInfo) -> QuickInfo:
    bounds = (
        (float(info.bounds_size[0]), float(info.bounds_size[1]), float(info.bounds_size[2]))
        if info.has_bounds
        else None
    )
    return QuickInfo(
        format=info.format.decode("utf-8", errors="replace"),
        vertex_count=int(info.vertex_count),
        triangle_count=int(info.triangle_count),
        mesh_count=int(info.mesh_count),
        material_count=int(info.material_count),
        texture_count=int(info.texture_count),
        animation_count=int(info.animation_count),
        bounds_size=bounds,
    )


def quick_info(path: str | os.PathLike[str]) -> QuickInfo:
    """Zero-JSON fast summary stats (vertices, triangles, textures, animations, bounds)."""
    lib = _load_library()
    info = _QuickInfo()
    info.struct_size = ctypes.sizeof(_QuickInfo)
    _check(lib, lib.frame3d_inspect_file_quick(os.fsencode(path), ctypes.byref(info)))
    return _quick_info_from_c(info)


def quick_info_bytes(data: bytes | bytearray | memoryview, label: str = "<memory>") -> QuickInfo:
    """Zero-JSON fast summary stats from an in-memory buffer."""
    lib = _load_library()
    raw = bytes(data)
    buf = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
    info = _QuickInfo()
    info.struct_size = ctypes.sizeof(_QuickInfo)
    _check(lib, lib.frame3d_inspect_memory_quick(buf, len(raw), label.encode("utf-8"), ctypes.byref(info)))
    return _quick_info_from_c(info)


@dataclass(frozen=True)
class AdapterInfo:
    name: str
    device: Device


@dataclass(frozen=True)
class RgbaImage:
    width: int
    height: int
    pixels: bytes

    def to_pil(self) -> Any:
        from PIL import Image  # type: ignore[import-not-found]
        return Image.frombytes("RGBA", (self.width, self.height), self.pixels)

    def to_numpy(self) -> Any:
        import numpy as np  # type: ignore[import-not-found]
        return np.frombuffer(self.pixels, dtype=np.uint8).reshape((self.height, self.width, 4))


class Asset:
    def __init__(self, handle: ctypes.c_void_p) -> None:
        self._lib = _load_library()
        self._handle = handle

    @classmethod
    def load(cls, path: str | os.PathLike[str]) -> Asset:
        lib = _load_library()
        handle = ctypes.c_void_p()
        _check(lib, lib.frame3d_asset_load_file(os.fsencode(path), ctypes.byref(handle)))
        return cls(handle)

    @classmethod
    def load_material(cls, path: str | os.PathLike[str], shape: str = "sphere", *,
                      material_index: int = 0, tiles: float = 1.0,
                      height_map: str | os.PathLike[str] | None = None, displacement: float = 0) -> Asset:
        """Create a reusable sphere, table, drape or folds preview asset."""
        lib = _load_library()
        handle = ctypes.c_void_p()
        _check(lib, lib.frame3d_asset_load_material(
            os.fsencode(path), shape.encode("utf-8"), material_index, tiles,
            None if height_map is None else os.fsencode(height_map), displacement, ctypes.byref(handle)))
        return cls(handle)

    @classmethod
    def from_bytes(cls, data: bytes | bytearray | memoryview, label: str = "<memory>") -> Asset:
        lib = _load_library()
        raw = bytes(data)
        buf = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
        handle = ctypes.c_void_p()
        _check(lib, lib.frame3d_asset_load_memory(buf, len(raw), label.encode("utf-8"), ctypes.byref(handle)))
        return cls(handle)

    def info(self) -> dict[str, Any]:
        buf = _Buffer()
        _check(self._lib, self._lib.frame3d_asset_info_json(self._handle, ctypes.byref(buf)))
        try:
            raw = ctypes.string_at(buf.data, buf.size)
            return json.loads(raw.decode("utf-8"))
        finally:
            self._lib.frame3d_buffer_free(ctypes.byref(buf))

    def to_glb(self) -> bytes:
        """Pack this asset (including external textures or imported formats) as a self-contained GLB."""
        buf = _Buffer()
        _check(self._lib, self._lib.frame3d_asset_to_glb(self._handle, ctypes.byref(buf)))
        try:
            return ctypes.string_at(buf.data, buf.size)
        finally:
            self._lib.frame3d_buffer_free(ctypes.byref(buf))

    def close(self) -> None:
        if self._handle:
            self._lib.frame3d_asset_destroy(self._handle)
            self._handle = ctypes.c_void_p()

    def __enter__(self) -> Asset:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def __del__(self) -> None:
        if getattr(self, "_handle", None):
            self.close()


def _parse_enum(enum_cls: type[IntEnum], value: IntEnum | str) -> int:
    if isinstance(value, IntEnum):
        return int(value)
    key = value.upper().replace("-", "_")
    if key == "ORTHO":
        key = "ORTHOGRAPHIC"
    elif key == "PERSP":
        key = "PERSPECTIVE"
    elif key == "JPG":
        key = "JPEG"
    try:
        return int(enum_cls[key])
    except KeyError as exc:
        raise ValueError(f"Unknown {enum_cls.__name__} value: {value!r}") from exc


def encode_image(
    image: RgbaImage,
    *,
    format: ImageFormat | str = ImageFormat.WEBP,
    quality: float = 85.0,
) -> bytes:
    """Encode an RgbaImage into PNG, WebP, JPEG, or GIF bytes."""
    lib = _load_library()
    raw = bytes(image.pixels)
    arr = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
    c_img = _Image(width=int(image.width), height=int(image.height), pixels=arr, byte_size=len(raw))
    buf = _Buffer()
    fmt = _parse_enum(ImageFormat, format)
    _check(lib, lib.frame3d_encode_image(ctypes.byref(c_img), fmt, float(quality), ctypes.byref(buf)))
    try:
        return ctypes.string_at(buf.data, buf.size)
    finally:
        lib.frame3d_buffer_free(ctypes.byref(buf))


def encode_animation(
    frames: Sequence[RgbaImage],
    *,
    format: ImageFormat | str = ImageFormat.WEBP,
    fps: float = 24.0,
    quality: float = 85.0,
    loop_count: int = 0,
) -> bytes:
    """Encode a sequence of RgbaImage frames into an animated WebP or looping GIF."""
    if not frames:
        raise ValueError("encode_animation requires at least one frame")
    lib = _load_library()
    c_frames = (_Image * len(frames))()
    keepalive: list[Any] = []
    for idx, frame in enumerate(frames):
        raw = bytes(frame.pixels)
        arr = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
        keepalive.append(arr)
        c_frames[idx].width = int(frame.width)
        c_frames[idx].height = int(frame.height)
        c_frames[idx].pixels = arr
        c_frames[idx].byte_size = len(raw)
    buf = _Buffer()
    fmt = _parse_enum(ImageFormat, format)
    _check(
        lib,
        lib.frame3d_encode_animation(
            c_frames, len(frames), fmt, float(fps), float(quality), int(loop_count), ctypes.byref(buf)
        ),
    )
    try:
        return ctypes.string_at(buf.data, buf.size)
    finally:
        lib.frame3d_buffer_free(ctypes.byref(buf))


class Renderer:
    def __init__(self, device: Device | str = Device.AUTO, max_texture_size: int = 0) -> None:
        self._lib = _load_library()
        opts = self._lib.frame3d_renderer_options_default()
        opts.device = _parse_enum(Device, device)
        opts.max_texture_size = int(max_texture_size)
        handle = ctypes.c_void_p()
        _check(self._lib, self._lib.frame3d_renderer_create(ctypes.byref(opts), ctypes.byref(handle)))
        self._handle = handle

    @property
    def adapter(self) -> AdapterInfo:
        info = _AdapterInfo()
        _check(self._lib, self._lib.frame3d_renderer_adapter_info(self._handle, ctypes.byref(info)))
        return AdapterInfo(name=info.name.decode("utf-8", errors="replace"), device=Device(info.device))

    def _build_options(
        self,
        *,
        size: int | tuple[int, int] = 256,
        preset: str | os.PathLike[str] | None = None,
        lighting: str | os.PathLike[str] | None = None,
        view: str | None = None,
        azimuth: float | None = None,
        elevation: float | None = None,
        zoom: float | None = None,
        padding: float | None = None,
        projection: Projection | str | None = None,
        fov: float | None = None,
        camera: dict[str, Any] | None = None,
        scene: int | None = None,
        clip: int | None = None,
        time: float = 0.0,
        variant: int | None = None,
        nodes: Sequence[int] | None = None,
        object_rotation: tuple[float, float, float] = (0.0, 0.0, 0.0),
        explode: float | None = None,
        explode_mode: ExplodeMode | str | None = None,
        lock_camera_pivot: bool = False,
        style: Style | str | None = None,
        style_base_color: tuple[float, float, float] | None = None,
        style_roughness: float | None = None,
        style_metallic: float | None = None,
        style_wire_color: tuple[float, float, float, float] | None = None,
        style_rim_color: tuple[float, float, float] | None = None,
        floor: FloorMode | str | None = None,
        floor_color: tuple[float, float, float] | None = None,
        floor_roughness: float | None = None,
        floor_clear_coat: float | None = None,
        floor_reflection: float | None = None,
        floor_shadow_opacity: float | None = None,
        floor_scale: float | None = None,
        floor_texture: str | os.PathLike[str] | None = None,
        floor_texture_repeat: float | None = None,
        floor_strip_color: tuple[float, float, float] | None = None,
        floor_strip_rect: tuple[float, float, float, float] | None = None,
        backdrop: BackdropMode | str | None = None,
        backdrop_top_or_center: tuple[float, float, float, float] | None = None,
        backdrop_bottom_or_edge: tuple[float, float, float, float] | None = None,
        backdrop_falloff: float | None = None,
        environment: str | os.PathLike[str] | None = None,
        indirect_intensity: float | None = None,
        indirect_rotation: float | None = None,
        shadow_map_size: int | None = None,
        shadow_softness: float | None = None,
        directional_lights: Sequence[dict[str, Any]] | None = None,
        spot_lights: Sequence[dict[str, Any]] | None = None,
        background: tuple[float, float, float, float] | None = None,
        transparent: bool = False,
        tone_mapper: ToneMapper | str | None = None,
        exposure: float | None = None,
        contrast: float | None = None,
        saturation: float | None = None,
        msaa: int | None = None,
        ssao: bool | None = None,
        ssao_intensity: float | None = None,
        ssao_radius: float | None = None,
        bloom: bool | None = None,
        bloom_strength: float | None = None,
        vignette: bool | None = None,
        vignette_strength: float | None = None,
        dof: bool | None = None,
        dof_strength: float | None = None,
    ) -> tuple[_RenderOptions, list[Any]]:
        opts = self._lib.frame3d_render_options_default()
        keepalive: list[Any] = []
        if isinstance(size, tuple):
            opts.width, opts.height = int(size[0]), int(size[1])
        else:
            opts.width = opts.height = int(size)
        if preset is not None:
            b = os.fsencode(preset)
            keepalive.append(b)
            opts.preset = b
        if lighting is not None:
            b = os.fsencode(lighting)
            keepalive.append(b)
            opts.lighting = b
        if view is not None:
            b = view.encode("utf-8")
            keepalive.append(b)
            opts.view = b
        mask = 0
        if azimuth is not None:
            opts.azimuth_degrees = float(azimuth)
            mask |= _OVERRIDE_AZIMUTH
        if elevation is not None:
            opts.elevation_degrees = float(elevation)
            mask |= _OVERRIDE_ELEVATION
        if zoom is not None:
            opts.zoom = float(zoom)
            mask |= _OVERRIDE_ZOOM
        if padding is not None:
            opts.padding = float(padding)
            mask |= _OVERRIDE_PADDING
        if projection is not None:
            opts.projection = _parse_enum(Projection, projection)
            mask |= _OVERRIDE_PROJECTION
        if fov is not None:
            opts.vertical_fov_degrees = float(fov)
            mask |= _OVERRIDE_FOV
        if camera is not None:
            opts.use_camera = 1
            for i in range(3):
                opts.camera.position[i] = float(camera["position"][i])
                opts.camera.target[i] = float(camera["target"][i])
                if "up" in camera:
                    opts.camera.up[i] = float(camera["up"][i])
            if "projection" in camera:
                opts.camera.projection = _parse_enum(Projection, camera["projection"])
            if "fov" in camera:
                opts.camera.vertical_fov_degrees = float(camera["fov"])
            if "orthographic_height" in camera:
                opts.camera.orthographic_height = float(camera["orthographic_height"])
            if "near" in camera:
                opts.camera.near_plane = float(camera["near"])
            if "far" in camera:
                opts.camera.far_plane = float(camera["far"])
        if scene is not None:
            opts.has_scene = 1
            opts.scene = int(scene)
        if clip is not None:
            opts.has_clip = 1
            opts.clip = int(clip)
        opts.time_seconds = float(time)
        if variant is not None:
            opts.has_variant = 1
            opts.variant = int(variant)
        if nodes:
            arr = (ctypes.c_size_t * len(nodes))(*[int(n) for n in nodes])
            keepalive.append(arr)
            opts.nodes = arr
            opts.node_count = len(nodes)
        for i in range(3):
            opts.object_rotation_degrees[i] = float(object_rotation[i])
        if explode is not None:
            opts.explode = float(explode)
            mask |= _OVERRIDE_EXPLODE
        if explode_mode is not None:
            opts.explode_mode = _parse_enum(ExplodeMode, explode_mode)
            mask |= _OVERRIDE_EXPLODE_MODE
        opts.lock_camera_pivot = 1 if lock_camera_pivot else 0
        if style is not None:
            opts.style = _parse_enum(Style, style)
            mask |= _OVERRIDE_STYLE
        if style_base_color is not None:
            for i in range(3):
                opts.style_base_color[i] = float(style_base_color[i])
            mask |= _OVERRIDE_STYLE_BASE_COLOR
        if style_roughness is not None:
            opts.style_roughness = float(style_roughness)
            mask |= _OVERRIDE_STYLE_ROUGHNESS
        if style_metallic is not None:
            opts.style_metallic = float(style_metallic)
            mask |= _OVERRIDE_STYLE_METALLIC
        if style_wire_color is not None:
            opts.has_style_wire_color = 1
            for i in range(4):
                opts.style_wire_color[i] = float(style_wire_color[i])
        if style_rim_color is not None:
            for i in range(3):
                opts.style_rim_color[i] = float(style_rim_color[i])
            mask |= _OVERRIDE_STYLE_RIM_COLOR
        if floor is not None:
            opts.floor_mode = _parse_enum(FloorMode, floor)
            mask |= _OVERRIDE_FLOOR_MODE
        if floor_color is not None:
            for i in range(3):
                opts.floor_color[i] = float(floor_color[i])
            mask |= _OVERRIDE_FLOOR_COLOR
        if floor_roughness is not None:
            opts.floor_roughness = float(floor_roughness)
            mask |= _OVERRIDE_FLOOR_ROUGHNESS
        if floor_clear_coat is not None:
            opts.floor_clear_coat = float(floor_clear_coat)
            mask |= _OVERRIDE_FLOOR_CLEAR_COAT
        if floor_reflection is not None:
            opts.floor_reflection = float(floor_reflection)
            mask |= _OVERRIDE_FLOOR_REFLECTION
        if floor_shadow_opacity is not None:
            opts.floor_shadow_opacity = float(floor_shadow_opacity)
            mask |= _OVERRIDE_FLOOR_SHADOW_OPACITY
        if floor_scale is not None:
            opts.floor_scale = float(floor_scale)
            mask |= _OVERRIDE_FLOOR_SCALE
        if floor_texture is not None:
            ft_bytes = os.fsencode(floor_texture)
            keepalive.append(ft_bytes)
            opts.floor_texture = ft_bytes
        if floor_texture_repeat is not None:
            opts.floor_texture_repeat = float(floor_texture_repeat)
            mask |= _OVERRIDE_FLOOR_TEXTURE_REPEAT
        if floor_strip_color is not None:
            for i in range(3):
                opts.floor_strip_color[i] = float(floor_strip_color[i])
            mask |= _OVERRIDE_FLOOR_STRIP_COLOR
        if floor_strip_rect is not None:
            for i in range(4):
                opts.floor_strip_rect[i] = float(floor_strip_rect[i])
            mask |= _OVERRIDE_FLOOR_STRIP_RECT
        if backdrop is not None:
            opts.backdrop_mode = _parse_enum(BackdropMode, backdrop)
            mask |= _OVERRIDE_BACKDROP_MODE
        if backdrop_top_or_center is not None:
            for i in range(4):
                opts.backdrop_top_or_center[i] = float(backdrop_top_or_center[i])
            mask |= _OVERRIDE_BACKDROP_TOP
        if backdrop_bottom_or_edge is not None:
            for i in range(4):
                opts.backdrop_bottom_or_edge[i] = float(backdrop_bottom_or_edge[i])
            mask |= _OVERRIDE_BACKDROP_BOTTOM
        if backdrop_falloff is not None:
            opts.backdrop_falloff = float(backdrop_falloff)
            mask |= _OVERRIDE_BACKDROP_FALLOFF
        if environment is not None:
            env_bytes = os.fsencode(environment)
            keepalive.append(env_bytes)
            opts.environment = env_bytes
            mask |= _OVERRIDE_ENVIRONMENT
        if indirect_intensity is not None:
            opts.indirect_intensity = float(indirect_intensity)
            mask |= _OVERRIDE_INDIRECT_INTENSITY
        if indirect_rotation is not None:
            opts.indirect_rotation_degrees = float(indirect_rotation)
            mask |= _OVERRIDE_INDIRECT_ROTATION
        if shadow_map_size is not None:
            opts.shadow_map_size = int(shadow_map_size)
            mask |= _OVERRIDE_SHADOW_MAP_SIZE
        if shadow_softness is not None:
            opts.shadow_softness = float(shadow_softness)
            mask |= _OVERRIDE_SHADOW_SOFTNESS
        if directional_lights:
            arr = (_DirectionalLight * len(directional_lights))()
            for idx, dl in enumerate(directional_lights):
                for j in range(3):
                    arr[idx].direction[j] = float(dl["direction"][j])
                    arr[idx].color[j] = float(dl.get("color", (1.0, 1.0, 1.0))[j])
                arr[idx].intensity = float(dl.get("intensity", 65000.0))
                arr[idx].cast_shadows = 1 if dl.get("cast_shadows", False) else 0
            keepalive.append(arr)
            opts.directional_lights = arr
            opts.directional_light_count = len(directional_lights)
        if spot_lights:
            arr = (_SpotLight * len(spot_lights))()
            for idx, sl in enumerate(spot_lights):
                for j in range(3):
                    arr[idx].position[j] = float(sl["position"][j])
                    arr[idx].target[j] = float(sl.get("target", (0.0, 0.0, 0.0))[j])
                    arr[idx].color[j] = float(sl.get("color", (1.0, 1.0, 1.0))[j])
                arr[idx].intensity = float(sl.get("intensity", 90000.0))
                arr[idx].falloff = float(sl.get("falloff", 5.5))
                arr[idx].inner_cone_degrees = float(sl.get("inner_cone_degrees", 18.0))
                arr[idx].outer_cone_degrees = float(sl.get("outer_cone_degrees", 44.0))
                arr[idx].cast_shadows = 1 if sl.get("cast_shadows", False) else 0
            keepalive.append(arr)
            opts.spot_lights = arr
            opts.spot_light_count = len(spot_lights)
        if background is not None:
            for i in range(4):
                opts.background[i] = float(background[i])
            mask |= _OVERRIDE_BACKGROUND
        opts.transparent = 1 if transparent else 0
        if tone_mapper is not None:
            opts.tone_mapper = _parse_enum(ToneMapper, tone_mapper)
            mask |= _OVERRIDE_TONE_MAPPER
        if exposure is not None:
            opts.exposure = float(exposure)
            mask |= _OVERRIDE_EXPOSURE
        if contrast is not None:
            opts.contrast = float(contrast)
            mask |= _OVERRIDE_CONTRAST
        if saturation is not None:
            opts.saturation = float(saturation)
            mask |= _OVERRIDE_SATURATION
        if msaa is not None:
            opts.msaa = int(msaa)
            mask |= _OVERRIDE_MSAA
        if ssao is not None:
            opts.ssao = 1 if ssao else 0
            mask |= _OVERRIDE_SSAO
        if ssao_intensity is not None:
            opts.ssao_intensity = float(ssao_intensity)
            mask |= _OVERRIDE_SSAO_INTENSITY
        if ssao_radius is not None:
            opts.ssao_radius = float(ssao_radius)
            mask |= _OVERRIDE_SSAO_RADIUS
        if bloom is not None:
            opts.bloom = 1 if bloom else 0
            mask |= _OVERRIDE_BLOOM
        if bloom_strength is not None:
            opts.bloom_strength = float(bloom_strength)
            mask |= _OVERRIDE_BLOOM_STRENGTH
        if vignette is not None:
            opts.vignette = 1 if vignette else 0
            mask |= _OVERRIDE_VIGNETTE
        if vignette_strength is not None:
            opts.vignette_strength = float(vignette_strength)
            mask |= _OVERRIDE_VIGNETTE_STRENGTH
        if dof is not None:
            opts.dof = 1 if dof else 0
            mask |= _OVERRIDE_DOF
        if dof_strength is not None:
            opts.dof_strength = float(dof_strength)
            mask |= _OVERRIDE_DOF_STRENGTH
        opts.override_mask = mask
        return opts, keepalive

    def render_rgba(self, asset: Asset, **kwargs: Any) -> RgbaImage:
        opts, _keepalive = self._build_options(**kwargs)
        img = _Image()
        _check(self._lib, self._lib.frame3d_renderer_render_rgba(self._handle, asset._handle, ctypes.byref(opts), ctypes.byref(img)))
        try:
            return RgbaImage(width=img.width, height=img.height, pixels=ctypes.string_at(img.pixels, img.byte_size))
        finally:
            self._lib.frame3d_image_free(ctypes.byref(img))

    def render_bytes(
        self,
        asset: Asset,
        *,
        format: ImageFormat | str = ImageFormat.WEBP,
        quality: float | None = None,
        webp_quality: float = 85.0,
        **kwargs: Any,
    ) -> bytes:
        opts, _keepalive = self._build_options(**kwargs)
        buf = _Buffer()
        fmt = _parse_enum(ImageFormat, format)
        q = float(quality) if quality is not None else (90.0 if fmt == int(ImageFormat.JPEG) else float(webp_quality))
        _check(
            self._lib,
            self._lib.frame3d_renderer_render_encoded(
                self._handle, asset._handle, ctypes.byref(opts), fmt, q, ctypes.byref(buf)
            ),
        )
        try:
            return ctypes.string_at(buf.data, buf.size)
        finally:
            self._lib.frame3d_buffer_free(ctypes.byref(buf))

    def render_file(self, asset: Asset, output_path: str | os.PathLike[str], **kwargs: Any) -> Path:
        out = Path(output_path)
        ext = out.suffix.lower()
        default_fmt = (
            ImageFormat.PNG if ext == ".png"
            else ImageFormat.JPEG if ext in (".jpg", ".jpeg")
            else ImageFormat.GIF if ext == ".gif"
            else ImageFormat.WEBP
        )
        fmt = kwargs.pop("format", default_fmt)
        data = self.render_bytes(asset, format=fmt, **kwargs)
        out.write_bytes(data)
        return out

    def close(self) -> None:
        if self._handle:
            self._lib.frame3d_renderer_destroy(self._handle)
            self._handle = ctypes.c_void_p()

    def __enter__(self) -> Renderer:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def __del__(self) -> None:
        if getattr(self, "_handle", None):
            self.close()
