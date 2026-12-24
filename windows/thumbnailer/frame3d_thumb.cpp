#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winnls.h>
#include <objbase.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>

#include <frame3d/frame3d_c.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

// {A84C2C7E-9B42-4B6D-8F0A-5D2E3F1C904B} — isolated stream handler for self-contained formats
static constexpr CLSID CLSID_Frame3DThumbnailProvider = {
    0xa84c2c7e, 0x9b42, 0x4b6d, {0x8f, 0x0a, 0x5d, 0x2e, 0x3f, 0x1c, 0x90, 0x4b}
};
static constexpr wchar_t kThumbClsidString[] = L"{A84C2C7E-9B42-4B6D-8F0A-5D2E3F1C904B}";

// {B47E9C21-6A38-4D1F-9E52-7C8A4B1D3E6F} — file-path handler for multi-file formats (.gltf, .obj, .fbx, .usd*)
static constexpr CLSID CLSID_Frame3DFileThumbnailProvider = {
    0xb47e9c21, 0x6a38, 0x4d1f, {0x9e, 0x52, 0x7c, 0x8a, 0x4b, 0x1d, 0x3e, 0x6f}
};
static constexpr wchar_t kFileThumbClsidString[] = L"{B47E9C21-6A38-4D1F-9E52-7C8A4B1D3E6F}";

// {B4E7D92A-6C31-4F82-A19E-7D4C2B5E8A10}
static constexpr CLSID CLSID_Frame3DPropertyHandler = {
    0xb4e7d92a, 0x6c31, 0x4f82, {0xa1, 0x9e, 0x7d, 0x4c, 0x2b, 0x5e, 0x8a, 0x10}
};
static constexpr wchar_t kPropClsidString[] = L"{B4E7D92A-6C31-4F82-A19E-7D4C2B5E8A10}";

// {8F5D2A1C-4E7B-49A3-9C12-3D6E8F0B4A21} — matches frame3d.propdesc
static constexpr GUID FMTID_Frame3D = {
    0x8f5d2a1c, 0x4e7b, 0x49a3, {0x9c, 0x12, 0x3d, 0x6e, 0x8f, 0x0b, 0x4a, 0x21}
};
static constexpr PROPERTYKEY PKEY_Frame3D_TriangleCount = {FMTID_Frame3D, 2};
static constexpr PROPERTYKEY PKEY_Frame3D_VertexCount = {FMTID_Frame3D, 3};
static constexpr PROPERTYKEY PKEY_Frame3D_TextureCount = {FMTID_Frame3D, 4};
static constexpr PROPERTYKEY PKEY_Frame3D_AnimationCount = {FMTID_Frame3D, 5};
static constexpr PROPERTYKEY PKEY_Frame3D_Dimensions = {FMTID_Frame3D, 6};

static constexpr wchar_t kThumbnailShellExGuid[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";
// Self-contained formats can run safely in Windows' isolated stream surrogate.
static constexpr const wchar_t* kStreamExtensions[] = {
    L".glb", L".stl", L".ply", L".3mf", L".usdz"
};
// Formats that reference external sibling files (.bin, .mtl, textures/) require a filesystem path.
static constexpr const wchar_t* kFileExtensions[] = {
    L".gltf", L".obj", L".fbx", L".usd", L".usda", L".usdc"
};
static constexpr const wchar_t* kSupportedExtensions[] = {
    L".glb", L".gltf", L".obj", L".fbx", L".stl", L".ply", L".3mf",
    L".usdz", L".usd", L".usda", L".usdc"
};
static constexpr std::size_t kMaxStreamBytes = 256u * 1024 * 1024;
static constexpr std::size_t kMaxPropStreamBytes = 128u * 1024 * 1024;
static constexpr std::uint32_t kGlbJsonChunkType = 0x4E4F534Au;

std::filesystem::path module_directory();

struct ThumbnailConfig {
    frame3d_style_t style = FRAME3D_STYLE_PBR;
    bool shadow = true;
    double azimuth = 32.0;
    double elevation = 16.0;
    std::size_t max_file_bytes = kMaxStreamBytes;
};

// Optional user config at %LOCALAPPDATA%\Frame3D\thumbnail.json (or next to DLL); auto-reloads on mtime change.
// Supported keys: "style" (any of the 17 built-in styles), "shadow" (true|false),
// "azimuth" (degrees), "elevation" (degrees), "max_file_mb" (16..1024).
ThumbnailConfig load_thumbnail_config() {
    static std::mutex cfg_mu;
    static std::filesystem::path cached_path;
    static std::filesystem::file_time_type cached_mtime{};
    static bool has_cached = false;
    static ThumbnailConfig cached{};

    std::lock_guard<std::mutex> lock(cfg_mu);
    std::error_code ec;
    std::filesystem::path cfg_path;
    if (const wchar_t* local_app = _wgetenv(L"LOCALAPPDATA"); local_app && *local_app) {
        const auto user_cfg = std::filesystem::path(local_app) / L"Frame3D" / L"thumbnail.json";
        if (std::filesystem::is_regular_file(user_cfg, ec)) cfg_path = user_cfg;
    }
    if (cfg_path.empty()) {
        const auto dll_cfg = module_directory() / L"thumbnail.json";
        if (std::filesystem::is_regular_file(dll_cfg, ec)) cfg_path = dll_cfg;
    }
    if (cfg_path.empty()) {
        has_cached = false;
        cached_path.clear();
        cached = ThumbnailConfig{};
        return cached;
    }
    const auto mtime = std::filesystem::last_write_time(cfg_path, ec);
    if (!ec && has_cached && cfg_path == cached_path && mtime == cached_mtime) return cached;

    ThumbnailConfig cfg{};
    std::ifstream in(cfg_path);
    if (in) {
        std::string text((std::istreambuf_iterator<char>(in)), {});
        auto find_val = [&](const char* key) -> std::string {
            const std::string needle = std::string("\"") + key + "\"";
            const auto pos = text.find(needle);
            if (pos == std::string::npos) return {};
            auto colon = text.find(':', pos + needle.size());
            if (colon == std::string::npos) return {};
            ++colon;
            while (colon < text.size() && (text[colon] == ' ' || text[colon] == '\t' || text[colon] == '\r' || text[colon] == '\n')) ++colon;
            if (colon >= text.size()) return {};
            if (text[colon] == '"') {
                const auto end = text.find('"', colon + 1);
                return end == std::string::npos ? std::string{} : text.substr(colon + 1, end - colon - 1);
            }
            auto end = colon;
            while (end < text.size() && text[end] != ',' && text[end] != '}' && text[end] != '\n' && text[end] != '\r' && text[end] != ' ') ++end;
            return text.substr(colon, end - colon);
        };
        const std::string st = find_val("style");
        if (st == "clay") cfg.style = FRAME3D_STYLE_CLAY;
        else if (st == "wireframe") cfg.style = FRAME3D_STYLE_WIREFRAME;
        else if (st == "clay-wire") cfg.style = FRAME3D_STYLE_CLAY_WIRE;
        else if (st == "normals") cfg.style = FRAME3D_STYLE_NORMALS;
        else if (st == "toon") cfg.style = FRAME3D_STYLE_TOON;
        else if (st == "uv-checker") cfg.style = FRAME3D_STYLE_UV_CHECKER;
        else if (st == "parts") cfg.style = FRAME3D_STYLE_PARTS;
        else if (st == "part-id") cfg.style = FRAME3D_STYLE_PART_ID;
        else if (st == "xray") cfg.style = FRAME3D_STYLE_XRAY;
        else if (st == "zebra") cfg.style = FRAME3D_STYLE_ZEBRA;
        else if (st == "matcap") cfg.style = FRAME3D_STYLE_MATCAP;
        else if (st == "depth") cfg.style = FRAME3D_STYLE_DEPTH;
        else if (st == "depth-color") cfg.style = FRAME3D_STYLE_DEPTH_COLOR;
        else if (st == "silhouette") cfg.style = FRAME3D_STYLE_SILHOUETTE;
        else if (st == "linework") cfg.style = FRAME3D_STYLE_LINEWORK;
        else if (st == "blueprint") cfg.style = FRAME3D_STYLE_BLUEPRINT;
        else if (st == "pbr") cfg.style = FRAME3D_STYLE_PBR;

        const std::string sh = find_val("shadow");
        if (sh == "false" || sh == "0") cfg.shadow = false;
        else if (sh == "true" || sh == "1") cfg.shadow = true;

        try {
            const std::string az = find_val("azimuth");
            if (!az.empty()) cfg.azimuth = std::clamp(std::stod(az), -360.0, 360.0);
            const std::string el = find_val("elevation");
            if (!el.empty()) cfg.elevation = std::clamp(std::stod(el), -85.0, 85.0);
            const std::string mb = find_val("max_file_mb");
            if (!mb.empty()) {
                const auto clamped_mb = std::clamp<std::size_t>(static_cast<std::size_t>(std::stoull(mb)), 16u, 1024u);
                cfg.max_file_bytes = clamped_mb * 1024u * 1024u;
            }
        } catch (...) {
            // Keep defaults on malformed numbers.
        }
    }
    cached = cfg;
    cached_path = cfg_path;
    cached_mtime = mtime;
    has_cached = true;
    return cached;
}

HINSTANCE g_module = nullptr;
std::atomic<long> g_dll_refs{0};

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::filesystem::path module_directory() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(g_module, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size()) {
            buf.resize(len);
            return std::filesystem::path(buf).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
}

bool ensure_frame3d_loaded() {
    static HMODULE loaded = []() -> HMODULE {
        const auto dll_path = module_directory() / L"frame3d.dll";
        if (HMODULE h = LoadLibraryExW(
                dll_path.c_str(), nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
            return h;
        }
        return LoadLibraryW(L"frame3d.dll");
    }();
    return loaded != nullptr;
}

std::string resolve_thumbnail_environment() {
    const auto base = module_directory();
    // Prefer prefiltered studio.ktx (~2 ms load vs ~900 ms runtime IBL prefilter) so cold Explorer thumbs pop instantly.
    for (const auto& candidate : {
             base / "share" / "frame3d" / "environments" / "studio.ktx",
             base.parent_path() / "share" / "frame3d" / "environments" / "studio.ktx",
             base / "share" / "frame3d" / "environments" / "photo-studio.jpg",
             base.parent_path() / "share" / "frame3d" / "environments" / "photo-studio.jpg",
         }) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return wide_to_utf8(candidate.wstring());
        }
    }
    return "procedural:showroom";
}

