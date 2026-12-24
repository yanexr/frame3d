#include "contact_sheet.hpp"
#include "detail.hpp"
#include "presets.hpp"
#include "serve.hpp"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numbers>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

namespace f = frame3d;
namespace fs = std::filesystem;
using nlohmann::json;

struct RenderArgs {
    std::string input, output, directory, preset, lighting = "neutral", motion, clip, environment;
    std::string style, floor, floor_texture, backdrop, projection, explode_mode;
    std::string extent = "256", format, depth_format = "pfm", device = "auto", tone_mapper;
    std::string variant, material, height_map;
    std::optional<std::size_t> material_index;
    std::optional<float> tiles, displacement;
    std::vector<std::string> views;
    std::vector<double> elevations;
    std::vector<std::string> nodes;
    std::vector<std::size_t> node_indices;
    std::optional<std::size_t> clip_index, scene, variant_index;
    std::optional<f::Vec3> camera_pos, camera_target, camera_up, object_rotation;
    std::optional<double> fov, ortho_height, near_plane, far_plane, padding;
    std::optional<double> azimuth, elevation, time, start_time, end_time, explode;
    std::optional<float> floor_reflection, shadow_opacity, shadow_softness, env_rotation, env_intensity, exposure;
    std::optional<f::Color> background;
    std::optional<std::pair<f::Color, f::Color>> backdrop_colors;
    std::optional<unsigned> frames, msaa;
    std::optional<bool> ssao, bloom, vignette, dof;
    std::uint32_t max_texture_size = 0;
    double zoom = 1.0;
    float webp_quality = 85.0f;
    float jpeg_quality = 90.0f;
    float fps = 24.0f;
    bool has_preset = false, has_lighting = false;
    bool transparent = false, sheet = false, inspect_sheet = false, ortho_sheet = false, data_pack = false;
    bool force = false, machine = false, quiet = false;
};

struct Job {
    f::Shot shot;
    std::string label;
};

struct AssetCache {
    fs::path canonical_path;
    fs::path resource_base_dir;
    bool is_directory = false;
    std::vector<f::detail::FileStamp> stamps;
    std::optional<f::Asset> asset;
    std::optional<f::MaterialPreview> preview;

    static std::vector<f::detail::FileStamp> collect_dir_stamps(const fs::path& dir) {
        std::vector<f::detail::FileStamp> out;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec) && !ec) {
                out.push_back(f::detail::stamp_file(entry.path()));
            }
        }
        std::sort(out.begin(), out.end(), [](const f::detail::FileStamp& a, const f::detail::FileStamp& b) {
            return a.logical_path < b.logical_path;
        });
        return out;
    }

    bool stamps_fresh() const {
        if (is_directory) {
            return collect_dir_stamps(canonical_path) == stamps;
        }
        for (const auto& s : stamps) {
            if (f::detail::stamp_file(s.logical_path) != s) return false;
        }
        return !stamps.empty();
    }

    const f::Asset& load(const fs::path& path, const std::optional<f::MaterialPreview>& options = {}) {
        std::error_code ec;
        const auto abs_path = fs::absolute(path, ec);
        const auto canon = ec ? fs::path{} : fs::canonical(abs_path, ec);
        const bool is_dir = !ec && fs::is_directory(canon, ec);
        std::error_code bec;
        const auto cur_base = ec ? fs::path{} : (is_dir ? canon : fs::canonical(abs_path.parent_path(), bec));
        if (!ec && !bec && asset && preview == options &&
            canonical_path == canon && resource_base_dir == cur_base &&
            is_directory == is_dir && stamps_fresh()) {
            return *asset;
        }
        auto loaded = options ? f::Asset::load_material(path, *options) : f::Asset::load(path);
        preview = options;
        stamps.clear();
        if (!ec && !bec) {
            canonical_path = canon;
            resource_base_dir = cur_base;
            is_directory = is_dir;
            if (is_dir) {
                stamps = collect_dir_stamps(canon);
            } else {
                auto add_stamp = [&](const fs::path& p) {
                    const auto norm = p.lexically_normal();
                    if (std::none_of(stamps.begin(), stamps.end(),
                                     [&](const f::detail::FileStamp& s) { return s.logical_path == norm; })) {
                        stamps.push_back(f::detail::stamp_file(norm));
                    }
                };
                add_stamp(abs_path);
                for (const auto& dep : f::detail::asset_dependencies(loaded)) {
                    add_stamp(dep);
                }
            }
            if (options && !options->height_map.empty()) {
                const auto norm = fs::absolute(options->height_map, ec).lexically_normal();
                if (std::none_of(stamps.begin(), stamps.end(),
                                 [&](const f::detail::FileStamp& s) { return s.logical_path == norm; })) {
                    stamps.push_back(f::detail::stamp_file(norm));
                }
            }
        } else {
            canonical_path.clear();
            resource_base_dir.clear();
        }
        asset = std::move(loaded);
        return *asset;
    }
};

f::Device parse_device(std::string_view name) {
    if (name == "gpu") return f::Device::hardware;
    if (name == "cpu") return f::Device::software;
    if (name == "auto" || name.empty()) return f::Device::automatic;
    throw std::invalid_argument("device must be auto, gpu, or cpu");
}

void inspect(const fs::path& path, bool machine, bool fast) {
    const auto info = fast ? f::Asset::inspect_fast(path) : f::Asset::inspect(path);
    if (machine) {
        std::cout << f::detail::serialize_asset_info_json(info, 2) << '\n';
        return;
    }
    std::cout << f::detail::path_to_utf8(path.filename()) << " (" << info.format << ")\n"
              << info.scenes.size() << " scene(s), " << info.nodes.size() << " node(s), "
              << info.meshes.size() << " mesh(es), " << info.materials.size() << " material(s), "
              << info.textures.size() << " texture(s), " << info.variants.size() << " variant(s)\n"
              << info.stats.vertex_count << " vertices, " << info.stats.triangle_count << " triangles\n";
    if (info.bounds) {
        const auto& s = info.bounds->size;
        std::cout << "Bounds size: " << s[0] << " x " << s[1] << " x " << s[2] << '\n';
    }
    if (info.clips.empty()) {
        std::cout << "No animation clips\n";
        return;
    }
    std::cout << "Animation clips\n";
    for (const auto& clip : info.clips) {
        std::cout << "  " << clip.id << "  " << (clip.name.empty() ? "(unnamed)" : clip.name)
                  << "  " << clip.duration_seconds << " s\n";
    }
}

f::Size parse_size(std::string_view input) {
    const auto parse = [](std::string_view text) {
        std::uint32_t value{};
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} || end != text.data() + text.size() || value == 0 || value > 8192) {
            throw std::invalid_argument("--size expects an edge or WIDTHxHEIGHT from 1 to 8192");
        }
        return value;
    };
    const auto separator = input.find_first_of("xX");
    if (separator == std::string_view::npos) {
        const auto edge = parse(input);
        return {edge, edge};
    }
    return {parse(input.substr(0, separator)), parse(input.substr(separator + 1))};
}

f::Vec3 parse_vec3(std::string_view text, std::string_view flag_name) {
    std::string cleaned(text);
    std::replace(cleaned.begin(), cleaned.end(), ',', ' ');
    std::istringstream ss(cleaned);
    f::Vec3 v{};
    std::string extra;
    if (!(ss >> v[0] >> v[1] >> v[2]) || (ss >> extra) ||
        !std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) {
        throw std::invalid_argument(std::string(flag_name) + " expects three finite numbers as X,Y,Z");
    }
    return v;
}

f::Color parse_color(std::string_view text) {
    auto srgb_to_linear = [](float c) {
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    if (!text.empty() && text.front() == '#') {
        const auto hex = text.substr(1);
        if (hex.size() != 6 && hex.size() != 8) {
            throw std::invalid_argument("--background hex must be #RRGGBB or #RRGGBBAA");
        }
        auto byte = [&](std::size_t off) -> float {
            unsigned value = 0;
            const auto [end, err] = std::from_chars(hex.data() + off, hex.data() + off + 2, value, 16);
            if (err != std::errc{} || end != hex.data() + off + 2) {
                throw std::invalid_argument("invalid hex digit in --background");
            }
            return static_cast<float>(value) / 255.0f;
        };
        const float r = srgb_to_linear(byte(0));
        const float g = srgb_to_linear(byte(2));
        const float b = srgb_to_linear(byte(4));
        const float a = hex.size() == 8 ? byte(6) : 1.0f;
        return {r, g, b, a};
    }
    std::string cleaned(text);
    std::replace(cleaned.begin(), cleaned.end(), ',', ' ');
    std::istringstream ss(cleaned);
    float r = 0, g = 0, b = 0, a = 1.0f;
    std::string extra;
    if (!(ss >> r >> g >> b) || ((ss >> a) && (ss >> extra))) {
        throw std::invalid_argument("--background expects #RRGGBB[#AA] or R,G,B[,A] in [0, 1]");
    }
    if (!(r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1 && a >= 0 && a <= 1)) {
        throw std::invalid_argument("--background channel values must be in [0, 1]");
    }
    return {r, g, b, a};
}

f::Color parse_srgb_color(std::string_view text, std::string_view flag_name) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    if (!text.empty() && text.front() == '#') text.remove_prefix(1);
    if (text.size() != 6 && text.size() != 8) {
        throw std::invalid_argument(std::string(flag_name) + " expects #RRGGBB[#AA] colors");
    }
    auto byte = [&](std::size_t off) -> float {
        unsigned value = 0;
        const auto [end, err] = std::from_chars(text.data() + off, text.data() + off + 2, value, 16);
        if (err != std::errc{} || end != text.data() + off + 2) {
            throw std::invalid_argument("invalid hex digit in " + std::string(flag_name));
        }
        return static_cast<float>(value) / 255.0f;
    };
    return {byte(0), byte(2), byte(4), text.size() == 8 ? byte(6) : 1.0f};
}

std::pair<f::Color, f::Color> parse_backdrop_colors(std::string_view text) {
    const auto sep = text.find_first_of(",;");
    if (sep == std::string_view::npos || text.find_first_of(",;", sep + 1) != std::string_view::npos) {
        throw std::invalid_argument("--backdrop-colors expects two hex colors as TOP_OR_CENTER,BOTTOM_OR_EDGE (e.g. #5f5f5f,#141414)");
    }
    return {
        parse_srgb_color(text.substr(0, sep), "--backdrop-colors"),
        parse_srgb_color(text.substr(sep + 1), "--backdrop-colors"),
    };
}

std::optional<std::size_t> parse_uint(std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::size_t value = 0;
    const auto [end, err] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (err == std::errc{} && end == text.data() + text.size()) return value;
    return std::nullopt;
}

enum class OutputKind { png, webp, jpeg, gif, rgba, mp4, webm };

OutputKind parse_output_kind(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (name == "png" || name == ".png") return OutputKind::png;
    if (name == "webp" || name == ".webp") return OutputKind::webp;
    if (name == "jpg" || name == ".jpg" || name == "jpeg" || name == ".jpeg") return OutputKind::jpeg;
    if (name == "gif" || name == ".gif") return OutputKind::gif;
    if (name == "rgba" || name == ".rgba" || name == "raw") return OutputKind::rgba;
    if (name == "mp4" || name == ".mp4") return OutputKind::mp4;
    if (name == "webm" || name == ".webm") return OutputKind::webm;
    throw std::invalid_argument("output format must be png, webp, jpg, gif, rgba, mp4, or webm");
}

f::ImageFormat to_image_format(OutputKind kind) {
    switch (kind) {
        case OutputKind::png: return f::ImageFormat::png;
        case OutputKind::webp: return f::ImageFormat::webp;
        case OutputKind::jpeg: return f::ImageFormat::jpeg;
        case OutputKind::gif: return f::ImageFormat::gif;
        default: throw std::invalid_argument("selected output format does not support single-frame image encoding");
    }
}

std::string format_extension(OutputKind kind) {
    switch (kind) {
        case OutputKind::png: return ".png";
        case OutputKind::webp: return ".webp";
        case OutputKind::jpeg: return ".jpg";
        case OutputKind::gif: return ".gif";
        case OutputKind::rgba: return ".rgba";
        case OutputKind::mp4: return ".mp4";
        case OutputKind::webm: return ".webm";
    }
    return ".png";
}

void write_stdout_binary(std::span<const std::uint8_t> bytes) {
#if defined(_WIN32)
    static const bool binary_set = (_setmode(_fileno(stdout), _O_BINARY) != -1);
    (void)binary_set;
#endif
    if (!bytes.empty()) {
        if (std::fwrite(bytes.data(), 1, bytes.size(), stdout) != bytes.size()) {
            throw std::runtime_error("failed to write output bytes to stdout");
        }
    }
    std::fflush(stdout);
}

class FfmpegPipe {
public:
    FfmpegPipe(const fs::path& output_path, OutputKind kind, f::Size size, float fps, bool force) {
        const std::string size_arg = std::to_string(size.width) + "x" + std::to_string(size.height);
        std::ostringstream fps_ss;
        fps_ss << std::fixed << std::setprecision(3) << fps;
        const std::string fps_arg = fps_ss.str();
        std::vector<std::string> argv = {
            "ffmpeg", "-hide_banner", "-loglevel", "error",
            force ? "-y" : "-n",
            "-f", "rawvideo", "-pix_fmt", "rgba",
            "-video_size", size_arg, "-framerate", fps_arg,
            "-i", "pipe:0",
        };
        if (kind == OutputKind::mp4) {
            argv.insert(argv.end(), {
                "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "18",
                "-movflags", "+faststart",
                "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2",
            });
        } else {
            argv.insert(argv.end(), {
                "-c:v", "libvpx-vp9", "-pix_fmt", "yuva420p", "-crf", "24", "-b:v", "0",
            });
        }
        argv.push_back(f::detail::path_to_utf8(output_path));

#if defined(_WIN32)
        SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE rd = nullptr, wr = nullptr;
        if (!CreatePipe(&rd, &wr, &sa, 0)) throw std::runtime_error("failed to create pipe for ffmpeg");
        SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);

        auto quote_win = [](const std::string& s) {
            std::string q = "\"";
            for (char c : s) {
                if (c == '"') q += "\\\"";
                else q += c;
            }
            q += "\"";
            return q;
        };
        std::string cmd_utf8;
        for (std::size_t i = 0; i < argv.size(); ++i) {
            if (i) cmd_utf8 += ' ';
            cmd_utf8 += quote_win(argv[i]);
        }
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, cmd_utf8.data(), static_cast<int>(cmd_utf8.size()), nullptr, 0);
        std::wstring cmd_w(static_cast<std::size_t>(wlen) + 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, cmd_utf8.data(), static_cast<int>(cmd_utf8.size()), cmd_w.data(), wlen);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = rd;
        si.hStdOutput = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(nullptr, cmd_w.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        CloseHandle(rd);
        if (!ok) {
            CloseHandle(wr);
            throw std::runtime_error("MP4/WebM export requires ffmpeg on PATH (or use .webp/.gif for built-in animation)");
        }
        CloseHandle(pi.hThread);
        proc_ = pi.hProcess;
        write_handle_ = wr;
#else
        int pipefd[2]{-1, -1};
        if (pipe(pipefd) != 0) throw std::runtime_error("failed to create pipe for ffmpeg");
        int errfd[2]{-1, -1};
        if (pipe(errfd) != 0) {
            close(pipefd[0]); close(pipefd[1]);
            throw std::runtime_error("failed to create status pipe for ffmpeg");
        }
        fcntl(errfd[1], F_SETFD, FD_CLOEXEC);
        const pid_t pid = fork();
        if (pid < 0) {
            close(pipefd[0]); close(pipefd[1]);
            close(errfd[0]); close(errfd[1]);
            throw std::runtime_error("failed to fork ffmpeg process");
        }
        if (pid == 0) {
            dup2(pipefd[0], STDIN_FILENO);
            close(pipefd[0]);
            close(pipefd[1]);
            close(errfd[0]);
            std::vector<char*> cargs;
            cargs.reserve(argv.size() + 1);
            for (auto& s : argv) cargs.push_back(s.data());
            cargs.push_back(nullptr);
            execvp("ffmpeg", cargs.data());
            const int exec_err = errno;
            const ssize_t ignored = write(errfd[1], &exec_err, sizeof(exec_err));
            (void)ignored;
            close(errfd[1]);
            _exit(exec_err == ENOENT ? 127 : 126);
        }
        close(pipefd[0]);
        close(errfd[1]);
        int exec_err = 0;
        ssize_t er = 0;
        do {
            er = read(errfd[0], &exec_err, sizeof(exec_err));
        } while (er < 0 && errno == EINTR);
        close(errfd[0]);
        if (er > 0) {
            close(pipefd[1]);
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            if (exec_err == ENOENT) {
                throw std::runtime_error("MP4/WebM export requires ffmpeg on PATH (or use .webp/.gif for built-in animation)");
            }
            throw std::runtime_error("failed to launch ffmpeg: " + std::string(std::strerror(exec_err)));
        }
#if defined(F_SETNOSIGPIPE)
        fcntl(pipefd[1], F_SETNOSIGPIPE, 1);
#endif
        pid_ = pid;
        write_fd_ = pipefd[1];
#endif
    }

    ~FfmpegPipe() { finish_noexcept(); }

    void write_frame(std::span<const std::uint8_t> rgba) {
        const std::uint8_t* ptr = rgba.data();
        std::size_t rem = rgba.size();
#if defined(_WIN32)
        while (rem > 0) {
            DWORD written = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(rem, 1u << 20));
            if (!WriteFile(write_handle_, ptr, chunk, &written, nullptr) || written == 0) {
                close_and_check();
                throw std::runtime_error("failed writing frame to ffmpeg");
            }
            ptr += written;
            rem -= written;
        }
#else
        // Avoid process termination on SIGPIPE without altering global signal dispositions.
#if !defined(F_SETNOSIGPIPE)
        sigset_t pipe_set{}, old_set{};
        sigemptyset(&pipe_set);
        sigaddset(&pipe_set, SIGPIPE);
        const bool masked = (pthread_sigmask(SIG_BLOCK, &pipe_set, &old_set) == 0);
        const bool was_blocked = masked && (sigismember(&old_set, SIGPIPE) == 1);
        struct SigPipeScope {
            sigset_t pipe_set;
            sigset_t old_set;
            bool masked;
            bool was_blocked;
            bool saw_epipe = false;
            ~SigPipeScope() {
                if (!masked) return;
                if (saw_epipe && !was_blocked) {
                    timespec zero{0, 0};
                    while (sigtimedwait(&pipe_set, nullptr, &zero) < 0 && errno == EINTR) {}
                }
                pthread_sigmask(SIG_SETMASK, &old_set, nullptr);
            }
        } sig_scope{pipe_set, old_set, masked, was_blocked, false};
#endif
        while (rem > 0) {
            const ssize_t n = write(write_fd_, ptr, rem);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                const int err = (n < 0) ? errno : EPIPE;
#if !defined(F_SETNOSIGPIPE)
                if (err == EPIPE) sig_scope.saw_epipe = true;
#endif
                close_and_check();
                throw std::runtime_error("failed writing frame to ffmpeg (" + std::string(std::strerror(err)) + ")");
            }
            ptr += n;
            rem -= static_cast<std::size_t>(n);
        }
#endif
    }

    void close_and_check() {
#if defined(_WIN32)
        if (write_handle_) { CloseHandle(write_handle_); write_handle_ = nullptr; }
        if (proc_) {
            WaitForSingleObject(proc_, INFINITE);
            DWORD code = 1;
            GetExitCodeProcess(proc_, &code);
            CloseHandle(proc_);
            proc_ = nullptr;
            if (code != 0) throw std::runtime_error("ffmpeg failed with exit code " + std::to_string(code));
        }
#else
        if (write_fd_ >= 0) { close(write_fd_); write_fd_ = -1; }
        if (pid_ > 0) {
            int status = 0;
            while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
            pid_ = -1;
            if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
                throw std::runtime_error("MP4/WebM export requires ffmpeg on PATH (or use .webp/.gif for built-in animation)");
            }
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                throw std::runtime_error("ffmpeg failed while encoding video");
            }
        }
#endif
    }

private:
    void finish_noexcept() noexcept {
#if defined(_WIN32)
        if (write_handle_) { CloseHandle(write_handle_); write_handle_ = nullptr; }
        if (proc_) { WaitForSingleObject(proc_, 5000); CloseHandle(proc_); proc_ = nullptr; }
#else
        if (write_fd_ >= 0) { close(write_fd_); write_fd_ = -1; }
        if (pid_ > 0) { int s = 0; waitpid(pid_, &s, 0); pid_ = -1; }
#endif
    }

#if defined(_WIN32)
    HANDLE proc_ = nullptr;
    HANDLE write_handle_ = nullptr;
#else
    pid_t pid_ = -1;
    int write_fd_ = -1;
#endif
};

std::size_t named_clip(const f::AssetInfo& info, const std::string& name) {
    std::optional<std::size_t> id;
    for (const auto& clip : info.clips) {
        if (clip.name != name) continue;
        if (id) throw std::invalid_argument("more than one animation clip has that name; use --clip-index");
        id = clip.id;
    }
    if (!id) throw std::invalid_argument("unknown animation clip " + name + "; run frame3d inspect to list clips");
    return *id;
}

std::size_t resolve_variant(const f::AssetInfo& info, const std::string& spec) {
    std::optional<std::size_t> id;
    for (const auto& v : info.variants) {
        if (v.name != spec) continue;
        if (id) throw std::invalid_argument("more than one material variant has that name; use --variant-index");
        id = v.id;
    }
    if (id) return *id;
    if (const auto idx = parse_uint(spec); idx && *idx < info.variants.size()) return *idx;
    throw std::invalid_argument("unknown material variant '" + spec + "'; run frame3d inspect to list variants");
}

std::size_t resolve_node(const f::AssetInfo& info, const std::string& spec) {
    std::optional<std::size_t> id;
    for (const auto& n : info.nodes) {
        if (n.name != spec) continue;
        if (id) throw std::invalid_argument("more than one node has name '" + spec + "'; use --node-index");
        id = n.id;
    }
    if (id) return *id;
    if (const auto idx = parse_uint(spec); idx && *idx < info.nodes.size()) return *idx;
    throw std::invalid_argument("unknown node '" + spec + "'; run frame3d inspect to list nodes");
}

f::Orbit view(const std::string& name, const f::Orbit& base) {
    return f::resolve_view(name, base);
}

// Single-channel PFM, bottom scanline first. Preserve the native float byte order.
std::vector<std::uint8_t> depth_pfm(f::Size size, std::span<const float> z) {
    const std::string header = "Pf\n" + std::to_string(size.width) + " " + std::to_string(size.height)
        + (std::endian::native == std::endian::little ? "\n-1.0\n" : "\n1.0\n");
    std::vector<std::uint8_t> bytes(header.size() + z.size_bytes());
    std::copy(header.begin(), header.end(), bytes.begin());
    const auto stride = size.width * sizeof(float);
    for (std::size_t y = 0; y < size.height; ++y) {
        std::memcpy(bytes.data() + header.size() + y * stride, z.data() + (size.height-1-y)*size.width, stride);
    }
    return bytes;
}

void write_atomic(const fs::path& path, const std::vector<std::uint8_t>& bytes, bool force) {
    auto directory = path.parent_path();
    if (directory.empty()) directory = ".";
#if defined(_WIN32)
    static std::atomic<std::uint64_t> counter{0};
    const auto pid = static_cast<unsigned long>(GetCurrentProcessId());
    fs::path temp_path;
    for (int attempt = 0; attempt < 64; ++attempt) {
        const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
        const auto candidate = directory / (".frame3d-" + std::to_string(pid) + "-" + std::to_string(seq) + ".tmp");
        HANDLE h = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            temp_path = candidate;
            break;
        }
    }
    if (temp_path.empty()) throw std::runtime_error("cannot create temporary file for " + path.string());
    struct Temporary {
        fs::path path;
        ~Temporary() { std::error_code ec; fs::remove(path, ec); }
    } scratch{temp_path};
    {
        std::ofstream out(scratch.path, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("cannot open " + path.string());
        if (!bytes.empty()) {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        out.flush();
        if (!out) throw std::runtime_error("could not write image " + path.string());
    }
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (force ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(scratch.path.c_str(), path.c_str(), flags)) {
        const DWORD err = GetLastError();
        if (!force && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
            throw std::runtime_error(path.string() + " already exists; choose a different output or use --force");
        }
        throw std::system_error(static_cast<int>(err), std::system_category(), "cannot move output to " + path.string());
    }
#else
    auto name = (directory / ".frame3d-XXXXXX").string();
    const int fd = mkstemp(name.data());
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "cannot create " + path.string());
    struct Temporary {
        fs::path path;
        ~Temporary() { std::error_code error; fs::remove(path, error); }
    } scratch{name};
    auto* stream = fdopen(fd, "wb");
    if (!stream) {
        const int error = errno;
        close(fd);
        throw std::system_error(error, std::generic_category(), "cannot open " + path.string());
    }
    const auto complete = std::fwrite(bytes.data(), 1, bytes.size(), stream) == bytes.size();
    const auto closed = std::fclose(stream) == 0;
    if (!complete || !closed) throw std::runtime_error("could not write image " + path.string());
    if (force) fs::rename(scratch.path, path);
    else fs::create_hard_link(scratch.path, path);
#endif
}

class AtomicFileStream {
public:
    AtomicFileStream(const fs::path& dst, bool force) : dst_(dst), force_(force) {
        auto directory = dst.parent_path();
        if (directory.empty()) directory = ".";
#if defined(_WIN32)
        static std::atomic<std::uint64_t> counter{0};
        const auto pid = static_cast<unsigned long>(GetCurrentProcessId());
        for (int attempt = 0; attempt < 64; ++attempt) {
            const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
            const auto candidate = directory / (".frame3d-stream-" + std::to_string(pid) + "-" + std::to_string(seq) + ".tmp");
            HANDLE h = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
                tmp_ = candidate;
                break;
            }
        }
        if (tmp_.empty()) throw std::runtime_error("cannot create temporary file for " + dst.string());
        out_.open(tmp_, std::ios::binary | std::ios::trunc);
        if (!out_) throw std::runtime_error("cannot open " + dst.string());
#else
        auto name = (directory / ".frame3d-stream-XXXXXX").string();
        const int fd = mkstemp(name.data());
        if (fd < 0) throw std::system_error(errno, std::generic_category(), "cannot create " + dst.string());
        tmp_ = name;
        stream_ = fdopen(fd, "wb");
        if (!stream_) {
            const int error = errno;
            close(fd);
            std::error_code ec;
            fs::remove(tmp_, ec);
            tmp_.clear();
            throw std::system_error(error, std::generic_category(), "cannot open " + dst.string());
        }
#endif
    }

    ~AtomicFileStream() {
#if defined(_WIN32)
        if (out_.is_open()) out_.close();
#else
        if (stream_) { std::fclose(stream_); stream_ = nullptr; }
#endif
        if (!tmp_.empty()) {
            std::error_code ec;
            fs::remove(tmp_, ec);
        }
    }

    void write(std::span<const std::uint8_t> bytes) {
        if (bytes.empty()) return;
#if defined(_WIN32)
        out_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out_) throw std::runtime_error("could not write output " + dst_.string());