std::uint32_t read_le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::wstring locale_info_or(LCTYPE field, const wchar_t* fallback) {
    wchar_t buf[16]{};
    const int n = GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, field, buf, static_cast<int>(std::size(buf)));
    return (n > 1) ? std::wstring(buf, static_cast<std::size_t>(n - 1)) : std::wstring(fallback);
}

std::wstring format_grouped_u64(std::uint64_t value) {
    const std::wstring raw = std::to_wstring(value);
    const std::wstring sep = locale_info_or(LOCALE_STHOUSAND, L",");
    std::wstring out;
    out.reserve(raw.size() + (raw.size() / 3) * sep.size());
    const std::size_t n = raw.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0 && (n - i) % 3 == 0) out += sep;
        out.push_back(raw[i]);
    }
    return out;
}

std::wstring format_dimension_number(double v, const std::wstring& decimal_sep) {
    wchar_t buf[32]{};
    if (!std::isfinite(v)) return L"0";
    if (std::fabs(v) >= 100.0) std::swprintf(buf, 32, L"%.0f", v);
    else if (std::fabs(v) >= 10.0) std::swprintf(buf, 32, L"%.1f", v);
    else std::swprintf(buf, 32, L"%.2f", v);
    std::wstring s(buf);
    if (decimal_sep != L".") {
        if (const auto dot = s.find(L'.'); dot != std::wstring::npos) {
            s.replace(dot, 1, decimal_sep);
        }
    }
    return s;
}

std::wstring format_dimensions(const double size[3], bool meters) {
    const std::wstring dec = locale_info_or(LOCALE_SDECIMAL, L".");
    std::wstring out = format_dimension_number(size[0], dec) + L" \u00D7 " +
                       format_dimension_number(size[1], dec) + L" \u00D7 " +
                       format_dimension_number(size[2], dec);
    if (meters) out += L" m";
    return out;
}

// Dedicated single-thread Vulkan renderer worker with automatic idle teardown (30s).
class RenderWorker {
public:
    static RenderWorker& instance() {
        static RenderWorker worker;
        return worker;
    }

    struct Task {
        std::string file_path;
        std::string stream_label;
        std::vector<std::uint8_t> memory_bytes;
        std::uint32_t size = 256;
        HBITMAP bitmap = nullptr;
        bool done = false;
        bool ok = false;
    };

    bool render(Task& task) {
        std::unique_lock<std::mutex> lock(mu_);
        if (stopping_) return false;
        while (busy_ && !stopping_) {
            idle_cv_.wait(lock);
        }
        if (stopping_) return false;
        busy_ = true;
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { run_loop(); });
        }
        current_ = &task;
        work_cv_.notify_one();
        done_cv_.wait(lock, [&] { return task.done || stopping_; });
        const bool ok = task.ok;
        busy_ = false;
        idle_cv_.notify_one();
        return ok;
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stopping_ = true;
            work_cv_.notify_all();
            idle_cv_.notify_all();
            done_cv_.notify_all();
        }
        if (thread_.joinable()) thread_.join();
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = false;
    }

private:
    static HBITMAP rgba_to_hbitmap(const frame3d_image_t& img) {
        if (!img.pixels || img.width == 0 || img.height == 0) return nullptr;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(img.width);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(img.height); // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits) {
            if (bmp) DeleteObject(bmp);
            return nullptr;
        }
        // Convert straight-alpha RGBA8 -> premultiplied BGRA8 (WTSAT_ARGB).
        auto* dst = static_cast<std::uint8_t*>(bits);
        const std::uint8_t* src = img.pixels;
        const std::size_t pixel_count = static_cast<std::size_t>(img.width) * img.height;
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const std::uint32_t r = src[i * 4 + 0];
            const std::uint32_t g = src[i * 4 + 1];
            const std::uint32_t b = src[i * 4 + 2];
            const std::uint32_t a = src[i * 4 + 3];
            dst[i * 4 + 0] = static_cast<std::uint8_t>((b * a + 127u) / 255u);
            dst[i * 4 + 1] = static_cast<std::uint8_t>((g * a + 127u) / 255u);
            dst[i * 4 + 2] = static_cast<std::uint8_t>((r * a + 127u) / 255u);
            dst[i * 4 + 3] = static_cast<std::uint8_t>(a);
        }
        return bmp;
    }

    void run_loop() {
        const bool has_core = ensure_frame3d_loaded();
        frame3d_renderer_t* renderer = nullptr;
        const std::string env_path = resolve_thumbnail_environment();

        // Calibrated studio key + cool rim lighting for crisp 3D thumbnails.
        const std::array<frame3d_directional_light_t, 2> studio_lights = {{
            {{-0.38, -0.86, -0.35}, {1.0f, 0.98f, 0.96f}, 44000.0f, 1},
            {{0.65, -0.45, 0.60}, {0.84f, 0.90f, 1.0f}, 20000.0f, 0},
        }};

        for (;;) {
            Task* task = nullptr;
            {
                std::unique_lock<std::mutex> lock(mu_);
                while (!current_ && !stopping_) {
                    const bool woke = work_cv_.wait_for(
                        lock, std::chrono::seconds(30), [&] { return current_ != nullptr || stopping_; });
                    if (!woke && renderer) {
                        frame3d_renderer_destroy(renderer);
                        renderer = nullptr;
                    }
                }
                if (stopping_) break;
                task = current_;
                current_ = nullptr;
            }
            if (!task) continue;

            if (has_core && !renderer) {
                auto ropts = frame3d_renderer_options_default();
                ropts.device = FRAME3D_DEVICE_AUTO;
                ropts.max_texture_size = 1024;
                frame3d_renderer_create(&ropts, &renderer);
            }

            HBITMAP result_bmp = nullptr;
            if (renderer) {
                frame3d_asset_t* asset = nullptr;
                frame3d_status_t st = FRAME3D_ERR_RUNTIME;
                if (!task->file_path.empty()) {
                    st = frame3d_asset_load_file(task->file_path.c_str(), &asset);
                } else if (!task->memory_bytes.empty()) {
                    const char* label = task->stream_label.empty() ? "<stream>" : task->stream_label.c_str();
                    st = frame3d_asset_load_memory(
                        task->memory_bytes.data(), task->memory_bytes.size(), label, &asset);
                }
                if (st == FRAME3D_OK && asset) {
                    const ThumbnailConfig cfg = load_thumbnail_config();
                    auto opts = frame3d_render_options_default();
                    opts.width = std::clamp<std::uint32_t>(task->size, 32u, 1024u);
                    opts.height = opts.width;
                    opts.azimuth_degrees = cfg.azimuth;
                    opts.elevation_degrees = cfg.elevation;
                    opts.projection = FRAME3D_PROJECTION_PERSPECTIVE;
                    opts.vertical_fov_degrees = 34.0;
                    opts.padding = 1.12;
                    opts.style = cfg.style;
                    opts.transparent = 1;
                    opts.floor_mode = cfg.shadow ? FRAME3D_FLOOR_SHADOW_CATCHER : FRAME3D_FLOOR_NONE;
                    opts.floor_shadow_opacity = 0.42f;
                    opts.shadow_map_size = 1024;
                    opts.shadow_softness = 0.08f;
                    opts.indirect_intensity = 24000.0f;
                    opts.directional_lights = studio_lights.data();
                    opts.directional_light_count = studio_lights.size();
                    opts.msaa = 4;
                    opts.ssao = 1;
                    opts.ssao_intensity = 1.15f;
                    opts.ssao_radius = 0.22f;
                    opts.tone_mapper = FRAME3D_TONE_MAPPER_AGX;
                    opts.exposure = 0.05f;
                    opts.contrast = 1.05f;
                    opts.saturation = 1.04f;
                    if (!env_path.empty()) opts.environment = env_path.c_str();

                    frame3d_image_t img{};
                    if (frame3d_renderer_render_rgba(renderer, asset, &opts, &img) == FRAME3D_OK) {
                        result_bmp = rgba_to_hbitmap(img);
                        frame3d_image_free(&img);
                    }
                    frame3d_asset_destroy(asset);
                }
            }

            {
                std::lock_guard<std::mutex> lock(mu_);
                task->bitmap = result_bmp;
                task->ok = (result_bmp != nullptr);
                task->done = true;
            }
            done_cv_.notify_all();
        }

        if (renderer) frame3d_renderer_destroy(renderer);
    }

    std::mutex mu_;
    std::condition_variable work_cv_;
    std::condition_variable done_cv_;
    std::condition_variable idle_cv_;
    std::thread thread_;
    Task* current_ = nullptr;
    bool busy_ = false;
    bool stopping_ = false;
};

// ============================================================================
// 1. Thumbnail Provider (IThumbnailProvider)
// ============================================================================
class Frame3DThumbnailProvider final
    : public IThumbnailProvider,
      public IInitializeWithItem,
      public IInitializeWithStream {
public:
    Frame3DThumbnailProvider() { g_dll_refs.fetch_add(1, std::memory_order_relaxed); }
    ~Frame3DThumbnailProvider() { g_dll_refs.fetch_sub(1, std::memory_order_relaxed); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IThumbnailProvider)) {
            *ppv = static_cast<IThumbnailProvider*>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithItem)) {
            *ppv = static_cast<IInitializeWithItem*>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithStream)) {
            *ppv = static_cast<IInitializeWithStream*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(refs_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        const long next = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) delete this;
        return static_cast<ULONG>(next);
    }

    IFACEMETHODIMP Initialize(IShellItem* psi, DWORD /*grfMode*/) override {
        if (initialized_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!psi) return E_INVALIDARG;
        PWSTR raw_path = nullptr;
        const HRESULT hr = psi->GetDisplayName(SIGDN_FILESYSPATH, &raw_path);
        if (FAILED(hr) || !raw_path) return hr;
        file_path_ = wide_to_utf8(raw_path);
        CoTaskMemFree(raw_path);
        initialized_ = true;
        return S_OK;
    }

    IFACEMETHODIMP Initialize(IStream* pstream, DWORD /*grfMode*/) override {
        if (initialized_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!pstream) return E_INVALIDARG;
        const std::size_t max_bytes = load_thumbnail_config().max_file_bytes;
        STATSTG stat{};
        if (SUCCEEDED(pstream->Stat(&stat, STATFLAG_DEFAULT))) {
            if (stat.pwcsName) {
                stream_label_ = wide_to_utf8(stat.pwcsName);
                CoTaskMemFree(stat.pwcsName);
            }
            if (stat.cbSize.QuadPart == 0 || stat.cbSize.QuadPart > max_bytes) {
                return E_FAIL;
            }
            stream_bytes_.reserve(static_cast<std::size_t>(stat.cbSize.QuadPart));
        }
        std::uint8_t chunk[65536];
        for (;;) {
            ULONG read = 0;
            const HRESULT hr = pstream->Read(chunk, sizeof(chunk), &read);
            if (FAILED(hr)) return hr;
            if (read == 0) break;
            if (stream_bytes_.size() + read > max_bytes) return E_FAIL;
            stream_bytes_.insert(stream_bytes_.end(), chunk, chunk + read);
        }
        initialized_ = true;
        return S_OK;
    }

    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp || !pdwAlpha) return E_POINTER;
        *phbmp = nullptr;
        *pdwAlpha = WTSAT_UNKNOWN;
        if (!initialized_) return E_UNEXPECTED;

        RenderWorker::Task task;
        task.file_path = std::move(file_path_);
        task.stream_label = std::move(stream_label_);
        task.memory_bytes = std::move(stream_bytes_);
        task.size = cx;
        if (!RenderWorker::instance().render(task) || !task.bitmap) {
            return E_FAIL;
        }
        *phbmp = task.bitmap;
        *pdwAlpha = WTSAT_ARGB;
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
    bool initialized_ = false;
    std::string file_path_;
    std::string stream_label_;
    std::vector<std::uint8_t> stream_bytes_;
};