#else
        if (std::fwrite(bytes.data(), 1, bytes.size(), stream_) != bytes.size()) {
            throw std::runtime_error("could not write output " + dst_.string());
        }
#endif
    }

    void commit() {
#if defined(_WIN32)
        out_.flush();
        if (!out_) throw std::runtime_error("could not flush output " + dst_.string());
        out_.close();
        const DWORD flags = MOVEFILE_WRITE_THROUGH | (force_ ? MOVEFILE_REPLACE_EXISTING : 0);
        if (!MoveFileExW(tmp_.c_str(), dst_.c_str(), flags)) {
            const DWORD err = GetLastError();
            if (!force_ && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
                throw std::runtime_error(dst_.string() + " already exists; choose a different output or use --force");
            }
            throw std::system_error(static_cast<int>(err), std::system_category(), "cannot move output to " + dst_.string());
        }
        tmp_.clear();
#else
        const bool closed = std::fclose(stream_) == 0;
        stream_ = nullptr;
        if (!closed) throw std::runtime_error("could not write output " + dst_.string());
        if (force_) {
            fs::rename(tmp_, dst_);
            tmp_.clear();
        } else {
            fs::create_hard_link(tmp_, dst_);
            std::error_code ec;
            fs::remove(tmp_, ec);
            tmp_.clear();
        }
#endif
    }

private:
    fs::path dst_;
    fs::path tmp_;
    bool force_ = false;
#if defined(_WIN32)
    std::ofstream out_;
#else
    std::FILE* stream_ = nullptr;
#endif
};

std::string frame_filename(std::size_t index, OutputKind kind) {
    std::ostringstream name;
    name << "frame-" << std::setfill('0') << std::setw(4) << index << format_extension(kind);
    return name.str();
}

std::vector<Job> build_jobs(const RenderArgs& args, const fs::path& data,
                            const f::Orbit& base_orbit, const f::StyleOptions& base_style,
                            double default_explode, f::ExplodeMode explode_mode,
                            std::optional<double> duration) {
    auto apply_orbit_overrides = [&](f::Orbit& o) {
        if (!args.projection.empty()) o.projection = f::cli::parse_projection(args.projection);
        if (args.fov) o.vertical_fov_degrees = *args.fov;
        if (args.padding) o.padding = *args.padding;
    };
    const double base_exp = args.explode.value_or(default_explode);
    const double shot_time = args.time.value_or(0.0);
    const f::Vec3 obj_rot = args.object_rotation.value_or(f::Vec3{0, 0, 0});

    std::optional<f::Camera> explicit_cam;
    if (args.camera_pos || args.camera_target) {
        if (!args.camera_pos || !args.camera_target) {
            throw std::invalid_argument("--camera-pos and --camera-target must be set together");
        }
        f::Camera cam;
        cam.position = *args.camera_pos;
        cam.target = *args.camera_target;
        cam.up = args.camera_up.value_or(f::Vec3{0, 1, 0});
        cam.projection = !args.projection.empty()
            ? f::cli::parse_projection(args.projection)
            : (args.ortho_height ? f::Projection::orthographic : f::Projection::perspective);
        cam.vertical_fov_degrees = args.fov.value_or(45.0);
        cam.orthographic_height = args.ortho_height.value_or(2.0);
        cam.near_plane = args.near_plane.value_or(0.01);
        cam.far_plane = args.far_plane.value_or(100.0);
        explicit_cam = cam;
    }

    if (args.inspect_sheet) {
        auto orbit = base_orbit;
        if (args.azimuth) orbit.azimuth_degrees = *args.azimuth;
        if (args.elevation) orbit.elevation_degrees = *args.elevation;
        orbit.zoom *= args.zoom;
        apply_orbit_overrides(orbit);
        const std::pair<const char*, f::Style> panels[4] = {
            {"pbr", f::Style::pbr},
            {"clay", f::Style::clay},
            {"clay-wire", f::Style::clay_wire},
            {"normals", f::Style::normals},
        };
        std::vector<Job> result;
        for (const auto& [label, st] : panels) {
            f::StyleOptions opt = base_style;
            opt.style = st;
            result.push_back({{orbit, explicit_cam, shot_time, obj_rot, base_exp, explode_mode, opt}, label});
        }
        return result;
    }
    if (args.ortho_sheet) {
        std::vector<Job> result;
        for (const char* name : {"front", "right", "back", "left", "top", "bottom"}) {
            auto orbit = view(name, base_orbit);
            orbit.projection = f::Projection::orthographic;
            orbit.zoom *= args.zoom;
            if (args.padding) orbit.padding = *args.padding;
            result.push_back({{orbit, std::nullopt, shot_time, obj_rot, base_exp, explode_mode, std::nullopt}, name});
        }
        return result;
    }
    if (!args.views.empty() || args.sheet) {
        const auto views = args.views.empty()
            ? std::vector<std::string>{"front", "three-quarter", "right", "back"} : args.views;
        std::vector<Job> result;
        for (const auto& name : views) {
            auto orbit = view(name, base_orbit);
            orbit.zoom *= args.zoom;
            apply_orbit_overrides(orbit);
            result.push_back({{orbit, std::nullopt, shot_time, obj_rot, base_exp, explode_mode, std::nullopt}, name});
        }
        return result;
    }

    f::cli::Motion motion;
    if (!args.motion.empty()) motion = f::cli::motion_preset(data, args.motion);
    if (motion.explode_mode && args.explode_mode.empty() && default_explode == 0) {
        explode_mode = *motion.explode_mode;
    }
    if (!args.elevations.empty() && motion.mode != "orbit-grid") {
        throw std::invalid_argument("--elevations requires --motion orbit-grid");
    }
    if (((motion.mode == "explode" || motion.mode == "spin") && args.has_preset) || args.motion.empty()) {
        motion.start = base_orbit;
    } else {
        motion.start.projection = base_orbit.projection;
        motion.start.vertical_fov_degrees = base_orbit.vertical_fov_degrees;
        motion.start.padding = base_orbit.padding;
        motion.start.zoom = base_orbit.zoom;
    }
    if (args.azimuth) motion.start.azimuth_degrees = *args.azimuth;
    if (args.elevation) motion.start.elevation_degrees = *args.elevation;
    motion.start.zoom *= args.zoom;
    apply_orbit_overrides(motion.start);
    if (args.frames) motion.frames = *args.frames;
    if (motion.frames == 0 || motion.frames > 360) throw std::invalid_argument("frames must be in [1, 360]");
    if (explicit_cam && !args.motion.empty() && motion.mode != "explode" && motion.mode != "spin") {
        throw std::invalid_argument("camera motion cannot be combined with --camera-pos");
    }
    if (motion.mode == "orbit-grid") {
        if (args.elevation) throw std::invalid_argument("use --elevations with orbit-grid");
        if (!args.elevations.empty()) motion.elevations = args.elevations;
        if (motion.elevations.empty() || motion.elevations.size() > 64) {
            throw std::invalid_argument("orbit-grid requires 1 to 64 elevations");
        }
    } else {
        motion.elevations = {motion.start.elevation_degrees};
    }
    double t_start = 0.0;
    double t_end = duration.value_or(0.0);
    if (duration && (args.start_time || args.end_time)) {
        t_start = args.start_time.value_or(0.0);
        t_end = args.end_time.value_or(*duration);
        if (!std::isfinite(t_start) || !std::isfinite(t_end) || t_start < 0.0 || t_end > *duration || t_start > t_end) {
            throw std::invalid_argument("--start-time and --end-time must satisfy 0 <= start <= end <= clip duration");
        }
    }
    const auto count = motion.frames * motion.elevations.size();
    std::vector<Job> result;
    result.reserve(count);
    for (std::size_t frame = 0; frame < count; ++frame) {
        const auto index = frame % motion.frames;
        const double u = motion.frames > 1 ? static_cast<double>(index) / (motion.frames - 1) : 0.0;
        const double phase = motion.frames > 0 ? static_cast<double>(index) / motion.frames : 0.0;
        auto orbit = motion.start;
        orbit.elevation_degrees = motion.elevations[frame / motion.frames];
        f::Vec3 shot_rot = obj_rot;
        double shot_explode = base_exp;
        if (motion.mode == "showcase") {
            const double s = std::sin(phase * 2.0 * std::numbers::pi);
            const double c = 0.5 - 0.5 * std::cos(phase * 2.0 * std::numbers::pi);
            orbit.azimuth_degrees += motion.sweep_degrees * s;
            orbit.elevation_degrees += motion.elevation_swing * c;
        } else if (motion.mode == "explode") {
            // Loop without duplicating endpoints. Ease into a short inspection hold.
            const double t = std::min(1.0, std::min(phase, 1 - phase) * 2.5);
            shot_explode = args.explode.value_or(motion.explode_max) * t * t * (3 - 2*t);
        } else if (motion.mode == "spin") {
            shot_rot[1] += motion.sweep_degrees * phase;
        } else if (motion.mode == "reveal" || motion.mode == "push-in") {
            const double ease = u * u * (3.0 - 2.0 * u);
            if (motion.mode == "reveal") {
                orbit.azimuth_degrees += motion.sweep_degrees * ease;
                orbit.elevation_degrees = motion.start.elevation_degrees + (motion.end_elevation - motion.start.elevation_degrees) * ease;
            }
            orbit.zoom = (motion.start_zoom + (motion.end_zoom - motion.start_zoom) * ease) * motion.start.zoom;
        } else if (motion.mode == "turntable" || motion.mode == "orbit-grid") {
            orbit.azimuth_degrees += motion.sweep_degrees * phase;
        } else {
            throw std::invalid_argument("unknown motion mode " + motion.mode);
        }
        const auto t = duration && !args.time && motion.mode != "orbit-grid"
            ? (motion.frames > 1 ? t_start + (t_end - t_start) * u : t_start)
            : shot_time;
        result.push_back({{orbit, explicit_cam, t, shot_rot, shot_explode, explode_mode, std::nullopt}, ""});
    }
    return result;
}

struct RenderResult {
    std::vector<fs::path> outputs;
    std::size_t shots = 0;
    std::string adapter_name;
    std::string device;
    json parts = nullptr;
};

RenderResult execute_render(const RenderArgs& args, const fs::path& data,
                            std::optional<f::Renderer>& renderer_slot,
                            AssetCache* asset_cache) {
    if (args.input.empty()) throw std::invalid_argument("missing model input path");
    if (args.output.empty() && args.directory.empty()) throw std::invalid_argument("set --output or --output-dir");
    if (!args.output.empty() && !args.directory.empty()) throw std::invalid_argument("set only one of --output or --output-dir");
    const bool to_stdout = args.output == "-";
    if (to_stdout && args.machine) throw std::invalid_argument("--json cannot be combined with --output -");
    if (args.time && args.clip.empty() && !args.clip_index) {
        throw std::invalid_argument("--time requires --clip or --clip-index");
    }
    if ((args.start_time || args.end_time) && args.clip.empty() && !args.clip_index) {
        throw std::invalid_argument("--start-time and --end-time require --clip or --clip-index");
    }
    if ((args.start_time || args.end_time) && args.time) {
        throw std::invalid_argument("--start-time and --end-time cannot be combined with --time");
    }
    if (args.frames && args.motion.empty() && args.clip.empty() && !args.clip_index) {
        throw std::invalid_argument("--frames requires --motion or an animation clip");
    }
    if (!args.elevations.empty() && args.motion.empty()) throw std::invalid_argument("--elevations requires --motion orbit-grid");
    if ((!args.motion.empty() || args.frames) && (!args.views.empty() || args.sheet || args.inspect_sheet || args.ortho_sheet)) {
        throw std::invalid_argument("motion and frames cannot be combined with named views or sheets");
    }
    if (args.data_pack && args.directory.empty()) throw std::invalid_argument("--data-pack requires --output-dir");
    if (args.camera_pos && (!args.views.empty() || args.sheet || args.ortho_sheet || args.azimuth || args.elevation)) {
        throw std::invalid_argument("--camera-pos cannot be combined with --view, --azimuth, --elevation, --contact-sheet, or --ortho-sheet");
    }
    if (!args.variant.empty() && args.variant_index) {
        throw std::invalid_argument("use only one of --variant or --variant-index");
    }
    if (!args.clip.empty() && args.clip_index) {
        throw std::invalid_argument("use only one of --clip or --clip-index");
    }
    const int sheet_count = (args.sheet ? 1 : 0) + (args.inspect_sheet ? 1 : 0) + (args.ortho_sheet ? 1 : 0);
    if (sheet_count > 1) {
        throw std::invalid_argument("use only one of --contact-sheet, --inspect-sheet, or --ortho-sheet");
    }
    if (sheet_count > 0 && !args.directory.empty()) {
        throw std::invalid_argument("sheet outputs require --output, not --output-dir");
    }
    if ((args.inspect_sheet || args.ortho_sheet) && !args.views.empty()) {
        throw std::invalid_argument("--inspect-sheet and --ortho-sheet cannot be combined with --view");
    }
    if (args.data_pack && sheet_count > 0) {
        throw std::invalid_argument("--data-pack cannot be combined with sheet outputs");
    }
    if ((!args.views.empty() || args.sheet || args.ortho_sheet) && (args.azimuth || args.elevation)) {
        throw std::invalid_argument("--view, --contact-sheet, and --ortho-sheet cannot be combined with --azimuth or --elevation");
    }
    if (args.depth_format != "pfm" && args.depth_format != "exr" && args.depth_format != "both") {
        throw std::invalid_argument("--depth-format must be pfm, exr, or both");
    }
    if (!std::isfinite(args.fps) || args.fps < 1.0f || args.fps > 120.0f) {
        throw std::invalid_argument("--fps must be in [1, 120]");
    }
    if (!std::isfinite(args.webp_quality) || args.webp_quality < 0.0f || args.webp_quality > 100.0f) {
        throw std::invalid_argument("--webp-quality must be in [0, 100]");
    }
    if (!std::isfinite(args.jpeg_quality) || args.jpeg_quality < 1.0f || args.jpeg_quality > 100.0f) {
        throw std::invalid_argument("--jpeg-quality must be in [1, 100]");
    }
    if (args.msaa && *args.msaa != 1u && *args.msaa != 2u && *args.msaa != 4u) {
        throw std::invalid_argument("--msaa must be 1, 2, or 4");
    }
    if (args.exposure && (!std::isfinite(*args.exposure) || *args.exposure < -8.0f || *args.exposure > 8.0f)) {
        throw std::invalid_argument("--exposure must be in [-8, 8]");
    }
    if (args.floor_reflection && (!std::isfinite(*args.floor_reflection) || *args.floor_reflection < 0.0f || *args.floor_reflection > 1.0f)) {
        throw std::invalid_argument("--floor-reflection must be in [0, 1]");
    }
    if (args.shadow_opacity && (!std::isfinite(*args.shadow_opacity) || *args.shadow_opacity < 0.0f || *args.shadow_opacity > 1.0f)) {
        throw std::invalid_argument("--shadow-opacity must be in [0, 1]");
    }
    if (args.shadow_softness && (!std::isfinite(*args.shadow_softness) || *args.shadow_softness < 0.0f || *args.shadow_softness > 1.0f)) {
        throw std::invalid_argument("--shadow-softness must be in [0, 1]");
    }
    if (args.padding && (!std::isfinite(*args.padding) || *args.padding <= 0.0)) {
        throw std::invalid_argument("--padding must be positive");
    }

    const OutputKind kind = parse_output_kind(!args.format.empty()
        ? args.format
        : (args.directory.empty()
            ? (to_stdout ? "png" : fs::path(f::detail::path_from_utf8(args.output)).extension().string())
            : "png"));
    const bool is_video = (kind == OutputKind::mp4 || kind == OutputKind::webm);
    if (is_video && !args.directory.empty()) {
        throw std::invalid_argument("mp4 and webm require --output, not --output-dir");
    }
    if (is_video && to_stdout) {
        throw std::invalid_argument("mp4 and webm require a file path for --output (use --format rgba -o - to pipe to ffmpeg)");
    }
    if (args.data_pack && (is_video || kind == OutputKind::rgba)) {
        throw std::invalid_argument("--data-pack requires png, webp, jpg, or gif for RGB output");
    }

    std::optional<f::MaterialPreview> preview;
    if (!args.material.empty()) {
        auto& p = preview.emplace();
        p.shape = f::material_shape(args.material);
        p.material_index = args.material_index.value_or(0);
        p.tiles = args.tiles.value_or(1);
        p.height_map = f::detail::path_from_utf8(args.height_map);
        p.displacement = args.displacement.value_or(p.height_map.empty() ? 0.f : 0.1f);
    } else if (args.material_index || args.tiles || args.displacement || !args.height_map.empty()) {
        throw std::invalid_argument("material options require --material");
    }
    const fs::path input_path = f::detail::path_from_utf8(args.input);
    std::optional<f::Asset> owned_asset;
    const f::Asset* asset_ptr = nullptr;
    if (asset_cache) {
        asset_ptr = &asset_cache->load(input_path, preview);
    } else {
        owned_asset = preview ? f::Asset::load_material(input_path, *preview) : f::Asset::load(input_path);
        asset_ptr = &*owned_asset;
    }
    const f::Asset& asset = *asset_ptr;

    f::RenderRequest request;
    request.size = parse_size(args.extent);
    f::Orbit base_orbit{args.azimuth.value_or(35.0), args.elevation.value_or(22.0), 1.0};
    double default_explode = 0.0;
    f::ExplodeMode explode_mode = f::ExplodeMode::radial;
    if (args.has_preset && !args.preset.empty()) {
        const auto sp = f::cli::scene_preset(data, args.preset, args.material);
        request.lighting = sp.lighting;
        request.style = sp.style;
        request.floor = sp.floor;
        request.backdrop = sp.backdrop;
        request.post = sp.post;
        base_orbit = sp.orbit;
        default_explode = sp.explode;
        explode_mode = sp.explode_mode;
    } else {
        request.lighting = f::cli::lighting_preset(data, preview && !args.has_lighting ? "swatch" : args.lighting);
        if (preview) {
            const bool flat = args.material == "folds" || args.material == "table";
            base_orbit.azimuth_degrees = args.azimuth.value_or(flat ? -33 : 0);
            base_orbit.elevation_degrees = args.elevation.value_or(flat ? 54 : args.material == "drape" ? 1 : 0);
            base_orbit.padding = flat ? 1.1 : 1.025;
            request.post.ssao = true;
            request.post.ssao_radius = 0.13f;
            request.post.saturation = args.material == "drape" ? .79f : .94f;
        }
    }
    if (args.has_preset && args.has_lighting) {
        const auto background = request.lighting.background;
        request.lighting = f::cli::lighting_preset(data, args.lighting);
        request.lighting.background = background;
    }
    if (!args.environment.empty()) {
        const fs::path bundled_jpg = data / "environments" / (args.environment + ".jpg");
        const fs::path bundled_ktx = data / "environments" / (args.environment + ".ktx");
        const bool bare_name = !args.environment.starts_with("procedural:") &&
            args.environment.find('/') == std::string::npos &&
            args.environment.find('\\') == std::string::npos &&
            args.environment.find('.') == std::string::npos;
        const auto is_procedural_name = [](std::string_view n) {
            return n == "neutral" || n == "swatch" || n == "softbox" || n == "low-key" ||
                   n == "color-gels" || n == "studio" || n == "gallery" || n == "showroom" ||
                   n == "pastel" || n == "dramatic" || n == "warm" || n == "editorial" || n == "cad";
        };
        if (bare_name && fs::is_regular_file(bundled_jpg)) {
            request.lighting.indirect_light = bundled_jpg;
        } else if (bare_name && fs::is_regular_file(bundled_ktx)) {
            request.lighting.indirect_light = bundled_ktx;
        } else if (bare_name && is_procedural_name(args.environment)) {
            request.lighting.indirect_light = "procedural:" + args.environment;
        } else {
            request.lighting.indirect_light = f::detail::path_from_utf8(args.environment);
        }
    }
    if (args.env_rotation) request.lighting.indirect_rotation_degrees = *args.env_rotation;
    if (args.env_intensity) request.lighting.indirect_intensity = *args.env_intensity;
    if (args.background) {
        request.lighting.background = *args.background;
        if (args.backdrop.empty()) request.backdrop.mode = f::BackdropMode::solid;
    }
    if (!args.style.empty()) request.style.style = f::cli::parse_style(args.style);
    if (!args.floor.empty()) request.floor.mode = f::cli::parse_floor_mode(args.floor);
    if (args.floor_reflection) request.floor.reflection = *args.floor_reflection;
    if (args.shadow_opacity) request.floor.shadow_opacity = *args.shadow_opacity;
    if (args.shadow_softness) request.lighting.shadow_softness = *args.shadow_softness;
    if (!args.floor_texture.empty()) request.floor.texture = f::detail::path_from_utf8(args.floor_texture);
    if (!args.backdrop.empty()) {
        request.backdrop.mode = f::cli::parse_backdrop_mode(args.backdrop);
        if (!args.background) request.lighting.background[3] = 1;
    }
    if (args.backdrop_colors) {
        request.backdrop.top_or_center = args.backdrop_colors->first;
        request.backdrop.bottom_or_edge = args.backdrop_colors->second;
        if (args.backdrop.empty() && request.backdrop.mode == f::BackdropMode::solid) {
            request.backdrop.mode = f::BackdropMode::radial;
        }
        if (!args.background) request.lighting.background[3] = 1;
    }
    if (!args.explode_mode.empty()) explode_mode = f::cli::parse_explode_mode(args.explode_mode);
    if (!args.tone_mapper.empty()) request.post.tone_mapper = f::cli::parse_tone_mapper(args.tone_mapper);
    if (args.exposure) request.post.exposure = *args.exposure;
    if (args.msaa) request.post.msaa = static_cast<std::uint8_t>(*args.msaa);
    if (args.ssao) request.post.ssao = *args.ssao;
    if (args.bloom) request.post.bloom = *args.bloom;
    if (args.vignette) request.post.vignette = *args.vignette;
    if (args.dof) request.post.dof = *args.dof;
    // A fixed-angle dolly uses the optically centered target of a still.
    request.lock_camera_pivot = args.motion != "push-in" && (!args.motion.empty() || (args.frames && *args.frames > 1));
    if (args.transparent) {
        request.lighting.background = {};
        request.backdrop.mode = f::BackdropMode::solid;
        // Keep transparent renders truly transparent unless an opaque physical floor was explicitly requested.
        if (args.floor.empty() &&
            (request.floor.mode == f::FloorMode::matte ||
             request.floor.mode == f::FloorMode::satin ||
             request.floor.mode == f::FloorMode::glossy)) {
            request.floor.mode = f::FloorMode::shadow_catcher;
        }
    }
    if (args.scene) request.scene = *args.scene;
    if (!args.clip.empty()) request.clip = named_clip(asset.info(), args.clip);
    if (args.clip_index) request.clip = *args.clip_index;
    if (!args.variant.empty()) request.variant = resolve_variant(asset.info(), args.variant);
    if (args.variant_index) request.variant = *args.variant_index;
    for (const auto& spec : args.nodes) request.nodes.push_back(resolve_node(asset.info(), spec));
    for (const auto idx : args.node_indices) request.nodes.push_back(idx);

    std::optional<double> duration;
    if (request.clip) {
        if (*request.clip >= asset.info().clips.size()) throw std::invalid_argument("--clip-index is out of range");
        duration = asset.info().clips[*request.clip].duration_seconds;
    }

    const auto plan = build_jobs(args, data, base_orbit, request.style, default_explode, explode_mode, duration);

    auto ensure_renderer = [&]() -> f::Renderer& {
        if (!renderer_slot) {
            f::detail::send_renderer_logs_to_stderr();
            renderer_slot.emplace(f::RendererOptions{parse_device(args.device), args.max_texture_size});
        }
        return *renderer_slot;
    };

    auto build_parts_json = [&](bool shaded) {
        auto parts_json = json::array();
        std::size_t pid = 0;
        for (const auto& node : asset.info().nodes) {
            if (!node.has_mesh) continue;
            const auto rgb = f::part_color(pid, shaded);
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", rgb[0], rgb[1], rgb[2]);
            parts_json.push_back({{"part", pid}, {"node", node.id}, {"name", node.name}, {"color", hex}});
            ++pid;
        }
        return parts_json;
    };

    if (args.data_pack) {
        const fs::path out_dir = f::detail::path_from_utf8(args.directory);
        fs::create_directories(out_dir);
        const bool write_pfm = (args.depth_format == "pfm" || args.depth_format == "both");
        const bool write_exr = (args.depth_format == "exr" || args.depth_format == "both");
        const auto rgb_format = to_image_format(kind);
        const float rgb_quality = rgb_format == f::ImageFormat::jpeg ? args.jpeg_quality : args.webp_quality;
        const std::pair<const char*, f::Style> modalities[4] = {
            {"rgb", request.style.style},
            {"depth", f::Style::depth},
            {"normals", f::Style::normals},
            {"part-id", f::Style::part_id},
        };
        request.shots.clear();
        std::vector<fs::path> out_paths;
        const std::string ext = format_extension(kind);
        for (std::size_t fi = 0; fi < plan.size(); ++fi) {
            std::ostringstream prefix;
            if (plan.size() > 1) prefix << "frame-" << std::setfill('0') << std::setw(4) << fi << "-";
            for (std::size_t mi = 0; mi < 4; ++mi) {
                const auto& [mname, mstyle] = modalities[mi];
                f::Shot sh = plan[fi].shot;
                f::StyleOptions so = request.style;
                so.style = mstyle;
                sh.style = so;
                request.shots.push_back(sh);
                const std::string mext = mi == 0 ? ext : ".png";
                out_paths.push_back(out_dir / (prefix.str() + mname + mext));
            }
        }
        const auto pfm_offset = out_paths.size();
        if (write_pfm) {
            for (std::size_t fi = 0; fi < plan.size(); ++fi) {
                auto path = out_paths[fi * 4 + 1];
                out_paths.push_back(path.replace_extension(".pfm"));
            }
        }
        const auto exr_offset = out_paths.size();
        if (write_exr) {
            for (std::size_t fi = 0; fi < plan.size(); ++fi) {
                auto path = out_paths[fi * 4 + 1];
                out_paths.push_back(path.replace_extension(".exr"));
            }
        }
        const fs::path cam_path = out_dir / "camera.json";
        for (const auto& p : out_paths) {
            if (!args.force && fs::exists(p)) {
                throw std::runtime_error(f::detail::path_to_utf8(p) + " already exists; choose a different output or use --force");
            }
        }
        if (!args.force && fs::exists(cam_path)) {
            throw std::runtime_error(f::detail::path_to_utf8(cam_path) + " already exists; choose a different output or use --force");
        }
        std::vector<f::Camera> cameras(plan.size());
        std::vector<std::pair<double, double>> depth_ranges(plan.size(), {0.0, 1.0});
        request.on_camera = [&](std::size_t shot_idx, const f::Camera& c) {
            const std::size_t fi = shot_idx / 4;
            const std::size_t mod = shot_idx % 4;
            if (mod == 0 && fi < cameras.size()) cameras[fi] = c;
        };
        request.on_depth = [&](std::size_t index, std::span<const float> z, double near_z, double far_z) {
            if (index % 4 != 1) return;
            const auto fi = index / 4;
            depth_ranges[fi] = {near_z, far_z};
            if (write_pfm) write_atomic(out_paths[pfm_offset + fi], depth_pfm(request.size, z), args.force);
            if (write_exr) write_atomic(out_paths[exr_offset + fi], f::encode_depth_exr(request.size, z), args.force);
        };
        class AsyncFrameWriter {
        public:
            explicit AsyncFrameWriter(unsigned threads) : max_queued_(std::max(4u, threads * 2u)) {
                const unsigned n = std::clamp(threads, 1u, 6u);
                workers_.reserve(n);
                for (unsigned i = 0; i < n; ++i) {
                    workers_.emplace_back([this] { run(); });
                }
            }
            ~AsyncFrameWriter() { shutdown_noexcept(); }

            void submit(std::function<void()> task) {
                std::unique_lock<std::mutex> lock(mu_);
                cv_space_.wait(lock, [this] { return err_ || tasks_.size() < max_queued_; });
                if (err_) return;
                tasks_.push_back(std::move(task));
                lock.unlock();
                cv_work_.notify_one();
            }

            void finish() {
                shutdown_noexcept();
                if (err_) std::rethrow_exception(err_);
            }

        private:
            void run() {
                for (;;) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(mu_);
                        cv_work_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
                        if (stop_ && tasks_.empty()) return;
                        task = std::move(tasks_.front());
                        tasks_.pop_front();
                    }
                    cv_space_.notify_one();
                    try {
                        task();
                    } catch (...) {
                        std::lock_guard<std::mutex> lock(mu_);
                        if (!err_) err_ = std::current_exception();
                        cv_space_.notify_all();
                    }
                }
            }

            void shutdown_noexcept() {
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (joined_) return;
                    stop_ = true;
                }
                cv_work_.notify_all();
                for (auto& w : workers_) if (w.joinable()) w.join();
                joined_ = true;
            }

            unsigned max_queued_ = 8;
            std::mutex mu_;
            std::condition_variable cv_work_, cv_space_;
            std::deque<std::function<void()>> tasks_;
            std::vector<std::thread> workers_;
            std::exception_ptr err_;
            bool stop_ = false, joined_ = false;
        };

        auto& renderer = ensure_renderer();
        const unsigned hc = std::thread::hardware_concurrency();
        AsyncFrameWriter writer(hc > 1 ? std::min(hc, 4u) : 2u);
        renderer.render(asset, request, [&](std::size_t idx, f::Image&& frame) {
            const std::size_t mod = idx % 4;
            const auto fmt = mod == 0 ? rgb_format : f::ImageFormat::png;
            const float q = mod == 0 ? rgb_quality : args.webp_quality;
            const fs::path target = out_paths[idx];
            const bool force = args.force;
            auto img = std::make_shared<f::Image>(std::move(frame));
            writer.submit([img = std::move(img), target, fmt, q, force]() {
                write_atomic(target, f::encode(*img, fmt, q), force);
            });
        });
        writer.finish();
        auto frames_json = json::array();
        for (std::size_t fi = 0; fi < plan.size(); ++fi) {
            const auto& c = cameras[fi];
            const double fy = c.projection == f::Projection::perspective
                ? (0.5 * request.size.height) / std::tan(c.vertical_fov_degrees * std::numbers::pi / 360.0) : 0.0;
            json frame_entry = {
                {"frame", fi},
                {"rgb", f::detail::path_to_utf8(out_paths[fi * 4 + 0].filename())},
                {"depth", f::detail::path_to_utf8(out_paths[fi * 4 + 1].filename())},
                {"normals", f::detail::path_to_utf8(out_paths[fi * 4 + 2].filename())},
                {"part_id", f::detail::path_to_utf8(out_paths[fi * 4 + 3].filename())},
                {"camera", {
                    {"projection", c.projection == f::Projection::perspective ? "perspective" : "orthographic"},
                    {"width", request.size.width},
                    {"height", request.size.height},
                    {"position", c.position},
                    {"target", c.target},
                    {"up", c.up},
                    {"fov_y_degrees", c.vertical_fov_degrees},
                    {"orthographic_height", c.orthographic_height},
                    {"fx", fy}, {"fy", fy},
                    {"cx", 0.5 * request.size.width}, {"cy", 0.5 * request.size.height},
                    {"near", c.near_plane}, {"far", c.far_plane},
                    {"depth_near", depth_ranges[fi].first}, {"depth_far", depth_ranges[fi].second},
                }},
            };
            if (write_pfm) frame_entry["depth_z"] = f::detail::path_to_utf8(out_paths[pfm_offset + fi].filename());
            if (write_exr) frame_entry["depth_exr"] = f::detail::path_to_utf8(out_paths[exr_offset + fi].filename());
            frames_json.push_back(std::move(frame_entry));
        }
        auto parts = build_parts_json(false);
        const json meta = {
            {"model", f::detail::path_to_utf8(input_path.filename())},
            {"depth_encoding", {{"axis", "camera_forward"}, {"units", "scene"}, {"background", 0},
                                {"levels", 16777215}, {"quantization_range", "camera_clip_planes"}, {"preview", "near_white"}}},
            {"frames", std::move(frames_json)},
            {"parts", parts},
        };
        const std::string meta_str = meta.dump(2) + "\n";
        write_atomic(cam_path, std::vector<std::uint8_t>(meta_str.begin(), meta_str.end()), args.force);
        out_paths.push_back(cam_path);
        return {std::move(out_paths), plan.size() * 4, renderer.adapter().name,
                renderer.adapter().device == f::Device::hardware ? "gpu" : "cpu", std::move(parts)};
    }

    request.shots.clear();
    for (const auto& job : plan) request.shots.push_back(job.shot);

    const bool make_sheet = args.sheet || args.inspect_sheet || args.ortho_sheet;
    const bool make_animation = !make_sheet && args.directory.empty() && plan.size() > 1 &&
        (kind == OutputKind::webp || kind == OutputKind::gif);
    const bool stream_rgba = !make_sheet && args.directory.empty() && kind == OutputKind::rgba;
    const float quality = kind == OutputKind::jpeg ? args.jpeg_quality : args.webp_quality;
    std::optional<f::cli::ContactSheet> contact;
    if (make_sheet) contact.emplace(request.size, plan.size(), request.backdrop.mode == f::BackdropMode::solid && request.lighting.background[3] < 1);
    std::vector<fs::path> paths;
    if (!args.directory.empty()) {
        const fs::path out_dir = f::detail::path_from_utf8(args.directory);
        fs::create_directories(out_dir);
        for (std::size_t index = 0; index < plan.size(); ++index) {
            paths.push_back(out_dir / frame_filename(index, kind));
        }
    } else {
        if (!contact && !make_animation && !is_video && !stream_rgba && plan.size() > 1) {
            throw std::invalid_argument("multiple views or frames require --output-dir, --contact-sheet, or an animated/video format (.webp, .gif, .mp4, .webm, rgba)");
        }
        paths.emplace_back(to_stdout ? fs::path("-") : f::detail::path_from_utf8(args.output));
    }
    if (!to_stdout) {
        for (const auto& path : paths) {
            if (!args.force && fs::exists(path)) {
                throw std::runtime_error(f::detail::path_to_utf8(path) + " already exists; choose a different output or use --force");
            }
        }
    }
    auto emit_bytes = [&](const fs::path& dst, const std::vector<std::uint8_t>& bytes) {
        if (to_stdout) write_stdout_binary(bytes);
        else write_atomic(dst, bytes, args.force);
    };

    auto& renderer = ensure_renderer();
    if (is_video) {
        FfmpegPipe pipe(paths[0], kind, request.size, args.fps, args.force);
        renderer.render(asset, request, [&](std::size_t, f::Image&& frame) {
            pipe.write_frame(frame.pixels);
        });
        pipe.close_and_check();
    } else if (make_animation) {
        std::uint64_t max_anim_bytes = 512ull * 1024ull * 1024ull;
        if (const char* env_mb = std::getenv("FRAME3D_MAX_ANIMATION_MB"); env_mb && *env_mb) {
            try {
                const auto mb = std::stoull(env_mb);
                if (mb > 0) max_anim_bytes = mb * 1024ull * 1024ull;
            } catch (...) {}
        }
        const std::uint64_t frame_bytes = static_cast<std::uint64_t>(request.size.width) * request.size.height * 4ull;
        if (plan.size() > max_anim_bytes / std::max<std::uint64_t>(1, frame_bytes)) {
            throw std::invalid_argument(
                "in-memory animation buffer exceeds limit (" + std::to_string(max_anim_bytes / (1024ull * 1024ull)) +
                " MB); reduce --size or --frames, or stream via --output-dir, --format mp4, or --format rgba");
        }
        std::vector<f::Image> frames;
        frames.reserve(plan.size());
        renderer.render(asset, request, [&](std::size_t, f::Image&& frame) {
            frames.push_back(std::move(frame));
        });
        emit_bytes(paths[0], f::encode_animation(frames, to_image_format(kind), args.fps, quality));
    } else if (stream_rgba && !to_stdout) {
        AtomicFileStream stream(paths[0], args.force);
        renderer.render(asset, request, [&](std::size_t, f::Image&& frame) {
            stream.write(frame.pixels);
        });
        stream.commit();
    } else if (!contact && !to_stdout && !stream_rgba && plan.size() > 1) {
        const unsigned hc = std::thread::hardware_concurrency();
        const unsigned threads = hc > 1 ? std::min(hc, 4u) : 2u;
        std::mutex mu;
        std::condition_variable cv_work, cv_space;
        std::deque<std::pair<std::size_t, f::Image>> queue;
        std::exception_ptr err;
        bool stop = false;
        const std::size_t max_q = std::max<std::size_t>(4, threads * 2);
        std::vector<std::thread> workers;
        workers.reserve(threads);
        for (unsigned ti = 0; ti < threads; ++ti) {
            workers.emplace_back([&]() {
                for (;;) {
                    std::pair<std::size_t, f::Image> item;
                    {
                        std::unique_lock<std::mutex> lock(mu);
                        cv_work.wait(lock, [&] { return stop || !queue.empty(); });
                        if (stop && queue.empty()) return;
                        item = std::move(queue.front());
                        queue.pop_front();
                    }
                    cv_space.notify_one();
                    try {
                        if (kind == OutputKind::rgba) write_atomic(paths[item.first], item.second.pixels, args.force);
                        else write_atomic(paths[item.first], f::encode(item.second, to_image_format(kind), quality), args.force);
                    } catch (...) {
                        std::lock_guard<std::mutex> lock(mu);
                        if (!err) err = std::current_exception();
                        cv_space.notify_all();
                    }
                }
            });
        }
        try {
            renderer.render(asset, request, [&](std::size_t index, f::Image&& frame) {
                std::unique_lock<std::mutex> lock(mu);
                cv_space.wait(lock, [&] { return err || queue.size() < max_q; });
                if (err) std::rethrow_exception(err);
                queue.emplace_back(index, std::move(frame));
                lock.unlock();
                cv_work.notify_one();
            });
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(mu);
                stop = true;
            }
            cv_work.notify_all();
            for (auto& w : workers) if (w.joinable()) w.join();
            throw;
        }
        {
            std::lock_guard<std::mutex> lock(mu);
            stop = true;
        }
        cv_work.notify_all();
        for (auto& w : workers) if (w.joinable()) w.join();
        if (err) std::rethrow_exception(err);
    } else {
        renderer.render(asset, request, [&](std::size_t index, f::Image&& frame) {
            if (contact) contact->add(index, frame, plan[index].label);
            else if (kind == OutputKind::rgba) emit_bytes(paths[to_stdout ? 0 : index], frame.pixels);
            else emit_bytes(paths[to_stdout ? 0 : index], f::encode(frame, to_image_format(kind), quality));
        });
        if (contact) {
            if (kind == OutputKind::rgba) emit_bytes(paths[0], contact->image().pixels);
            else emit_bytes(paths[0], f::encode(contact->image(), to_image_format(kind), quality));
        }
    }

    json parts = nullptr;
    if (request.style.style == f::Style::parts || request.style.style == f::Style::part_id) {
        parts = build_parts_json(request.style.style == f::Style::parts);
    }
    return {std::move(paths), plan.size(), renderer.adapter().name,
            renderer.adapter().device == f::Device::hardware ? "gpu" : "cpu", std::move(parts)};
}