// File-path Thumbnail Provider for multi-file formats (.gltf, .obj, .fbx, .usd/.usda/.usdc)
// that need access to external sibling .bin, .mtl, and texture files on disk.
// Intentionally omits IInitializeWithStream so Windows Shell calls IInitializeWithItem / IInitializeWithFile.
class Frame3DFileThumbnailProvider final
    : public IThumbnailProvider,
      public IInitializeWithItem,
      public IInitializeWithFile {
public:
    Frame3DFileThumbnailProvider() { g_dll_refs.fetch_add(1, std::memory_order_relaxed); }
    ~Frame3DFileThumbnailProvider() { g_dll_refs.fetch_sub(1, std::memory_order_relaxed); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IThumbnailProvider)) {
            *ppv = static_cast<IThumbnailProvider*>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithItem)) {
            *ppv = static_cast<IInitializeWithItem*>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithFile)) {
            *ppv = static_cast<IInitializeWithFile*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(refs_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        const long next = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) delete this;
        return static_cast<ULONG>(next);
    }

    IFACEMETHODIMP Initialize(IShellItem* psi, DWORD /*grfMode*/) override {
        if (initialized_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!psi) return E_INVALIDARG;
        PWSTR raw_path = nullptr;
        const HRESULT hr = psi->GetDisplayName(SIGDN_FILESYSPATH, &raw_path);
        if (FAILED(hr) || !raw_path) return hr;
        file_path_ = wide_to_utf8(raw_path);
        CoTaskMemFree(raw_path);
        initialized_ = true;
        return S_OK;
    }

    IFACEMETHODIMP Initialize(LPCWSTR pszFilePath, DWORD /*grfMode*/) override {
        if (initialized_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!pszFilePath || !*pszFilePath) return E_INVALIDARG;
        file_path_ = wide_to_utf8(pszFilePath);
        initialized_ = true;
        return S_OK;
    }

    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp || !pdwAlpha) return E_POINTER;
        *phbmp = nullptr;
        *pdwAlpha = WTSAT_UNKNOWN;
        if (!initialized_ || file_path_.empty()) return E_UNEXPECTED;

        RenderWorker::Task task;
        task.file_path = std::move(file_path_);
        task.size = cx;
        if (!RenderWorker::instance().render(task) || !task.bitmap) {
            return E_FAIL;
        }
        *phbmp = task.bitmap;
        *pdwAlpha = WTSAT_ARGB;
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
    bool initialized_ = false;
    std::string file_path_;
};

// ============================================================================
// 2. Shell Property Handler (IPropertyStore — Explorer Columns, Sorting, Tips)
// ============================================================================
class Frame3DPropertyHandler final
    : public IPropertyStore,
      public IPropertyStoreCapabilities,
      public IInitializeWithStream,
      public IInitializeWithFile {
public:
    Frame3DPropertyHandler() { g_dll_refs.fetch_add(1, std::memory_order_relaxed); }
    ~Frame3DPropertyHandler() {
        for (auto& kv : props_) PropVariantClear(&kv.second);
        g_dll_refs.fetch_sub(1, std::memory_order_relaxed);
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPropertyStore)) {
            *ppv = static_cast<IPropertyStore*>(this);
        } else if (IsEqualIID(riid, IID_IPropertyStoreCapabilities)) {
            *ppv = static_cast<IPropertyStoreCapabilities*>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithStream)) {
            *ppv = static_cast<IInitializeWithStream*>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithFile)) {
            *ppv = static_cast<IInitializeWithFile*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(refs_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        const long next = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) delete this;
        return static_cast<ULONG>(next);
    }

    IFACEMETHODIMP Initialize(LPCWSTR pszFilePath, DWORD /*grfMode*/) override {
        if (initialized_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!pszFilePath || !ensure_frame3d_loaded()) return E_FAIL;
        frame3d_quick_info_t info{};
        info.struct_size = sizeof(info);
        const std::string utf8 = wide_to_utf8(pszFilePath);
        if (frame3d_inspect_file_quick(utf8.c_str(), &info) != FRAME3D_OK) {
            return E_FAIL;
        }
        populate(info);
        initialized_ = true;
        return S_OK;
    }

    IFACEMETHODIMP Initialize(IStream* pstream, DWORD /*grfMode*/) override {
        if (initialized_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!pstream || !ensure_frame3d_loaded()) return E_FAIL;

        std::string label = "<stream>";
        std::uint64_t total_size = 0;
        STATSTG stat{};
        if (SUCCEEDED(pstream->Stat(&stat, STATFLAG_DEFAULT))) {
            total_size = stat.cbSize.QuadPart;
            if (stat.pwcsName) {
                label = wide_to_utf8(stat.pwcsName);
                CoTaskMemFree(stat.pwcsName);
            }
        }

        // Fast header-first read: for .glb read ONLY the JSON chunk (typically 2-50 KB instead of 60+ MB!).
        std::array<std::uint8_t, 84> head{};
        ULONG head_read = 0;
        if (FAILED(pstream->Read(head.data(), static_cast<ULONG>(head.size()), &head_read)) || head_read < 4) {
            return E_FAIL;
        }

        frame3d_quick_info_t info{};
        info.struct_size = sizeof(info);

        if (head_read >= 20 &&
            head[0] == 'g' && head[1] == 'l' && head[2] == 'T' && head[3] == 'F' &&
            read_le32(head.data() + 4) == 2 &&
            read_le32(head.data() + 16) == kGlbJsonChunkType) {
            const std::uint32_t json_len = read_le32(head.data() + 12);
            const std::size_t need = 20u + static_cast<std::size_t>(json_len);
            if (json_len > 0 && json_len <= 32u * 1024u * 1024u) {
                std::vector<std::uint8_t> buf(head.begin(), head.begin() + head_read);
                if (need > buf.size()) {
                    const std::size_t old_sz = buf.size();
                    buf.resize(need);
                    std::size_t off = old_sz;
                    while (off < need) {
                        ULONG got = 0;
                        const ULONG ask = static_cast<ULONG>(std::min<std::size_t>(need - off, 65536u));
                        if (FAILED(pstream->Read(buf.data() + off, ask, &got)) || got == 0) break;
                        off += got;
                    }
                    buf.resize(off);
                }
                if (frame3d_inspect_memory_quick(buf.data(), buf.size(), "model.glb", &info) == FRAME3D_OK) {
                    populate(info);
                    initialized_ = true;
                    return S_OK;
                }
            }
        }

        // Binary STL ultra-fast path when file > 8 MB (read ONLY 84-byte header!).
        if (head_read == 84 && total_size > 8u * 1024u * 1024u) {
            const std::uint32_t tri_count = read_le32(head.data() + 80);
            if (tri_count > 0 && 84ull + static_cast<std::uint64_t>(tri_count) * 50ull == total_size) {
                std::memset(&info, 0, sizeof(info));
                info.struct_size = sizeof(info);
                std::memcpy(info.format, "stl", 4);
                info.triangle_count = tri_count;
                info.vertex_count = static_cast<std::uint64_t>(tri_count) * 3ull;
                info.mesh_count = 1;
                populate(info);
                initialized_ = true;
                return S_OK;
            }
        }

        // General fallback (.gltf, .obj, .fbx, .ply, .3mf, small/ASCII .stl)
        if (total_size > kMaxPropStreamBytes) return E_FAIL;
        std::vector<std::uint8_t> bytes(head.begin(), head.begin() + head_read);
        if (total_size > bytes.size()) bytes.reserve(static_cast<std::size_t>(total_size));
        std::uint8_t chunk[65536];
        for (;;) {
            ULONG got = 0;
            const HRESULT hr = pstream->Read(chunk, sizeof(chunk), &got);
            if (FAILED(hr)) return hr;
            if (got == 0) break;
            if (bytes.size() + got > kMaxPropStreamBytes) return E_FAIL;
            bytes.insert(bytes.end(), chunk, chunk + got);
        }
        if (frame3d_inspect_memory_quick(bytes.data(), bytes.size(), label.c_str(), &info) != FRAME3D_OK) {
            return E_FAIL;
        }
        populate(info);
        initialized_ = true;
        return S_OK;
    }

    // IPropertyStore
    IFACEMETHODIMP GetCount(DWORD* cProps) override {
        if (!cProps) return E_POINTER;
        *cProps = static_cast<DWORD>(props_.size());
        return S_OK;
    }

    IFACEMETHODIMP GetAt(DWORD iProp, PROPERTYKEY* pkey) override {
        if (!pkey) return E_POINTER;
        if (iProp >= props_.size()) return E_INVALIDARG;
        *pkey = props_[iProp].first;
        return S_OK;
    }

    IFACEMETHODIMP GetValue(REFPROPERTYKEY key, PROPVARIANT* pv) override {
        if (!pv) return E_POINTER;
        PropVariantInit(pv);
        for (const auto& kv : props_) {
            if (IsEqualPropertyKey(kv.first, key)) {
                return PropVariantCopy(pv, &kv.second);
            }
        }
        return S_OK; // VT_EMPTY for unsupported keys per IPropertyStore contract
    }

    IFACEMETHODIMP SetValue(REFPROPERTYKEY /*key*/, REFPROPVARIANT /*propvar*/) override {
        return STG_E_ACCESSDENIED;
    }

    IFACEMETHODIMP Commit() override {
        return STG_E_ACCESSDENIED;
    }

    // IPropertyStoreCapabilities
    IFACEMETHODIMP IsPropertyWritable(REFPROPERTYKEY /*key*/) override {
        return S_FALSE;
    }

private:
    void add_u32(const PROPERTYKEY& key, std::uint64_t val) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        const ULONG clamped = val > 0xFFFFFFFFull ? 0xFFFFFFFFul : static_cast<ULONG>(val);
        if (SUCCEEDED(InitPropVariantFromUInt32(clamped, &pv))) {
            props_.emplace_back(key, pv);
        }
    }

    void add_str(const PROPERTYKEY& key, const std::wstring& val) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(InitPropVariantFromString(val.c_str(), &pv))) {
            props_.emplace_back(key, pv);
        }
    }

    void populate(const frame3d_quick_info_t& info) {
        add_u32(PKEY_Frame3D_TriangleCount, info.triangle_count);
        add_u32(PKEY_Frame3D_VertexCount, info.vertex_count);
        add_u32(PKEY_Frame3D_TextureCount, info.texture_count);
        add_u32(PKEY_Frame3D_AnimationCount, info.animation_count);
        const bool is_gltf_meters =
            std::strcmp(info.format, "glb") == 0 || std::strcmp(info.format, "gltf") == 0;
        std::wstring dims;
        if (info.has_bounds) {
            dims = format_dimensions(info.bounds_size, is_gltf_meters);
            add_str(PKEY_Frame3D_Dimensions, dims);
        }
        // Populate built-in PKEY_Comment as a concise fallback summary when .propdesc is not registered.
        std::wstring summary = format_grouped_u64(info.triangle_count) +
                               (info.triangle_count == 1 ? L" triangle" : L" triangles");
        if (info.texture_count > 0) {
            summary += L" \u00B7 " + format_grouped_u64(info.texture_count) +
                       (info.texture_count == 1 ? L" texture" : L" textures");
        }
        if (info.animation_count > 0) {
            summary += L" \u00B7 " + format_grouped_u64(info.animation_count) +
                       (info.animation_count == 1 ? L" animation" : L" animations");
        }
        if (!dims.empty()) summary += L" \u00B7 " + dims;
        add_str(PKEY_Comment, summary);
    }

    std::atomic<long> refs_{1};
    bool initialized_ = false;
    std::vector<std::pair<PROPERTYKEY, PROPVARIANT>> props_;
};

// ============================================================================
// ClassFactory & Registration
// ============================================================================
template <typename T>
class ClassFactory final : public IClassFactory {
public:
    ClassFactory() { g_dll_refs.fetch_add(1, std::memory_order_relaxed); }
    ~ClassFactory() { g_dll_refs.fetch_sub(1, std::memory_order_relaxed); }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(refs_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        const long next = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) delete this;
        return static_cast<ULONG>(next);
    }

    IFACEMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        auto* obj = new (std::nothrow) T();
        if (!obj) return E_OUTOFMEMORY;
        const HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }

    IFACEMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) g_dll_refs.fetch_add(1, std::memory_order_relaxed);
        else g_dll_refs.fetch_sub(1, std::memory_order_relaxed);
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
};