f::Vec3 json_vec3(const json& val, std::string_view field) {
    if (val.is_string()) return parse_vec3(val.get<std::string>(), field);
    if (val.is_array() && val.size() == 3) {
        return {val[0].get<double>(), val[1].get<double>(), val[2].get<double>()};
    }
    throw std::invalid_argument(std::string(field) + " must be [x,y,z] or \"x,y,z\"");
}

RenderArgs parse_batch_render_args(const json& j, const std::string& default_device, std::uint32_t max_tex) {
    RenderArgs args;
    args.device = default_device;
    args.max_texture_size = max_tex;
    args.machine = true;
    if (j.contains("input")) args.input = j.at("input").get<std::string>();
    else if (j.contains("model")) args.input = j.at("model").get<std::string>();
    if (j.contains("output")) args.output = j.at("output").get<std::string>();
    if (args.output == "-") {
        throw std::invalid_argument("batch mode does not allow stdout output ('-')");
    }
    if (j.contains("output_dir")) args.directory = j.at("output_dir").get<std::string>();
    if (j.contains("size")) {
        const auto& sz = j.at("size");
        if (sz.is_number_integer()) args.extent = std::to_string(sz.get<std::uint32_t>());
        else if (sz.is_array() && sz.size() == 2) {
            args.extent = std::to_string(sz[0].get<std::uint32_t>()) + "x" + std::to_string(sz[1].get<std::uint32_t>());
        } else {
            args.extent = sz.get<std::string>();
        }
    }
    if (j.contains("format")) args.format = j.at("format").get<std::string>();
    if (j.contains("depth_format")) args.depth_format = j.at("depth_format").get<std::string>();
    if (j.contains("webp_quality")) args.webp_quality = j.at("webp_quality").get<float>();
    if (j.contains("jpeg_quality")) args.jpeg_quality = j.at("jpeg_quality").get<float>();
    if (j.contains("fps")) args.fps = j.at("fps").get<float>();
    if (j.contains("material")) args.material = j.at("material").get<std::string>();
    if (j.contains("material_index")) args.material_index = j.at("material_index").get<std::size_t>();
    if (j.contains("tiles")) args.tiles = j.at("tiles").get<float>();
    if (j.contains("height_map")) args.height_map = j.at("height_map").get<std::string>();
    if (j.contains("displacement")) args.displacement = j.at("displacement").get<float>();
    if (j.contains("preset")) { args.preset = j.at("preset").get<std::string>(); args.has_preset = true; }
    if (j.contains("lighting")) { args.lighting = j.at("lighting").get<std::string>(); args.has_lighting = true; }
    if (j.contains("environment")) args.environment = j.at("environment").get<std::string>();
    if (j.contains("env_rotation")) args.env_rotation = j.at("env_rotation").get<float>();
    if (j.contains("env_intensity")) args.env_intensity = j.at("env_intensity").get<float>();
    if (j.contains("background")) {
        const auto& bg = j.at("background");
        if (bg.is_string()) args.background = parse_color(bg.get<std::string>());
        else if (bg.is_array() && (bg.size() == 3 || bg.size() == 4)) {
            args.background = f::Color{bg[0].get<float>(), bg[1].get<float>(), bg[2].get<float>(),
                                       bg.size() == 4 ? bg[3].get<float>() : 1.0f};
        } else {
            throw std::invalid_argument("background must be hex string or [r,g,b(,a)]");
        }
    }
    if (j.contains("style")) args.style = j.at("style").get<std::string>();
    if (j.contains("floor")) args.floor = j.at("floor").get<std::string>();
    if (j.contains("floor_reflection")) args.floor_reflection = j.at("floor_reflection").get<float>();
    if (j.contains("shadow_opacity")) args.shadow_opacity = j.at("shadow_opacity").get<float>();
    if (j.contains("shadow_softness")) args.shadow_softness = j.at("shadow_softness").get<float>();
    if (j.contains("floor_texture")) args.floor_texture = j.at("floor_texture").get<std::string>();
    if (j.contains("backdrop")) args.backdrop = j.at("backdrop").get<std::string>();
    if (j.contains("backdrop_colors")) {
        const auto& bc = j.at("backdrop_colors");
        if (bc.is_string()) {
            args.backdrop_colors = parse_backdrop_colors(bc.get<std::string>());
        } else if (bc.is_array() && bc.size() == 2) {
            auto parse_one = [](const json& v) -> f::Color {
                if (v.is_string()) return parse_srgb_color(v.get<std::string>(), "backdrop_colors");
                if (v.is_array() && (v.size() == 3 || v.size() == 4)) {
                    f::Color c{v[0].get<float>(), v[1].get<float>(), v[2].get<float>(),
                               v.size() == 4 ? v[3].get<float>() : 1.0f};
                    for (float ch : c) {
                        if (!(ch >= 0.0f && ch <= 1.0f)) throw std::invalid_argument("backdrop_colors values must be in [0, 1]");
                    }
                    return c;
                }
                throw std::invalid_argument("backdrop_colors entries must be hex strings or [r,g,b(,a)]");
            };
            args.backdrop_colors = {parse_one(bc[0]), parse_one(bc[1])};
        } else {
            throw std::invalid_argument("backdrop_colors must be \"#rrggbb,#rrggbb\" or a 2-element array");
        }
    }
    if (j.contains("projection")) args.projection = j.at("projection").get<std::string>();
    if (j.contains("tone_mapper")) args.tone_mapper = j.at("tone_mapper").get<std::string>();
    if (j.contains("exposure")) args.exposure = j.at("exposure").get<float>();
    if (j.contains("msaa")) args.msaa = j.at("msaa").get<unsigned>();
    if (j.contains("ssao")) args.ssao = j.at("ssao").get<bool>();
    if (j.contains("bloom")) args.bloom = j.at("bloom").get<bool>();
    if (j.contains("vignette")) args.vignette = j.at("vignette").get<bool>();
    if (j.contains("dof")) args.dof = j.at("dof").get<bool>();
    if (j.contains("motion")) args.motion = j.at("motion").get<std::string>();
    if (j.contains("frames")) {
        const auto& frames = j.at("frames");
        if (!frames.is_number_integer() || frames < 1 || frames > 360) throw std::invalid_argument("frames must be in [1, 360]");
        args.frames = frames.get<unsigned>();
    }
    if (j.contains("elevations")) {
        args.elevations = j.at("elevations").get<std::vector<double>>();
        if (args.elevations.empty()) throw std::invalid_argument("elevations cannot be empty");
    }
    if (j.contains("views")) args.views = j.at("views").get<std::vector<std::string>>();
    if (j.contains("view")) args.views.push_back(j.at("view").get<std::string>());
    if (j.contains("contact_sheet")) args.sheet = j.at("contact_sheet").get<bool>();
    if (j.contains("inspect_sheet")) args.inspect_sheet = j.at("inspect_sheet").get<bool>();
    if (j.contains("ortho_sheet")) args.ortho_sheet = j.at("ortho_sheet").get<bool>();
    if (j.contains("data_pack")) args.data_pack = j.at("data_pack").get<bool>();
    if (j.contains("clip")) args.clip = j.at("clip").get<std::string>();
    if (j.contains("clip_index")) args.clip_index = j.at("clip_index").get<std::size_t>();
    if (j.contains("scene")) args.scene = j.at("scene").get<std::size_t>();
    if (j.contains("variant")) {
        if (j.at("variant").is_number_unsigned()) args.variant_index = j.at("variant").get<std::size_t>();
        else args.variant = j.at("variant").get<std::string>();
    }
    if (j.contains("variant_index")) args.variant_index = j.at("variant_index").get<std::size_t>();
    if (j.contains("nodes")) {
        for (const auto& item : j.at("nodes")) {
            if (item.is_number_unsigned()) args.node_indices.push_back(item.get<std::size_t>());
            else args.nodes.push_back(item.get<std::string>());
        }
    }
    if (j.contains("time")) args.time = j.at("time").get<double>();
    if (j.contains("start_time")) args.start_time = j.at("start_time").get<double>();
    if (j.contains("end_time")) args.end_time = j.at("end_time").get<double>();
    if (j.contains("azimuth")) args.azimuth = j.at("azimuth").get<double>();
    if (j.contains("elevation")) args.elevation = j.at("elevation").get<double>();
    if (j.contains("zoom")) args.zoom = j.at("zoom").get<double>();
    if (j.contains("padding")) args.padding = j.at("padding").get<double>();
    if (j.contains("fov")) args.fov = j.at("fov").get<double>();
    if (j.contains("explode")) args.explode = j.at("explode").get<double>();
    if (j.contains("explode_mode")) args.explode_mode = j.at("explode_mode").get<std::string>();
    if (j.contains("object_rotation")) args.object_rotation = json_vec3(j.at("object_rotation"), "object_rotation");
    if (j.contains("camera") && j.at("camera").is_object()) {
        const auto& c = j.at("camera");
        if (c.contains("position")) args.camera_pos = json_vec3(c.at("position"), "camera.position");
        if (c.contains("target")) args.camera_target = json_vec3(c.at("target"), "camera.target");
        if (c.contains("up")) args.camera_up = json_vec3(c.at("up"), "camera.up");
        if (c.contains("projection")) args.projection = c.at("projection").get<std::string>();
        if (c.contains("fov")) args.fov = c.at("fov").get<double>();
        if (c.contains("orthographic_height")) args.ortho_height = c.at("orthographic_height").get<double>();
        if (c.contains("near")) args.near_plane = c.at("near").get<double>();
        if (c.contains("far")) args.far_plane = c.at("far").get<double>();
    }
    if (j.contains("transparent")) args.transparent = j.at("transparent").get<bool>();
    if (j.contains("force")) args.force = j.at("force").get<bool>();
    return args;
}