HRESULT set_reg_string(HKEY root, const std::wstring& subkey, const wchar_t* name, const std::wstring& value) {
    HKEY key = nullptr;
    LONG rc = RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
    rc = RegSetValueExW(
        key, name, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(rc);
}

HRESULT set_reg_dword(HKEY root, const std::wstring& subkey, const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    LONG rc = RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
    rc = RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(rc);
}

bool equals_ci(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool read_reg_raw(HKEY root, const std::wstring& subkey, const wchar_t* name,
                  DWORD& out_type, std::vector<BYTE>& out_data) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    DWORD size = 0;
    DWORD type = 0;
    LONG rc = RegQueryValueExW(key, name, nullptr, &type, nullptr, &size);
    if (rc != ERROR_SUCCESS) {
        RegCloseKey(key);
        return false;
    }
    out_data.resize(size);
    rc = RegQueryValueExW(key, name, nullptr, &type, size ? out_data.data() : nullptr, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    out_data.resize(size);
    out_type = type;
    return true;
}

HRESULT write_reg_raw(HKEY root, const std::wstring& subkey, const wchar_t* name,
                      DWORD type, const std::vector<BYTE>& data) {
    HKEY key = nullptr;
    LONG rc = RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
    rc = RegSetValueExW(key, name, 0, type, data.empty() ? nullptr : data.data(), static_cast<DWORD>(data.size()));
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(rc);
}

bool read_reg_string(HKEY root, const std::wstring& subkey, const wchar_t* name, std::wstring& out) {
    DWORD type = 0;
    std::vector<BYTE> data;
    if (!read_reg_raw(root, subkey, name, type, data)) return false;
    if (type != REG_SZ && type != REG_EXPAND_SZ) return false;
    const std::size_t chars = data.size() / sizeof(wchar_t);
    out.assign(reinterpret_cast<const wchar_t*>(data.data()), chars);
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return true;
}

bool read_reg_dword(HKEY root, const std::wstring& subkey, const wchar_t* name, DWORD& out) {
    DWORD type = 0;
    std::vector<BYTE> data;
    if (!read_reg_raw(root, subkey, name, type, data) || type != REG_DWORD || data.size() != sizeof(DWORD)) {
        return false;
    }
    std::memcpy(&out, data.data(), sizeof(DWORD));
    return true;
}

bool reg_key_exists(HKEY root, const std::wstring& subkey) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return true;
    }
    return false;
}

void prune_empty_reg_key(HKEY root, const std::wstring& subkey) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return;
    DWORD subkeys = 0;
    DWORD values = 0;
    const LONG rc = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr,
                                     &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(key);
    if (rc == ERROR_SUCCESS && subkeys == 0 && values == 0) {
        RegDeleteKeyW(root, subkey.c_str());
    }
}

bool delete_reg_value_and_prune_if_empty(HKEY root, const std::wstring& subkey,
                                         const wchar_t* value_name, bool prune_empty_key) {
    HKEY key = nullptr;
    const LONG open_rc = RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key);
    if (open_rc == ERROR_FILE_NOT_FOUND) return true;
    if (open_rc != ERROR_SUCCESS) return false;
    const LONG del_rc = RegDeleteValueW(key, value_name);
    const bool deleted = (del_rc == ERROR_SUCCESS || del_rc == ERROR_FILE_NOT_FOUND);
    bool empty = false;
    if (deleted && prune_empty_key) {
        DWORD subkeys = 0;
        DWORD values = 0;
        if (RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr,
                             &values, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
            empty = (subkeys == 0 && values == 0);
        }
    }
    RegCloseKey(key);
    if (empty) {
        RegDeleteKeyW(root, subkey.c_str());
    }
    return deleted;
}

void record_installed_reg_value(HKEY root, const std::wstring& backup_subkey,
                                DWORD type, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const BYTE*>(data);
    std::vector<BYTE> raw(bytes, bytes + size);
    set_reg_dword(root, backup_subkey, L"InstalledType", type);
    write_reg_raw(root, backup_subkey, L"InstalledData", REG_BINARY, raw);
}

bool has_installed_reg_record(HKEY root, const std::wstring& backup_subkey) {
    DWORD inst_type = 0;
    DWORD raw_type = 0;
    std::vector<BYTE> inst_data;
    return read_reg_dword(root, backup_subkey, L"InstalledType", inst_type) &&
           read_reg_raw(root, backup_subkey, L"InstalledData", raw_type, inst_data);
}

bool is_recorded_reg_owned(HKEY root, const std::wstring& backup_subkey,
                           const std::wstring& target_subkey, const wchar_t* value_name) {
    DWORD inst_type = 0;
    DWORD raw_type = 0;
    std::vector<BYTE> inst_data;
    if (!read_reg_dword(root, backup_subkey, L"InstalledType", inst_type) ||
        !read_reg_raw(root, backup_subkey, L"InstalledData", raw_type, inst_data)) {
        return false;
    }
    DWORD cur_type = 0;
    std::vector<BYTE> cur_data;
    if (!read_reg_raw(root, target_subkey, value_name, cur_type, cur_data)) {
        return false;
    }
    return cur_type == inst_type && cur_data == inst_data;
}

// Save the displaced registry value whenever Frame3D does not currently own the slot.
// - On normal upgrade/repair (already_owned_by_frame3d == true): preserves the original backup.
// - If another app or user replaced the value (already_owned_by_frame3d == false): captures a fresh,
//   verified backup of the current value so uninstall restores that viewer/setting instead of a stale one.
bool backup_reg_value_if_unowned(HKEY root, const std::wstring& backup_subkey,
                                 const std::wstring& target_subkey, const wchar_t* value_name,
                                 bool already_owned_by_frame3d) {
    if (already_owned_by_frame3d) return true;
    DWORD type = 0;
    std::vector<BYTE> data;
    if (read_reg_raw(root, target_subkey, value_name, type, data)) {
        return SUCCEEDED(set_reg_dword(root, backup_subkey, L"HadValue", 1)) &&
               SUCCEEDED(set_reg_dword(root, backup_subkey, L"Type", type)) &&
               SUCCEEDED(write_reg_raw(root, backup_subkey, L"Data", REG_BINARY, data));
    }
    RegDeleteKeyValueW(root, backup_subkey.c_str(), L"Type");
    RegDeleteKeyValueW(root, backup_subkey.c_str(), L"Data");
    return SUCCEEDED(set_reg_dword(root, backup_subkey, L"HadValue", 0));
}

// Restore a displaced registry value (or remove only Frame3D's value) ONLY when still owned by Frame3D.
// Preserves the backup record if restoration fails so a subsequent retry can still recover it.
void restore_or_delete_if_owned(HKEY root, const std::wstring& backup_subkey,
                                const std::wstring& target_subkey, const wchar_t* value_name,
                                bool owned_by_frame3d, bool prune_empty_target_key) {
    if (owned_by_frame3d) {
        DWORD had_value = 0;
        if (read_reg_dword(root, backup_subkey, L"HadValue", had_value) && had_value == 1) {
            DWORD saved_type = REG_SZ;
            DWORD raw_type = 0;
            std::vector<BYTE> saved_data;
            if (!read_reg_dword(root, backup_subkey, L"Type", saved_type) ||
                !read_reg_raw(root, backup_subkey, L"Data", raw_type, saved_data) ||
                FAILED(write_reg_raw(root, target_subkey, value_name, saved_type, saved_data))) {
                return;
            }
        } else {
            if (!delete_reg_value_and_prune_if_empty(root, target_subkey, value_name, prune_empty_target_key)) {
                return;
            }
        }
    }
    RegDeleteTreeW(root, backup_subkey.c_str());
}

bool is_frame3d_thumb_clsid(const std::wstring& val) {
    return equals_ci(val, kThumbClsidString) || equals_ci(val, kFileThumbClsidString);
}