int run_batch(const std::string& device_name, std::uint32_t max_texture_size, bool fail_fast) {
    const auto data = f::cli::data_directory();
    std::optional<f::Renderer> renderer;
    AssetCache cache;
    std::string line;
    bool had_error = false;

    while (std::getline(std::cin, line)) {
        const auto first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) continue;

        json response;
        const auto t0 = std::chrono::steady_clock::now();
        try {
            const json req = json::parse(line);
            if (!req.is_object()) throw std::invalid_argument("batch line must be a JSON object");
            if (req.contains("id")) response["id"] = req.at("id");
            const std::string op = req.value("op", "render");
            if (op == "inspect") {
                const std::string path = req.contains("input")
                    ? req.at("input").get<std::string>()
                    : req.at("model").get<std::string>();
                const bool fast = req.value("fast", false);
                const auto info = fast
                    ? f::Asset::inspect_fast(f::detail::path_from_utf8(path))
                    : f::Asset::inspect(f::detail::path_from_utf8(path));
                response["ok"] = true;
                response["info"] = json::parse(f::detail::serialize_asset_info_json(info, -1));
            } else if (op == "convert") {
                const std::string in_str = req.contains("input")
                    ? req.at("input").get<std::string>()
                    : req.at("model").get<std::string>();
                const std::string out_str = req.at("output").get<std::string>();
                if (out_str.empty() || out_str == "-") {
                    throw std::invalid_argument("batch convert requires a file path for output (stdout '-' is not allowed)");
                }
                const bool force = req.value("force", false);
                std::optional<f::MaterialPreview> preview;
                if (req.contains("material")) {
                    auto& p = preview.emplace();
                    p.shape = f::material_shape(req.at("material").get<std::string>());
                    p.material_index = req.value("material_index", std::size_t{0});
                    p.tiles = req.value("tiles", 1.0f);
                    if (req.contains("height_map")) p.height_map = f::detail::path_from_utf8(req.at("height_map").get<std::string>());
                    p.displacement = req.value("displacement", p.height_map.empty() ? 0.0f : 0.1f);
                }
                const auto& asset = cache.load(f::detail::path_from_utf8(in_str), preview);
                const auto glb = asset.to_glb();
                const fs::path out_path = f::detail::path_from_utf8(out_str);
                if (!force && fs::exists(out_path)) {
                    throw std::runtime_error(out_str + " already exists; choose a different output or use force:true");
                }
                write_atomic(out_path, glb, force);
                response["ok"] = true;
                response["output"] = out_str;
                response["bytes"] = glb.size();
            } else if (op == "render") {
                const auto args = parse_batch_render_args(req, device_name, max_texture_size);
                const auto res = execute_render(args, data, renderer, &cache);
                auto outputs = json::array();
                for (const auto& p : res.outputs) outputs.push_back(f::detail::path_to_utf8(p));
                response["ok"] = true;
                response["outputs"] = std::move(outputs);
                response["shots"] = res.shots;
                response["adapter"] = res.adapter_name;
                response["device"] = res.device;
                if (!res.parts.is_null()) response["parts"] = res.parts;
            } else {
                throw std::invalid_argument("unknown batch op '" + op + "'; expected render, inspect, or convert");
            }
        } catch (const std::exception& err) {
            had_error = true;
            response["ok"] = false;
            response["error"] = err.what();
        }
        const auto elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        response["elapsed_ms"] = elapsed_ms;
        std::cout << response.dump() << '\n' << std::flush;
        if (fail_fast && had_error) return 1;
    }
    return had_error ? 1 : 0;
}

} // namespace