bool is_frame3d_prop_list(const std::wstring& val) {
    return val.find(L"Frame3D.") != std::wstring::npos;
}

bool is_elevated_admin() {
    HKEY test = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Classes\\CLSID", 0, KEY_WRITE, &test) == ERROR_SUCCESS) {
        RegCloseKey(test);
        return true;
    }
    return false;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    // Never join threads inside DLL_PROCESS_DETACH (Windows loader-lock deadlock);
    // DllCanUnloadNow() tears down the worker cleanly outside loader lock before COM unloads the DLL.
    return TRUE;
}

STDAPI DllCanUnloadNow(void) {
    if (g_dll_refs.load(std::memory_order_acquire) != 0) return S_FALSE;
    RenderWorker::instance().shutdown();
    return S_OK;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (IsEqualCLSID(rclsid, CLSID_Frame3DThumbnailProvider)) {
        auto* factory = new (std::nothrow) ClassFactory<Frame3DThumbnailProvider>();
        if (!factory) return E_OUTOFMEMORY;
        const HRESULT hr = factory->QueryInterface(riid, ppv);
        factory->Release();
        return hr;
    }
    if (IsEqualCLSID(rclsid, CLSID_Frame3DFileThumbnailProvider)) {
        auto* factory = new (std::nothrow) ClassFactory<Frame3DFileThumbnailProvider>();
        if (!factory) return E_OUTOFMEMORY;
        const HRESULT hr = factory->QueryInterface(riid, ppv);
        factory->Release();
        return hr;
    }
    if (IsEqualCLSID(rclsid, CLSID_Frame3DPropertyHandler)) {
        auto* factory = new (std::nothrow) ClassFactory<Frame3DPropertyHandler>();
        if (!factory) return E_OUTOFMEMORY;
        const HRESULT hr = factory->QueryInterface(riid, ppv);
        factory->Release();
        return hr;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllRegisterServer(void) {
    std::wstring dll_path(MAX_PATH, L'\0');
    const DWORD len = GetModuleFileNameW(g_module, dll_path.data(), static_cast<DWORD>(dll_path.size()));
    if (len == 0) return HRESULT_FROM_WIN32(GetLastError());
    dll_path.resize(len);

    const bool admin = is_elevated_admin();
    const HKEY root = admin ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const std::wstring backup_root = L"Software\\Frame3D\\ShellBackup";

    // 1a. Register stream-isolated Thumbnail Provider CLSID (single-file formats)
    const std::wstring thumb_clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kThumbClsidString;
    HRESULT hr = set_reg_string(root, thumb_clsid_key, nullptr, L"Frame3D 3D Model Thumbnail Provider");
    if (FAILED(hr)) return hr;
    hr = set_reg_string(root, thumb_clsid_key + L"\\InprocServer32", nullptr, dll_path);
    if (FAILED(hr)) return hr;
    hr = set_reg_string(root, thumb_clsid_key + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    if (FAILED(hr)) return hr;

    // 1b. Register file-path Thumbnail Provider CLSID (multi-file formats needing sibling .bin/.mtl/textures)
    const std::wstring file_thumb_clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kFileThumbClsidString;
    hr = set_reg_string(root, file_thumb_clsid_key, nullptr, L"Frame3D 3D Model File Thumbnail Provider");
    if (FAILED(hr)) return hr;
    hr = set_reg_string(root, file_thumb_clsid_key + L"\\InprocServer32", nullptr, dll_path);
    if (FAILED(hr)) return hr;
    hr = set_reg_string(root, file_thumb_clsid_key + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    if (FAILED(hr)) return hr;
    // Required by Windows Shell so IInitializeWithItem / IInitializeWithFile can receive filesystem paths.
    hr = set_reg_dword(root, file_thumb_clsid_key, L"DisableProcessIsolation", 1);
    if (FAILED(hr)) return hr;

    // 2. Register Property Handler CLSID (for Explorer columns, sorting, hover InfoTip, Details pane)
    const std::wstring prop_clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kPropClsidString;
    hr = set_reg_string(root, prop_clsid_key, nullptr, L"Frame3D 3D Model Property Handler");
    if (FAILED(hr)) return hr;
    hr = set_reg_string(root, prop_clsid_key + L"\\InprocServer32", nullptr, dll_path);
    if (FAILED(hr)) return hr;
    hr = set_reg_string(root, prop_clsid_key + L"\\InprocServer32", L"ThreadingModel", L"Both");
    if (FAILED(hr)) return hr;
    // Allow out-of-proc / sandboxed property host access cleanly
    set_reg_dword(root, prop_clsid_key, L"ManualSafeSave", 1);

    const std::wstring prop_list_full =
        L"prop:Frame3D.TriangleCount;Frame3D.VertexCount;Frame3D.Dimensions;"
        L"Frame3D.TextureCount;Frame3D.AnimationCount;System.Size;System.DateModified";
    const std::wstring prop_list_tip =
        L"prop:System.ItemTypeText;Frame3D.TriangleCount;Frame3D.Dimensions;System.Size";
    const std::wstring prop_list_fallback_tip =
        L"prop:System.ItemTypeText;System.Comment;System.Size;System.DateModified";

    auto register_ext_thumb = [&](const wchar_t* ext, const wchar_t* clsid_str) -> HRESULT {
        const std::wstring ext_key = std::wstring(L"Software\\Classes\\") + ext;
        const std::wstring shellex = ext_key + L"\\ShellEx\\" + kThumbnailShellExGuid;
        const std::wstring ext_bk = backup_root + L"\\" + ext;

        std::wstring cur_str;
        const bool thumb_owned = read_reg_string(root, shellex, nullptr, cur_str) && is_frame3d_thumb_clsid(cur_str);
        if (!backup_reg_value_if_unowned(root, ext_bk + L"\\ShellEx", shellex, nullptr, thumb_owned)) {
            return E_FAIL;
        }
        HRESULT r = set_reg_string(root, shellex, nullptr, clsid_str);
        if (FAILED(r)) return r;

        // Disable Windows photo-frame border so transparent 3D cutouts float cleanly.
        const std::wstring treat_bk = ext_bk + L"\\Treatment";
        const DWORD treat_val = 0;
        const bool treat_owned = is_recorded_reg_owned(root, treat_bk, ext_key, L"Treatment");
        if (backup_reg_value_if_unowned(root, treat_bk, ext_key, L"Treatment", treat_owned) &&
            SUCCEEDED(set_reg_dword(root, ext_key, L"Treatment", treat_val))) {
            record_installed_reg_value(root, treat_bk, REG_DWORD, &treat_val, sizeof(treat_val));
        }

        auto is_prop_str_owned = [&](HKEY scope_root, const std::wstring& slot_bk, const wchar_t* vname) -> bool {
            // When an exact installed-value record exists, require exact agreement so user-edited
            // property lists containing "Frame3D." are treated as customized and backed up/preserved.
            if (has_installed_reg_record(scope_root, slot_bk)) {
                return is_recorded_reg_owned(scope_root, slot_bk, ext_key, vname);
            }
            std::wstring existing;
            return read_reg_string(scope_root, ext_key, vname, existing) && is_frame3d_prop_list(existing);
        };

        auto write_prop_str = [&](const wchar_t* vname, const std::wstring& val) {
            const std::wstring slot_bk = ext_bk + L"\\" + vname;
            const bool owned = is_prop_str_owned(root, slot_bk, vname);
            if (backup_reg_value_if_unowned(root, slot_bk, ext_key, vname, owned) &&
                SUCCEEDED(set_reg_string(root, ext_key, vname, val))) {
                record_installed_reg_value(root, slot_bk, REG_SZ, val.c_str(),
                                           (val.size() + 1) * sizeof(wchar_t));
            }
        };

        if (admin) {
            // System-wide PropertyHandler + custom sortable property lists
            const std::wstring ph_key =
                std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\") + ext;
            std::wstring cur_ph;
            const bool ph_owned = read_reg_string(HKEY_LOCAL_MACHINE, ph_key, nullptr, cur_ph) &&
                equals_ci(cur_ph, kPropClsidString);
            if (backup_reg_value_if_unowned(HKEY_LOCAL_MACHINE, ext_bk + L"\\PropertyHandler", ph_key, nullptr, ph_owned)) {
                set_reg_string(HKEY_LOCAL_MACHINE, ph_key, nullptr, kPropClsidString);
            }

            write_prop_str(L"PreviewDetails", prop_list_full);
            write_prop_str(L"FullDetails", prop_list_full);
            write_prop_str(L"InfoTip", prop_list_tip);
            write_prop_str(L"ExtendedTileInfo", prop_list_tip);

            // Clear prior per-user Frame3D registration on HKCU ONLY if proven owned by Frame3D
            // (never delete another application's per-user handlers or generic/customized InfoTip).
            std::wstring hkcu_val;
            if (read_reg_string(HKEY_CURRENT_USER, shellex, nullptr, hkcu_val) && is_frame3d_thumb_clsid(hkcu_val)) {
                restore_or_delete_if_owned(HKEY_CURRENT_USER, ext_bk + L"\\ShellEx", shellex, nullptr, true, true);
            }
            if (is_prop_str_owned(HKEY_CURRENT_USER, ext_bk + L"\\InfoTip", L"InfoTip")) {
                restore_or_delete_if_owned(HKEY_CURRENT_USER, ext_bk + L"\\InfoTip", ext_key, L"InfoTip", true, false);
            }
            prune_empty_reg_key(HKEY_CURRENT_USER, ext_bk);
        } else {
            // Per-user InfoTip fallback (works with PKEY_Comment if PropertyHandler is already registered)
            write_prop_str(L"InfoTip", prop_list_fallback_tip);
        }
        return S_OK;
    };

    for (const wchar_t* ext : kStreamExtensions) {
        hr = register_ext_thumb(ext, kThumbClsidString);
        if (FAILED(hr)) return hr;
    }
    for (const wchar_t* ext : kFileExtensions) {
        hr = register_ext_thumb(ext, kFileThumbClsidString);
        if (FAILED(hr)) return hr;
    }

    // 3. When elevated, also register custom Frame3D.* sortable Explorer columns via .propdesc
    if (admin) {
        RegDeleteTreeW(HKEY_CURRENT_USER, thumb_clsid_key.c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, file_thumb_clsid_key.c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, prop_clsid_key.c_str());
        const auto propdesc = module_directory() / L"frame3d.propdesc";
        std::error_code ec;
        if (std::filesystem::is_regular_file(propdesc, ec)) {
            PSRegisterPropertySchema(propdesc.c_str());
        }
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

STDAPI DllUnregisterServer(void) {
    const bool admin = is_elevated_admin();
    const HKEY root = admin ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const std::wstring backup_root = L"Software\\Frame3D\\ShellBackup";

    if (admin) {
        const auto propdesc = module_directory() / L"frame3d.propdesc";
        std::error_code ec;
        if (std::filesystem::is_regular_file(propdesc, ec)) {
            PSUnregisterPropertySchema(propdesc.c_str());
        }
    }

    auto unregister_scope = [&](HKEY scope_root, bool scope_is_admin) {
        for (const wchar_t* ext : kSupportedExtensions) {
            const std::wstring ext_key = std::wstring(L"Software\\Classes\\") + ext;
            const std::wstring shellex = ext_key + L"\\ShellEx\\" + kThumbnailShellExGuid;
            const std::wstring ext_bk = backup_root + L"\\" + ext;

            std::wstring cur_str;
            const bool thumb_owned = read_reg_string(scope_root, shellex, nullptr, cur_str) && is_frame3d_thumb_clsid(cur_str);
            restore_or_delete_if_owned(scope_root, ext_bk + L"\\ShellEx", shellex, nullptr, thumb_owned, true);

            const bool treat_owned = is_recorded_reg_owned(scope_root, ext_bk + L"\\Treatment", ext_key, L"Treatment");
            restore_or_delete_if_owned(scope_root, ext_bk + L"\\Treatment", ext_key, L"Treatment", treat_owned, false);

            auto restore_prop_str = [&](const wchar_t* vname) {
                const std::wstring slot_bk = ext_bk + L"\\" + vname;
                bool owned = false;
                if (has_installed_reg_record(scope_root, slot_bk)) {
                    owned = is_recorded_reg_owned(scope_root, slot_bk, ext_key, vname);
                } else {
                    std::wstring existing;
                    owned = read_reg_string(scope_root, ext_key, vname, existing) && is_frame3d_prop_list(existing);
                }
                restore_or_delete_if_owned(scope_root, slot_bk, ext_key, vname, owned, false);
            };
            restore_prop_str(L"InfoTip");

            if (scope_is_admin) {
                restore_prop_str(L"PreviewDetails");
                restore_prop_str(L"FullDetails");
                restore_prop_str(L"ExtendedTileInfo");

                const std::wstring ph_key =
                    std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\") + ext;
                std::wstring cur_ph;
                const bool ph_owned = read_reg_string(HKEY_LOCAL_MACHINE, ph_key, nullptr, cur_ph) &&
                    equals_ci(cur_ph, kPropClsidString);
                restore_or_delete_if_owned(HKEY_LOCAL_MACHINE, ext_bk + L"\\PropertyHandler", ph_key, nullptr, ph_owned, true);
            }
            prune_empty_reg_key(scope_root, ext_bk);
        }
        prune_empty_reg_key(scope_root, backup_root);
    };

    unregister_scope(root, admin);
    if (admin) {
        // Also clean up any prior per-user Frame3D-only registrations without touching third-party HKCU entries.
        unregister_scope(HKEY_CURRENT_USER, false);
    }

    const std::wstring thumb_clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kThumbClsidString;
    const std::wstring file_thumb_clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kFileThumbClsidString;
    const std::wstring prop_clsid_key = std::wstring(L"Software\\Classes\\CLSID\\") + kPropClsidString;
    RegDeleteTreeW(root, thumb_clsid_key.c_str());
    RegDeleteTreeW(root, file_thumb_clsid_key.c_str());
    RegDeleteTreeW(root, prop_clsid_key.c_str());
    if (admin) {
        RegDeleteTreeW(HKEY_CURRENT_USER, thumb_clsid_key.c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, file_thumb_clsid_key.c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, prop_clsid_key.c_str());
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}