#ifdef FRAME3D_CLI_AS_LIB
#if defined(_WIN32)
extern "C" __declspec(dllexport) int frame3d_cli_main(int argc, char** argv)
#else
extern "C" __attribute__((visibility("default"))) int frame3d_cli_main(int argc, char** argv)
#endif
#else
int main(int argc, char** argv)
#endif
{
    CLI::App app{"Headless model inspection and rendering"};
    app.require_subcommand(1);
    app.set_version_flag("--version", FRAME3D_VERSION);

    std::string inspect_path;
    bool inspect_json = false, inspect_fast = false;
    auto* inspect_cmd = app.add_subcommand("inspect", "List an asset's scenes, materials, nodes, and animations");
    inspect_cmd->add_option("model", inspect_path, "3D model (GLB, glTF, STL, PLY, OBJ, FBX, 3MF, USDZ)")->required();
    inspect_cmd->add_flag("--json", inspect_json, "Print structured metadata");
    inspect_cmd->add_flag("--fast", inspect_fast, "Header-first inspection (skips buffer/texture decode for GLB/glTF/binary STL)");

    std::string convert_input, convert_output, convert_material, convert_height_map;
    std::optional<std::size_t> convert_material_index;
    std::optional<float> convert_tiles, convert_displacement;
    bool convert_force = false, convert_json = false;
    auto* convert_cmd = app.add_subcommand("convert", "Convert any supported 3D model or material preview to a self-contained GLB");
    convert_cmd->add_option("model", convert_input, "Input 3D model or texture directory")->required();
    convert_cmd->add_option("-o,--output", convert_output, "Output .glb path (or '-' for stdout)")->required();
    convert_cmd->add_option("--material", convert_material, "Optional material preview shape (sphere, table, drape, folds)");
    convert_cmd->add_option("--material-index", convert_material_index, "Zero-based material index (default 0)");
    convert_cmd->add_option("--tiles", convert_tiles, "Texture repeats for material preview");
    convert_cmd->add_option("--height-map", convert_height_map, "Grayscale height map for sphere or table");
    convert_cmd->add_option("--displacement", convert_displacement, "Relief strength [-1,1]");
    convert_cmd->add_flag("-f,--force", convert_force, "Replace existing output file");
    convert_cmd->add_flag("--json", convert_json, "Print output path and byte size as JSON");

    bool presets_json = false;
    auto* presets_cmd = app.add_subcommand("presets", "List available scene, lighting, motion, view, style, and environment presets");
    presets_cmd->add_flag("--json", presets_json, "Print structured JSON catalog (for scripts and AI agents)");

    std::string batch_device = "auto";
    std::uint32_t batch_max_tex = 0;
    bool batch_fail_fast = false;
    auto* batch_cmd = app.add_subcommand("batch", "Process streaming JSONL render/inspect jobs on stdin/stdout in one warm session");
    batch_cmd->footer("Example\n"
        "  printf '{\"id\":1,\"input\":\"a.glb\",\"output\":\"a.webp\",\"preset\":\"gallery\"}\\n' | frame3d batch");
    batch_cmd->add_option("--device", batch_device, "Vulkan adapter policy")->check(CLI::IsMember({"auto", "gpu", "cpu"}));
    batch_cmd->add_option("--max-texture-size", batch_max_tex,
        "Max decoded texture edge in pixels (0 = adapter default)")->check(CLI::Range(0u, 8192u));
    batch_cmd->add_flag("--fail-fast", batch_fail_fast, "Stop and exit immediately on the first failed job");

    f::cli::ServeOptions serve_opts;
    if (const char* v = std::getenv("FRAME3D_HOST"); v && *v) serve_opts.host = v;
    if (const char* v = std::getenv("FRAME3D_PORT"); v && *v) {
        try { serve_opts.port = static_cast<std::uint16_t>(std::stoul(v)); } catch (...) {}
    }
    if (const char* v = std::getenv("FRAME3D_DEVICE"); v && *v) serve_opts.device = v;
    if (const char* v = std::getenv("FRAME3D_CORS"); v && *v) serve_opts.cors_origin = v;
    if (const char* v = std::getenv("FRAME3D_MAX_TEXTURE_SIZE"); v && *v) {
        try { serve_opts.max_texture_size = static_cast<std::uint32_t>(std::stoul(v)); } catch (...) {}
    }
    std::size_t serve_max_upload_mb = 128;
    if (const char* v = std::getenv("FRAME3D_MAX_UPLOAD_MB"); v && *v) {
        try { serve_max_upload_mb = std::stoull(v); } catch (...) {}
    }
    std::size_t serve_cache_mb = 64;
    if (const char* v = std::getenv("FRAME3D_CACHE_MB"); v && *v) {
        try { serve_cache_mb = std::stoull(v); } catch (...) {}
    }
    std::size_t serve_max_render_mb = 256;
    if (const char* v = std::getenv("FRAME3D_MAX_RENDER_MB"); v && *v) {
        try { serve_max_render_mb = std::stoull(v); } catch (...) {}
    }
    auto* serve_cmd = app.add_subcommand("serve", "Run the built-in stateless HTTP/1.1 render, inspect, and convert server");
    serve_cmd->footer("Examples\n"
        "  frame3d serve --port 8080\n"
        "  curl -X POST 'http://localhost:8080/render?preset=product&size=512&format=webp' --data-binary @model.glb -o out.webp");
    serve_cmd->add_option("--host", serve_opts.host, "Bind IPv4 address (env: FRAME3D_HOST)")->capture_default_str();
    serve_cmd->add_option("-p,--port", serve_opts.port, "Listen TCP port (env: FRAME3D_PORT)")->capture_default_str();
    serve_cmd->add_option("--device", serve_opts.device, "Vulkan adapter policy (env: FRAME3D_DEVICE)")
        ->check(CLI::IsMember({"auto", "gpu", "cpu"}))->capture_default_str();
    serve_cmd->add_option("--max-texture-size", serve_opts.max_texture_size,
        "Max decoded texture edge in pixels (0 = adapter default, env: FRAME3D_MAX_TEXTURE_SIZE)")->check(CLI::Range(0u, 8192u));
    serve_cmd->add_option("--max-upload-mb", serve_max_upload_mb, "Maximum HTTP upload size in MB (env: FRAME3D_MAX_UPLOAD_MB)")
        ->check(CLI::Range(std::size_t{1}, std::size_t{2048}))->capture_default_str();
    serve_cmd->add_option("--cache-mb", serve_cache_mb, "In-memory asset LRU cache budget in MB (0 = disabled, env: FRAME3D_CACHE_MB)")
        ->check(CLI::Range(std::size_t{0}, std::size_t{2048}))->capture_default_str();
    serve_cmd->add_option("--max-render-mb", serve_max_render_mb, "Maximum concurrent RGBA pixel buffer budget in MB (env: FRAME3D_MAX_RENDER_MB)")
        ->check(CLI::Range(std::size_t{1}, std::size_t{4096}))->capture_default_str();
    serve_cmd->add_option("--cors", serve_opts.cors_origin, "Access-Control-Allow-Origin header value (empty to disable, env: FRAME3D_CORS)")
        ->capture_default_str();

    RenderArgs args;
    std::size_t clip_index_val = 0, scene_val = 0, variant_index_val = 0;
    unsigned frames_val = 0, msaa_val = 4;
    float floor_refl_val = -1.0f, shadow_op_val = 0.65f, shadow_soft_val = 0.06f, env_rot_val = 0.0f, env_int_val = 30000.0f, exposure_val = 0.0f;
    double azimuth_val = 35.0, elevation_val = 22.0, time_val = 0.0, start_time_val = 0.0, end_time_val = 0.0, explode_val = 0.0;
    double fov_val = 35.0, ortho_h_val = 2.0, near_val = 0.01, far_val = 100.0, padding_val = 1.12;
    bool ssao_val = false, bloom_val = false, vignette_val = false, dof_val = false;
    std::string cam_pos_str, cam_target_str, cam_up_str, obj_rot_str, bg_str, backdrop_colors_str;

    auto* render_cmd = app.add_subcommand("render", "Render a still, contact sheet, or sequence of frames");
    render_cmd->footer("Examples\n"
        "  frame3d render model.glb --preset gallery -o card.webp\n"
        "  frame3d render model.glb --inspect-sheet -o diagnostic.png\n"
        "  frame3d render model.glb --clip Walk --time 0.5 -o pose.png\n"
        "  frame3d render model.glb --variant Emerald --node Body -o part.png\n"
        "  frame3d render model.glb --contact-sheet -o views.png");
    render_cmd->add_option("model", args.input, "3D model (GLB, glTF, STL, PLY, OBJ, FBX, 3MF, USDZ)")->required();
    auto* output = render_cmd->add_option("-o,--output", args.output, "Output path (.png, .webp, .jpg, .gif, .mp4, .webm, or '-' for stdout)");
    auto* directory = render_cmd->add_option("--output-dir", args.directory, "Directory for individual frames");
    output->excludes(directory);
    render_cmd->add_option("--size", args.extent, "Pixels per view as EDGE or WIDTHxHEIGHT")->capture_default_str();
    render_cmd->add_option("--format", args.format, "Output format (overrides extension for --output or sets format for --output-dir)")
        ->check(CLI::IsMember({"png", "webp", "jpg", "jpeg", "gif", "rgba", "mp4", "webm"}));
    render_cmd->add_option("--depth-format", args.depth_format, "Metric depth file format for --data-pack (pfm, exr, or both)")
        ->check(CLI::IsMember({"pfm", "exr", "both"}))->capture_default_str();
    render_cmd->add_option("--webp-quality", args.webp_quality, "WebP quality in [0, 100]")->check(CLI::Range(0.0f, 100.0f));
    render_cmd->add_option("--jpeg-quality", args.jpeg_quality, "JPEG quality in [1, 100]")->check(CLI::Range(1.0f, 100.0f));
    render_cmd->add_option("--fps", args.fps, "Frame rate for animated WebP, GIF, MP4, or WebM output")->check(CLI::Range(1.0f, 120.0f))->capture_default_str();
    render_cmd->add_option("--material", args.material, "Preview a glTF/GLB material or map directory on sphere, table, drape or folds");
    render_cmd->add_option("--material-index", args.material_index, "Zero-based material to preview (default 0)");
    render_cmd->add_option("--tiles", args.tiles, "Texture repeats, up to 128 (default 1, twice around a sphere)");
    render_cmd->add_option("--height-map", args.height_map, "Grayscale displacement map for sphere or table");
    render_cmd->add_option("--displacement", args.displacement, "Relief strength [-1,1]. Estimate from normals if no height map is supplied");
    auto* preset_opt = render_cmd->add_option("--preset", args.preset,
        "Scene preset (catalog, museum, rim, gallery, gallery-dark, limelight, drawing, elevation, maquette, surface, product, pastel, dramatic, editorial, sculpt, cad, backlit, exploded, outdoor, blueprint, studio-sweep, neon, split)");
    auto* lighting_opt = render_cmd->add_option("--lighting", args.lighting,
        "Lighting preset (neutral, museum, rim, swatch, raking, paper, limelight, studio, gallery-dark, showroom, pastel, dramatic, warm, cad, backlit, outdoor, blueprint, studio-sweep, neon, split)")->capture_default_str();
    render_cmd->add_option("--environment", args.environment,
        "Environment (.ktx, .hdr, .exr, UltraHDR .jpg, neutral/swatch/studio/softbox/low-key/color-gels/photo-studio/overcast/warm-loft, or procedural:<name>)");
    auto* env_rot_opt = render_cmd->add_option("--env-rotation", env_rot_val, "Environment rotation in degrees");
    auto* env_int_opt = render_cmd->add_option("--env-intensity", env_int_val, "Environment light intensity in lux");
    auto* bg_opt = render_cmd->add_option("--background", bg_str, "Background color (#RRGGBB[#AA] or linear R,G,B[,A])");
    render_cmd->add_option("--style", args.style,
        "Surface style (pbr, clay, wireframe, clay-wire, normals, toon, uv-checker, parts, part-id, xray, zebra, matcap, depth, depth-color, silhouette, linework, blueprint)");
    render_cmd->add_option("--floor", args.floor,
        "Stage floor (none, shadow-catcher, matte, satin, glossy)");
    auto* floor_refl_opt = render_cmd->add_option("--floor-reflection", floor_refl_val,
        "Planar floor reflection strength in [0, 1]")->check(CLI::Range(0.0f, 1.0f));
    auto* shadow_op_opt = render_cmd->add_option("--shadow-opacity", shadow_op_val,
        "Floor shadow-catcher opacity in [0, 1]")->check(CLI::Range(0.0f, 1.0f));
    auto* shadow_soft_opt = render_cmd->add_option("--shadow-softness", shadow_soft_val,
        "Directional shadow softness in [0, 1] (0 = crisp PCF, default 0.06 PCSS)")->check(CLI::Range(0.0f, 1.0f));
    render_cmd->add_option("--floor-texture", args.floor_texture,
        "Optional PNG/JPEG/WebP albedo texture tiled onto the floor");
    render_cmd->add_option("--backdrop", args.backdrop,
        "Backdrop (solid, radial, vertical, smoke, slit, environment)");
    auto* backdrop_colors_opt = render_cmd->add_option("--backdrop-colors", backdrop_colors_str,
        "Two gradient backdrop hex colors as TOP_OR_CENTER,BOTTOM_OR_EDGE (e.g. #5f5f5f,#141414)");
    render_cmd->add_option("--projection", args.projection,
        "Camera projection (ortho, perspective)");
    render_cmd->add_option("--tone-mapper", args.tone_mapper,
        "Tone mapper (aces, agx, pbr-neutral, linear)");
    auto* exposure_opt = render_cmd->add_option("--exposure", exposure_val,
        "Exposure offset in EV [-8, 8]")->check(CLI::Range(-8.0f, 8.0f));
    render_cmd->add_option("--max-texture-size", args.max_texture_size,
        "Max decoded texture edge in pixels (0 = adapter default)")->check(CLI::Range(0u, 8192u));
    auto* msaa_opt = render_cmd->add_option("--msaa", msaa_val,
        "MSAA sample count (1, 2, or 4)")->check(CLI::IsMember({1u, 2u, 4u}));
    auto* ssao_opt = render_cmd->add_flag("--ssao,!--no-ssao", ssao_val, "Enable or disable screen-space ambient occlusion for perspective cameras");
    auto* bloom_opt = render_cmd->add_flag("--bloom,!--no-bloom", bloom_val, "Enable or disable bloom");
    auto* vignette_opt = render_cmd->add_flag("--vignette,!--no-vignette", vignette_val, "Enable or disable vignette");
    auto* dof_opt = render_cmd->add_flag("--dof,!--no-dof", dof_val, "Enable or disable subtle camera depth of field");
    render_cmd->add_option("--device", args.device, "Vulkan adapter policy")->check(CLI::IsMember({"auto", "gpu", "cpu"}));
    auto* motion = render_cmd->add_option("--motion", args.motion, "Motion preset (turntable, spin, orbit-grid, showcase, explode, reveal, crane, push-in, pendulum)");
    render_cmd->add_option("--elevations", args.elevations, "Orbit-grid ring angles in degrees, e.g. 0,15,30,45")->delimiter(',')->expected(1, 64);
    auto* frames = render_cmd->add_option("--frames", frames_val, "Frames per ring for orbit-grid, otherwise total frames")->check(CLI::Range(1u, 360u));
    auto* views = render_cmd->add_option("--view", args.views, "Named view, repeat for multiple views")
        ->expected(1)->take_all();
    views->excludes(motion)->excludes(frames);
    auto* sheet = render_cmd->add_flag("--contact-sheet", args.sheet, "Combine labeled views in a single image");
    sheet->excludes(directory)->excludes(motion)->excludes(frames);
    auto* inspect_sheet = render_cmd->add_flag("--inspect-sheet", args.inspect_sheet,
        "Combine PBR, clay, clay-wire, and normals in a 2x2 diagnostic sheet");
    inspect_sheet->excludes(directory)->excludes(motion)->excludes(frames)->excludes(sheet)->excludes(views);
    auto* ortho_sheet = render_cmd->add_flag("--ortho-sheet", args.ortho_sheet,
        "Combine 6 orthographic views (front, right, back, left, top, bottom)");
    ortho_sheet->excludes(directory)->excludes(motion)->excludes(frames)->excludes(sheet)->excludes(inspect_sheet)->excludes(views);
    auto* data_pack = render_cmd->add_flag("--data-pack", args.data_pack,
        "Export aligned RGB, depth (PNG and scene-unit PFM), normals, part-id masks, and camera.json into --output-dir");
    data_pack->excludes(output)->excludes(sheet)->excludes(inspect_sheet)->excludes(ortho_sheet);
    auto* clip = render_cmd->add_option("--clip", args.clip, "Authored animation clip name");
    auto* clip_index = render_cmd->add_option("--clip-index", clip_index_val, "Zero-based animation clip index");
    clip->excludes(clip_index);
    auto* scene = render_cmd->add_option("--scene", scene_val, "Zero-based scene index");
    auto* variant = render_cmd->add_option("--variant", args.variant, "Material variant name or zero-based index");
    auto* variant_index = render_cmd->add_option("--variant-index", variant_index_val, "Zero-based material variant index");
    variant->excludes(variant_index);
    render_cmd->add_option("--node", args.nodes, "Isolate node subtree by name or index (repeatable)")->expected(1)->take_all();
    render_cmd->add_option("--node-index", args.node_indices, "Isolate node subtree by zero-based index (repeatable)")->expected(1)->take_all();
    auto* time = render_cmd->add_option("--time", time_val, "Sample a clip at this time in seconds");
    auto* start_time_opt = render_cmd->add_option("--start-time", start_time_val, "Start time in seconds for clip frame sequences");
    auto* end_time_opt = render_cmd->add_option("--end-time", end_time_val, "End time in seconds for clip frame sequences");
    time->excludes(start_time_opt)->excludes(end_time_opt);
    auto* azimuth = render_cmd->add_option("--azimuth", azimuth_val, "Camera azimuth in degrees");
    auto* elevation = render_cmd->add_option("--elevation", elevation_val, "Camera elevation in degrees");
    views->excludes(azimuth)->excludes(elevation);
    sheet->excludes(azimuth)->excludes(elevation);
    ortho_sheet->excludes(azimuth)->excludes(elevation);
    render_cmd->add_option("--zoom", args.zoom, "Orbit camera zoom multiplier");
    auto* padding_opt = render_cmd->add_option("--padding", padding_val, "Orbit framing margin multiplier (default 1.12)")
        ->check(CLI::PositiveNumber);
    auto* fov_opt = render_cmd->add_option("--fov", fov_val, "Perspective vertical FOV in degrees");
    auto* cam_pos_opt = render_cmd->add_option("--camera-pos,--camera-position", cam_pos_str, "Explicit camera position as X,Y,Z");
    auto* cam_target_opt = render_cmd->add_option("--camera-target", cam_target_str, "Explicit camera look-at target as X,Y,Z");
    auto* cam_up_opt = render_cmd->add_option("--camera-up", cam_up_str, "Explicit camera up vector as X,Y,Z");
    auto* ortho_h_opt = render_cmd->add_option("--ortho-height", ortho_h_val, "Explicit orthographic camera height");
    auto* near_opt = render_cmd->add_option("--near", near_val, "Explicit camera near clip plane");
    auto* far_opt = render_cmd->add_option("--far", far_val, "Explicit camera far clip plane");
    cam_pos_opt->excludes(views)->excludes(sheet)->excludes(ortho_sheet)->excludes(azimuth)->excludes(elevation);
    auto* obj_rot_opt = render_cmd->add_option("--object-rotation", obj_rot_str, "Object Euler rotation in degrees as X,Y,Z");
    auto* explode_opt = render_cmd->add_option("--explode", explode_val, "Explode multi-part assemblies by this factor");
    render_cmd->add_option("--explode-mode", args.explode_mode,
        "Explosion geometry mode (radial, axial, vertical, horizontal)");
    render_cmd->add_flag("--transparent", args.transparent, "Use a transparent background");
    render_cmd->add_flag("-f,--force", args.force, "Replace existing output files");
    render_cmd->add_flag("-q,--quiet", args.quiet, "Suppress stdout output path listing");
    render_cmd->add_flag("--json", args.machine, "Print paths and selected adapter as JSON");
    CLI11_PARSE(app, argc, argv);

    try {
        if (*inspect_cmd) {
            inspect(f::detail::path_from_utf8(inspect_path), inspect_json, inspect_fast);
            return 0;
        }
        if (*convert_cmd) {
            const bool to_stdout = convert_output == "-";
            if (to_stdout && convert_json) throw std::invalid_argument("--json cannot be combined with --output -");
            std::optional<f::MaterialPreview> preview;
            if (!convert_material.empty()) {
                auto& p = preview.emplace();
                p.shape = f::material_shape(convert_material);
                p.material_index = convert_material_index.value_or(0);
                p.tiles = convert_tiles.value_or(1.0f);
                p.height_map = f::detail::path_from_utf8(convert_height_map);
                p.displacement = convert_displacement.value_or(p.height_map.empty() ? 0.0f : 0.1f);
            } else if (convert_material_index || convert_tiles || convert_displacement || !convert_height_map.empty()) {
                throw std::invalid_argument("material options require --material");
            }
            const fs::path in_path = f::detail::path_from_utf8(convert_input);
            const auto asset = preview ? f::Asset::load_material(in_path, *preview) : f::Asset::load(in_path);
            const auto glb = asset.to_glb();
            if (to_stdout) {
                write_stdout_binary(glb);
            } else {
                const fs::path out_path = f::detail::path_from_utf8(convert_output);
                if (!convert_force && fs::exists(out_path)) {
                    throw std::runtime_error(convert_output + " already exists; choose a different output or use --force");
                }
                write_atomic(out_path, glb, convert_force);
                if (convert_json) {
                    std::cout << json{{"output", convert_output}, {"bytes", glb.size()}, {"format", asset.info().format}}.dump() << '\n';
                } else {
                    std::cout << convert_output << '\n';
                }
            }
            return 0;
        }
        if (*presets_cmd) {
            const auto data = f::cli::data_directory();
            auto scan_stems = [&](const fs::path& dir, std::string_view ext) {
                std::vector<std::string> names;
                std::error_code ec;
                if (fs::is_directory(dir, ec)) {
                    for (const auto& entry : fs::directory_iterator(dir, ec)) {
                        if (entry.is_regular_file(ec) && entry.path().extension() == ext) {
                            names.push_back(entry.path().stem().string());
                        }
                    }
                }
                std::sort(names.begin(), names.end());
                return names;
            };
            const auto scenes = scan_stems(data / "presets" / "scenes", ".json");
            const auto lighting = scan_stems(data / "presets" / "lighting", ".json");
            const auto motion = scan_stems(data / "presets" / "motion", ".json");
            const std::vector<std::string> views = {
                "hero", "front", "right", "back", "left", "top", "bottom",
                "three-quarter", "isometric", "portrait", "rear-quarter", "high-angle", "low-angle"};
            std::vector<std::string> envs{"neutral", "swatch", "softbox", "low-key", "color-gels"};
            {
                std::error_code ec;
                const auto env_dir = data / "environments";
                if (fs::is_directory(env_dir, ec)) {
                    for (const auto& entry : fs::directory_iterator(env_dir, ec)) {
                        if (!entry.is_regular_file(ec)) continue;
                        const auto ext = entry.path().extension().string();
                        if (ext == ".ktx" || ext == ".hdr" || ext == ".exr" || ext == ".jpg") {
                            envs.push_back(entry.path().stem().string());
                        }
                    }
                }
                std::sort(envs.begin(), envs.end());
                envs.erase(std::unique(envs.begin(), envs.end()), envs.end());
            }
            const std::vector<std::string> styles = {
                "pbr", "clay", "wireframe", "clay-wire", "normals", "toon", "uv-checker",
                "parts", "part-id", "xray", "zebra", "matcap", "depth", "depth-color", "silhouette", "linework", "blueprint"};
            const std::vector<std::string> formats = {
                ".glb", ".gltf", ".obj", ".fbx", ".stl", ".ply", ".3mf"
#ifdef FRAME3D_HAS_USDZ
                , ".usdz", ".usd", ".usda", ".usdc"
#endif
            };
            if (presets_json) {
                json payload = {
                    {"version", FRAME3D_VERSION},
                    {"input_formats", formats},
                    {"output_formats", {"webp", "png", "jpg", "gif"}},
                    {"animated_formats", {"webp", "gif", "mp4", "webm"}},
                    {"defaults", {{"lighting", "neutral"}, {"style", "pbr"}, {"floor", "none"},
                                  {"transparent", true}, {"tone_mapper", "pbr-neutral"},
                                  {"projection", "orthographic"}, {"azimuth", 35}, {"elevation", 22}}},
                    {"material_shapes", {"sphere", "table", "drape", "folds"}},
                    {"scenes", scenes},
                    {"lighting", lighting},
                    {"motion", motion},
                    {"views", views},
                    {"styles", styles},
                    {"environments", envs},
                };
                std::cout << payload.dump(2) << '\n';
            } else {
                auto print_list = [](const char* label, const std::vector<std::string>& items) {
                    std::cout << label << ": ";
                    for (std::size_t i = 0; i < items.size(); ++i) {
                        if (i) std::cout << ", ";
                        std::cout << items[i];
                    }
                    std::cout << '\n';
                };
                print_list("material shapes", {"sphere", "table", "drape", "folds"});
                print_list("scenes", scenes);
                print_list("lighting", lighting);
                print_list("motion", motion);
                print_list("views", views);
                print_list("styles", styles);
                print_list("environments", envs);
                print_list("formats", formats);
            }
            return 0;
        }
        if (*batch_cmd) {
            return run_batch(batch_device, batch_max_tex, batch_fail_fast);
        }
        if (*serve_cmd) {
            serve_opts.max_upload_bytes = serve_max_upload_mb * 1024u * 1024u;
            serve_opts.cache_bytes = serve_cache_mb * 1024u * 1024u;
            serve_opts.max_render_bytes = serve_max_render_mb * 1024u * 1024u;
            return f::cli::run_http_server(serve_opts);
        }

        args.has_preset = preset_opt->count() > 0;
        args.has_lighting = lighting_opt->count() > 0;
        if (clip_index->count()) args.clip_index = clip_index_val;
        if (scene->count()) args.scene = scene_val;
        if (variant_index->count()) args.variant_index = variant_index_val;
        if (frames->count()) args.frames = frames_val;
        if (msaa_opt->count()) args.msaa = msaa_val;
        if (floor_refl_opt->count()) args.floor_reflection = floor_refl_val;
        if (shadow_op_opt->count()) args.shadow_opacity = shadow_op_val;
        if (shadow_soft_opt->count()) args.shadow_softness = shadow_soft_val;
        if (env_rot_opt->count()) args.env_rotation = env_rot_val;
        if (env_int_opt->count()) args.env_intensity = env_int_val;
        if (bg_opt->count()) args.background = parse_color(bg_str);
        if (backdrop_colors_opt->count()) args.backdrop_colors = parse_backdrop_colors(backdrop_colors_str);
        if (exposure_opt->count()) args.exposure = exposure_val;
        if (ssao_opt->count()) args.ssao = ssao_val;
        if (bloom_opt->count()) args.bloom = bloom_val;
        if (vignette_opt->count()) args.vignette = vignette_val;
        if (dof_opt->count()) args.dof = dof_val;
        if (time->count()) args.time = time_val;
        if (start_time_opt->count()) args.start_time = start_time_val;
        if (end_time_opt->count()) args.end_time = end_time_val;
        if (azimuth->count()) args.azimuth = azimuth_val;
        if (elevation->count()) args.elevation = elevation_val;
        if (explode_opt->count()) args.explode = explode_val;
        if (fov_opt->count()) args.fov = fov_val;
        if (padding_opt->count()) args.padding = padding_val;
        if (cam_pos_opt->count()) args.camera_pos = parse_vec3(cam_pos_str, "--camera-pos");
        if (cam_target_opt->count()) args.camera_target = parse_vec3(cam_target_str, "--camera-target");
        if (cam_up_opt->count()) args.camera_up = parse_vec3(cam_up_str, "--camera-up");
        if (ortho_h_opt->count()) args.ortho_height = ortho_h_val;
        if (near_opt->count()) args.near_plane = near_val;
        if (far_opt->count()) args.far_plane = far_val;
        if (obj_rot_opt->count()) args.object_rotation = parse_vec3(obj_rot_str, "--object-rotation");

        const auto data = f::cli::data_directory();
        std::optional<f::Renderer> renderer;
        const auto res = execute_render(args, data, renderer, nullptr);
        const bool to_stdout = args.output == "-";
        if (!to_stdout && !args.quiet) {
            auto outputs = json::array();
            for (const auto& path : res.outputs) outputs.push_back(f::detail::path_to_utf8(path));
            if (args.machine) {
                json payload = {
                    {"outputs", std::move(outputs)},
                    {"shots", res.shots},
                    {"adapter", res.adapter_name},
                    {"device", res.device},
                };
                if (!res.parts.is_null()) payload["parts"] = res.parts;
                std::cout << payload.dump() << '\n';
            } else {
                for (const auto& path : res.outputs) std::cout << f::detail::path_to_utf8(path) << '\n';
            }
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "frame3d: " << error.what() << '\n';
        return 1;
    }
}
