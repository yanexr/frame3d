#include "serve.hpp"

#include "contact_sheet.hpp"
#include "detail.hpp"
#include "presets.hpp"

#include <libdeflate.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketFd = SOCKET;
constexpr SocketFd kInvalidSocket = INVALID_SOCKET;
constexpr int kShutBoth = SD_BOTH;
inline void close_socket(SocketFd s) { closesocket(s); }
inline std::uint64_t current_pid() { return static_cast<std::uint64_t>(GetCurrentProcessId()); }
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
using SocketFd = int;
constexpr SocketFd kInvalidSocket = -1;
constexpr int kShutBoth = SHUT_RDWR;
inline void close_socket(SocketFd s) { ::close(s); }
inline std::uint64_t current_pid() { return static_cast<std::uint64_t>(::getpid()); }
#endif

namespace frame3d::cli {
namespace {

namespace f = frame3d;
namespace fs = std::filesystem;
using nlohmann::json;

std::atomic<bool> g_stop{false};
std::atomic<std::uint64_t> g_tmp_seq{0};

void handle_signal(int) { g_stop.store(true, std::memory_order_relaxed); }

std::string to_lower(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        sv.remove_suffix(1);
    return std::string(sv);
}

std::string url_decode(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '+') {
            out.push_back(' ');
        } else if (sv[i] == '%' && i + 2 < sv.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(sv[i + 1]);
            const int lo = hex(sv[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(sv[i]);
        } else {
            out.push_back(sv[i]);
        }
    }
    return out;
}

std::unordered_map<std::string, std::string> parse_query(std::string_view qs) {
    std::unordered_map<std::string, std::string> out;
    std::size_t pos = 0;
    while (pos < qs.size()) {
        const std::size_t amp = qs.find('&', pos);
        const std::string_view pair = (amp == std::string_view::npos) ? qs.substr(pos) : qs.substr(pos, amp - pos);
        if (!pair.empty()) {
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) {
                out[url_decode(pair)] = "";
            } else {
                out[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
            }
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    return out;
}

std::uint64_t parse_strict_u64(std::string_view s, const char* name) {
    if (s.empty()) throw std::invalid_argument(std::string("invalid ") + name);
    std::uint64_t v = 0;
    const auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (err != std::errc{} || end != s.data() + s.size()) {
        throw std::invalid_argument(std::string("invalid ") + name + ": " + std::string(s));
    }
    return v;
}

double parse_strict_double(std::string_view s, const char* name) {
    if (s.empty() || std::isspace(static_cast<unsigned char>(s.front())) ||
        std::isspace(static_cast<unsigned char>(s.back()))) {
        throw std::invalid_argument(std::string("invalid ") + name + ": " + std::string(s));
    }
    std::string tmp(s);
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(tmp.c_str(), &end);
    if (errno == ERANGE || end != tmp.c_str() + tmp.size() || !std::isfinite(v)) {
        throw std::invalid_argument(std::string("invalid ") + name + ": " + std::string(s));
    }
    return v;
}

float parse_strict_float(std::string_view s, const char* name) {
    const double v = parse_strict_double(s, name);
    const float f = static_cast<float>(v);
    if (!std::isfinite(f)) throw std::invalid_argument(std::string("invalid ") + name + ": " + std::string(s));
    return f;
}

bool parse_bool(std::string_view s) {
    const std::string lo = to_lower(s);
    if (lo == "1" || lo == "true" || lo == "yes" || lo == "on") return true;
    if (lo == "0" || lo == "false" || lo == "no" || lo == "off") return false;
    throw std::invalid_argument("invalid boolean value: " + std::string(s));
}

f::Device parse_device_str(std::string_view s) {
    if (s == "gpu") return f::Device::hardware;
    if (s == "cpu") return f::Device::software;
    return f::Device::automatic;
}

f::Size parse_size_str(std::string_view s) {
    const auto sep = s.find_first_of("xX");
    auto parse_edge = [](std::string_view part) -> std::uint32_t {
        const auto v = parse_strict_u64(part, "size");
        if (v < 1 || v > 8192) throw std::invalid_argument("size must be in [1, 8192]");
        return static_cast<std::uint32_t>(v);
    };
    if (sep == std::string_view::npos) {
        const auto d = parse_edge(s);
        return {d, d};
    }
    return {parse_edge(s.substr(0, sep)), parse_edge(s.substr(sep + 1))};
}

f::Vec3 parse_vec3_str(std::string_view s) {
    std::string copy(s);
    std::replace(copy.begin(), copy.end(), ',', ' ');
    std::istringstream ss(copy);
    f::Vec3 v{};
    std::string extra;
    if (!(ss >> v[0] >> v[1] >> v[2]) || (ss >> extra) ||
        !std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) {
        throw std::invalid_argument("expected x,y,z vector");
    }
    return v;
}

f::Color parse_hex_color(std::string_view s) {
    if (!s.empty() && s.front() == '#') s.remove_prefix(1);
    if (s.size() != 6 && s.size() != 8) throw std::invalid_argument("expected #RRGGBB or #RRGGBBAA color");
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) throw std::invalid_argument("expected #RRGGBB or #RRGGBBAA color");
    }
    auto byte = [&](std::size_t off) -> float {
        return static_cast<float>(std::stoul(std::string(s.substr(off, 2)), nullptr, 16)) / 255.0f;
    };
    return {byte(0), byte(2), byte(4), s.size() == 8 ? byte(6) : 1.0f};
}

std::uint16_t rd_le16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (std::uint16_t(p[1]) << 8));
}
std::uint32_t rd_le32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

bool zip_contains_3mf_model(const std::vector<std::uint8_t>& b) {
    if (b.size() < 22) return false;
    const std::size_t min_off = b.size() > 65557 ? b.size() - 65557 : 0;
    std::size_t eocd = std::string::npos;
    for (std::size_t i = b.size() - 22;; --i) {
        if (rd_le32(b.data() + i) == 0x06054b50u) { eocd = i; break; }
        if (i == min_off) break;
    }
    if (eocd == std::string::npos) return false;
    const std::uint16_t entries = rd_le16(b.data() + eocd + 10);
    const std::uint32_t cd_size = rd_le32(b.data() + eocd + 12);
    const std::uint32_t cd_off = rd_le32(b.data() + eocd + 16);
    if (entries == 0 || entries > 2048 || static_cast<std::uint64_t>(cd_off) + cd_size > b.size()) return false;
    std::size_t pos = cd_off;
    for (std::uint16_t e = 0; e < entries; ++e) {
        if (pos + 46 > b.size() || rd_le32(b.data() + pos) != 0x02014b50u) return false;
        const std::uint16_t name_len = rd_le16(b.data() + pos + 28);
        const std::uint16_t extra_len = rd_le16(b.data() + pos + 30);
        const std::uint16_t comment_len = rd_le16(b.data() + pos + 32);
        if (pos + 46 + name_len + extra_len + comment_len > b.size()) return false;
        const std::string name = to_lower(std::string_view(reinterpret_cast<const char*>(b.data() + pos + 46), name_len));
        if (name.ends_with(".model")) return true;
        pos += 46 + name_len + extra_len + comment_len;
    }
    return false;
}

std::string detect_ext_from_bytes(const std::vector<std::uint8_t>& b, std::string_view hint) {
    if (!hint.empty()) {
        std::string lo = to_lower(fs::path(hint).extension().string());
        if (!lo.empty()) return lo;
    }
    if (b.size() >= 4 && b[0] == 'g' && b[1] == 'l' && b[2] == 'T' && b[3] == 'F') return ".glb";
    if (b.size() >= 8 && std::memcmp(b.data(), "PXR-USDC", 8) == 0) return ".usdc";
    if (b.size() >= 5 && std::memcmp(b.data(), "#usda", 5) == 0) return ".usda";
    if (b.size() >= 18 && std::memcmp(b.data(), "Kaydara FBX Binary", 18) == 0) return ".fbx";
    if (b.size() >= 10) {
        const std::string_view head(reinterpret_cast<const char*>(b.data()), std::min<std::size_t>(b.size(), 256));
        if (head.find("; FBX ") != std::string_view::npos) return ".fbx";
    }
    if (b.size() >= 4 && std::memcmp(b.data(), "ply", 3) == 0 && (b[3] == '\n' || b[3] == '\r')) return ".ply";
    if (b.size() >= 4 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4) {
        if (b.size() >= 34) {
            const std::uint16_t nlen = rd_le16(b.data() + 26);
            if (nlen > 0 && 30u + nlen <= b.size()) {
                const std::string first_ext = to_lower(
                    fs::path(std::string(reinterpret_cast<const char*>(b.data() + 30), nlen)).extension().string());
                if (first_ext == ".usdc" || first_ext == ".usda" || first_ext == ".usd") return ".usdz";
            }
        }
        if (zip_contains_3mf_model(b)) return ".3mf";
        return ".zip";
    }
    for (std::size_t i = 0; i < std::min<std::size_t>(b.size(), 64); ++i) {
        const unsigned char c = b[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        if (c == '{') return ".gltf";
        break;
    }
    if (b.size() >= 84) {
        const std::uint32_t tri_count = rd_le32(b.data() + 80);
        if (tri_count > 0 && tri_count <= 20'000'000u &&
            b.size() == 84ull + static_cast<std::uint64_t>(tri_count) * 50ull) {
            return ".stl";
        }
    }
    if (b.size() >= 15 && std::memcmp(b.data(), "solid", 5) == 0 &&
        (b[5] == ' ' || b[5] == '\t' || b[5] == '\r' || b[5] == '\n')) {
        const std::string_view head(reinterpret_cast<const char*>(b.data()), std::min<std::size_t>(b.size(), 512));
        if (head.find("facet") != std::string_view::npos) return ".stl";
    }
    return ".glb";
}

// Extract a ZIP archive (Store or Deflate) safely into dst_dir with zip-slip and size bounds.
struct TempDirGuard {
    fs::path path;
    TempDirGuard() = default;
    explicit TempDirGuard(fs::path p) : path(std::move(p)) {}
    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;
    TempDirGuard(TempDirGuard&& other) noexcept : path(std::move(other.path)) {
        other.path.clear();
    }
    TempDirGuard& operator=(TempDirGuard&& other) noexcept {
        if (this != &other) {
            cleanup();
            path = std::move(other.path);
            other.path.clear();
        }
        return *this;
    }
    ~TempDirGuard() { cleanup(); }

private:
    void cleanup() noexcept {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(path, ec);
            path.clear();
        }
    }
};

TempDirGuard create_unique_temp_dir(std::string_view prefix) {
    const fs::path base = fs::temp_directory_path();
    const std::uint64_t pid = current_pid();
    std::random_device rd;
    for (int attempt = 0; attempt < 64; ++attempt) {
        const std::uint64_t r1 = (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
        const std::uint64_t seq = g_tmp_seq.fetch_add(1, std::memory_order_relaxed);
        std::ostringstream name;
        name << prefix << pid << '-' << std::hex << r1 << '-' << std::dec << seq;
        const fs::path candidate = base / name.str();
#if !defined(_WIN32)
        if (::mkdir(candidate.c_str(), 0700) == 0) {
            return TempDirGuard(candidate);
        }
        if (errno != EEXIST) {
            throw std::runtime_error("could not create temporary directory: " + std::string(std::strerror(errno)));
        }
#else
        std::error_code ec;
        if (fs::create_directory(candidate, ec) && !ec) {
            return TempDirGuard(candidate);
        }
#endif
    }
    throw std::runtime_error("could not create unique temporary directory");
}

fs::path extract_zip_bundle(const std::vector<std::uint8_t>& zip_bytes, const fs::path& dst_dir, std::size_t max_out_bytes) {
    if (zip_bytes.size() < 22) throw std::runtime_error("invalid ZIP archive");
    // Locate End of Central Directory (EOCD)
    const std::size_t min_off = zip_bytes.size() > 65557 ? zip_bytes.size() - 65557 : 0;
    std::size_t eocd = std::string::npos;
    for (std::size_t i = zip_bytes.size() - 22;; --i) {
        if (rd_le32(zip_bytes.data() + i) == 0x06054b50u) { eocd = i; break; }
        if (i == min_off) break;
    }
    if (eocd == std::string::npos) throw std::runtime_error("invalid ZIP archive (missing EOCD)");

    const std::uint16_t entries = rd_le16(zip_bytes.data() + eocd + 10);
    const std::uint32_t cd_size = rd_le32(zip_bytes.data() + eocd + 12);
    const std::uint32_t cd_off = rd_le32(zip_bytes.data() + eocd + 16);
    if (entries == 0 || entries > 2048 || std::size_t(cd_off) + cd_size > zip_bytes.size()) {
        throw std::runtime_error("invalid ZIP central directory");
    }

    std::unique_ptr<libdeflate_decompressor, decltype(&libdeflate_free_decompressor)> dec(
        libdeflate_alloc_decompressor(), libdeflate_free_decompressor);

    std::size_t total_written = 0;
    std::vector<fs::path> extracted;
    std::size_t pos = cd_off;
    for (std::uint16_t e = 0; e < entries; ++e) {
        if (pos + 46 > zip_bytes.size() || rd_le32(zip_bytes.data() + pos) != 0x02014b50u) {
            throw std::runtime_error("corrupt ZIP central directory entry");
        }
        const std::uint16_t method = rd_le16(zip_bytes.data() + pos + 10);
        const std::uint32_t comp_sz = rd_le32(zip_bytes.data() + pos + 20);
        const std::uint32_t uncomp_sz = rd_le32(zip_bytes.data() + pos + 24);
        const std::uint16_t name_len = rd_le16(zip_bytes.data() + pos + 28);
        const std::uint16_t extra_len = rd_le16(zip_bytes.data() + pos + 30);
        const std::uint16_t comment_len = rd_le16(zip_bytes.data() + pos + 32);
        const std::uint32_t lfh_off = rd_le32(zip_bytes.data() + pos + 42);
        if (pos + 46 + name_len + extra_len + comment_len > zip_bytes.size()) {
            throw std::runtime_error("truncated ZIP entry");
        }
        std::string name(reinterpret_cast<const char*>(zip_bytes.data() + pos + 46), name_len);
        pos += 46 + name_len + extra_len + comment_len;

        if (name.empty() || name.back() == '/' || name.starts_with("__MACOSX/")) continue;
        std::replace(name.begin(), name.end(), '\\', '/');
        fs::path rel = f::detail::path_from_utf8(name);
        if (rel.is_absolute() || rel.has_root_path()) throw std::runtime_error("ZIP entry escapes target directory");
        for (const auto& part : rel) {
            if (part == "..") throw std::runtime_error("ZIP entry escapes target directory");
        }
        if (uncomp_sz > max_out_bytes || total_written + uncomp_sz > max_out_bytes) {
            throw std::runtime_error("ZIP archive exceeds maximum uncompressed size");
        }
        if (std::size_t(lfh_off) + 30 > zip_bytes.size() || rd_le32(zip_bytes.data() + lfh_off) != 0x04034b50u) {
            throw std::runtime_error("corrupt ZIP local header");
        }
        const std::uint16_t l_name = rd_le16(zip_bytes.data() + lfh_off + 26);
        const std::uint16_t l_extra = rd_le16(zip_bytes.data() + lfh_off + 28);
        const std::size_t data_off = std::size_t(lfh_off) + 30 + l_name + l_extra;
        if (data_off + comp_sz > zip_bytes.size()) throw std::runtime_error("truncated ZIP payload");

        std::vector<std::uint8_t> out(uncomp_sz);
        if (method == 0) {
            if (comp_sz != uncomp_sz) throw std::runtime_error("mismatched stored ZIP entry size");
            if (uncomp_sz) std::memcpy(out.data(), zip_bytes.data() + data_off, uncomp_sz);
        } else if (method == 8) {
            std::size_t actual = 0;
            if (!dec || libdeflate_deflate_decompress(dec.get(), zip_bytes.data() + data_off, comp_sz,
                                                      out.data(), out.size(), &actual) != LIBDEFLATE_SUCCESS ||
                actual != uncomp_sz) {
                throw std::runtime_error("failed to decompress ZIP entry " + name);
            }
        } else {
            throw std::runtime_error("unsupported ZIP compression method");
        }
        const fs::path dst = dst_dir / rel;
        fs::create_directories(dst.parent_path());
        std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
        if (!ofs || (uncomp_sz && !ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(uncomp_sz)))) {
            throw std::runtime_error("failed writing extracted ZIP file");
        }
        total_written += uncomp_sz;
        extracted.push_back(dst);
    }

    // Pick primary 3D model by extension priority, or a single unambiguous texture directory for material preview.
    static constexpr const char* kModelExts[] = {".glb", ".gltf", ".usdz", ".usd", ".usda", ".usdc", ".fbx", ".obj", ".3mf", ".ply", ".stl"};
    for (const char* ext : kModelExts) {
        for (const auto& p : extracted) {
            if (to_lower(p.extension().string()) == ext) return p;
        }
    }
    std::set<fs::path> image_dirs;
    for (const auto& p : extracted) {
        const std::string ext = to_lower(p.extension().string());
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp") {
            image_dirs.insert(p.parent_path());
        }
    }
    if (image_dirs.size() == 1) return *image_dirs.begin();
    if (image_dirs.size() > 1) {
        throw std::invalid_argument("ZIP archive contains multiple texture directories; archive a single texture set");
    }
    return dst_dir;
}

struct UploadedFile {
    std::vector<std::uint8_t> bytes;
    std::string filename;
};

UploadedFile parse_upload(const std::vector<std::uint8_t>& body,
                          const std::unordered_map<std::string, std::string>& headers,
                          const std::unordered_map<std::string, std::string>& query) {
    UploadedFile out;
    if (auto it = query.find("filename"); it != query.end()) out.filename = it->second;
    if (auto it = headers.find("x-filename"); it != headers.end() && out.filename.empty()) out.filename = it->second;

    auto ct_it = headers.find("content-type");
    if (ct_it != headers.end()) {
        const std::string ct_lo = to_lower(ct_it->second);
        const auto bpos = ct_lo.find("boundary=");
        if (ct_lo.find("multipart/form-data") != std::string::npos && bpos != std::string::npos) {
            std::string boundary = trim(ct_it->second.substr(bpos + 9));
            if (auto semi = boundary.find(';'); semi != std::string::npos) boundary.resize(semi);
            if (boundary.size() >= 2 && boundary.front() == '"' && boundary.back() == '"') {
                boundary = boundary.substr(1, boundary.size() - 2);
            }
            const std::string delim = "--" + boundary;
            const std::string_view view(reinterpret_cast<const char*>(body.data()), body.size());
            std::size_t cur = view.find(delim);
            while (cur != std::string_view::npos) {
                cur += delim.size();
                if (cur + 2 <= view.size() && view.substr(cur, 2) == "--") break;
                if (cur + 2 <= view.size() && view.substr(cur, 2) == "\r\n") cur += 2;
                const std::size_t hdr_end = view.find("\r\n\r\n", cur);
                if (hdr_end == std::string_view::npos) break;
                const std::string_view part_hdrs = view.substr(cur, hdr_end - cur);
                const std::size_t data_start = hdr_end + 4;
                const std::size_t next_delim = view.find("\r\n" + delim, data_start);
                if (next_delim == std::string_view::npos) break;
                const std::string_view part_data = view.substr(data_start, next_delim - data_start);
                const std::string hdrs_lo = to_lower(part_hdrs);
                if (hdrs_lo.find("filename=") != std::string::npos || hdrs_lo.find("name=\"file\"") != std::string::npos ||
                    hdrs_lo.find("name=\"model\"") != std::string::npos) {
                    if (const auto fn_pos = hdrs_lo.find("filename=\""); fn_pos != std::string::npos) {
                        const auto fn_end = part_hdrs.find('"', fn_pos + 10);
                        if (fn_end != std::string_view::npos) {
                            out.filename = std::string(part_hdrs.substr(fn_pos + 10, fn_end - (fn_pos + 10)));
                        }
                    }
                    out.bytes.assign(part_data.begin(), part_data.end());
                    return out;
                }
                cur = next_delim + 2;
            }
            throw std::invalid_argument("multipart request missing file part");
        }
    }
    out.bytes = body;
    return out;
}

bool send_all(SocketFd fd, const void* data, std::size_t len) {
    const auto* p = static_cast<const char*>(data);
    while (len > 0) {
        const auto sent = ::send(fd, p, static_cast<int>(std::min<std::size_t>(len, 1u << 20)), 0);
        if (sent <= 0) return false;
        p += sent;
        len -= static_cast<std::size_t>(sent);
    }
    return true;
}

void send_response(SocketFd fd, int status, std::string_view reason, std::string_view content_type,
                   const void* body, std::size_t body_len, const std::string& cors_origin,
                   const std::string& extra_headers = "") {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << status << ' ' << reason << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body_len << "\r\n"
        << "Connection: close\r\n";
    if (!cors_origin.empty()) {
        hdr << "Access-Control-Allow-Origin: " << cors_origin << "\r\n"
            << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
            << "Access-Control-Allow-Headers: Content-Type, X-Filename\r\n";
    }
    if (!extra_headers.empty()) hdr << extra_headers;
    hdr << "\r\n";
    const std::string h = hdr.str();
    if (send_all(fd, h.data(), h.size()) && body_len > 0) {
        send_all(fd, body, body_len);
    }
}

void send_json(SocketFd fd, int status, std::string_view reason, const json& payload, const std::string& cors) {
    const std::string s = payload.dump();
    send_response(fd, status, reason, "application/json", s.data(), s.size(), cors);
}

json build_openapi_spec() {
    return {
        {"openapi", "3.0.3"},
        {"info", {{"title", "Frame3D Render API"}, {"version", FRAME3D_VERSION},
                  {"description", "Native stateless headless 3D rendering, conversion, and inspection microservice."}}},
        {"paths", {
            {"/health", {{"get", {{"summary", "Health check"}}}}},
            {"/info", {{"get", {{"summary", "Renderer adapter and capabilities"}}}}},
            {"/presets", {{"get", {{"summary", "Available presets, styles, environments, and formats"}}}}},
            {"/inspect", {{"post", {{"summary", "Extract 3D asset metadata without GPU rendering"}}}}},
            {"/convert", {{"post", {{"summary", "Convert any supported 3D asset or ZIP bundle into self-contained GLB"}}}}},
            {"/render", {{"post", {{"summary", "Render 3D asset or ZIP bundle to PNG, WebP, JPEG, GIF, or animated WebP/GIF"}}}}},
        }},
    };
}

std::vector<std::string> scan_preset_stems(const fs::path& dir) {
    std::vector<std::string> names;
    std::error_code ec;
    if (fs::is_directory(dir, ec)) {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".json") {
                names.push_back(entry.path().stem().string());
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

json build_presets_json(const fs::path& data_dir) {
    return {
        {"presets", scan_preset_stems(data_dir / "presets" / "scenes")},
        {"lighting", scan_preset_stems(data_dir / "presets" / "lighting")},
        {"motions", scan_preset_stems(data_dir / "presets" / "motion")},
        {"styles", json::array({"pbr","clay","wireframe","clay-wire","normals","toon","uv-checker","parts",
                                "part-id","xray","zebra","matcap","depth","depth-color","silhouette","linework","blueprint"})},
        {"materials", json::array({"sphere","table","drape","folds"})},
        {"output_formats", json::array({"png","webp","jpg","gif","rgba"})},
        {"animated_formats", json::array({"webp","gif"})},
    };
}

bool is_safe_preset_name(std::string_view s) {
    if (s.empty() || s.size() > 64) return false;
    for (unsigned char c : s) {
        if (!std::isalnum(c) && c != '-' && c != '_') return false;
    }
    return true;
}

f::RenderRequest build_http_request(const std::unordered_map<std::string, std::string>& q,
                                    const fs::path& data_dir,
                                    const f::AssetInfo& info,
                                    std::string& out_format,
                                    float& out_quality,
                                    float& out_fps,
                                    std::vector<std::string>& out_sheet_labels) {
    f::RenderRequest req;
    req.shots.clear();
    req.size = {512, 512};
    f::Orbit base_orbit;
    bool has_preset = false;
    double default_explode = 0.0;
    f::ExplodeMode default_explode_mode = f::ExplodeMode::radial;
    out_sheet_labels.clear();

    if (auto it = q.find("size"); it != q.end() && !it->second.empty()) req.size = parse_size_str(it->second);
    if (auto it = q.find("preset"); it != q.end() && !it->second.empty()) {
        if (!is_safe_preset_name(it->second)) throw std::invalid_argument("invalid preset name");
        const auto sp = f::scene_preset(data_dir, it->second);
        req.lighting = sp.lighting;
        req.style = sp.style;
        req.floor = sp.floor;
        req.backdrop = sp.backdrop;
        base_orbit = sp.orbit;
        req.post = sp.post;
        default_explode = sp.explode;
        default_explode_mode = sp.explode_mode;
        has_preset = true;
    }
    if (auto it = q.find("lighting"); it != q.end() && !it->second.empty()) {
        if (!is_safe_preset_name(it->second)) throw std::invalid_argument("invalid lighting preset name");
        const auto bg = req.lighting.background;
        req.lighting = f::lighting_preset(data_dir, it->second);
        if (has_preset) req.lighting.background = bg;
    } else if (!has_preset) {
        req.lighting = f::lighting_preset(data_dir, "neutral");
    }

    if (auto it = q.find("transparent"); it != q.end() && !it->second.empty()) {
        if (parse_bool(it->second)) {
            req.lighting.background = {0, 0, 0, 0};
            req.backdrop.mode = f::BackdropMode::solid;
            if (req.floor.mode != f::FloorMode::none) req.floor.mode = f::FloorMode::shadow_catcher;
        }
    }
    if (auto it = q.find("background"); it != q.end() && !it->second.empty()) {
        req.lighting.background = parse_hex_color(it->second);
        req.backdrop.mode = f::BackdropMode::solid;
    }
    if (auto it = q.find("environment"); it != q.end() && !it->second.empty()) {
        const std::string& env = it->second;
        if (env.starts_with("procedural:")) {
            const std::string_view pname = std::string_view(env).substr(11);
            if (!is_safe_preset_name(pname)) throw std::invalid_argument("invalid procedural environment name");
            req.lighting.indirect_light = env;
        } else {
            if (!is_safe_preset_name(env)) throw std::invalid_argument("invalid environment name");
            const fs::path cand = data_dir / "environments" / (env + ".jpg");
            const fs::path cand_ktx = data_dir / "environments" / (env + ".ktx");
            if (fs::is_regular_file(cand)) req.lighting.indirect_light = cand;
            else if (fs::is_regular_file(cand_ktx)) req.lighting.indirect_light = cand_ktx;
            else req.lighting.indirect_light = "procedural:" + env;
        }
    }
    if (auto it = q.find("env_rotation"); it != q.end() && !it->second.empty())
        req.lighting.indirect_rotation_degrees = parse_strict_float(it->second, "env_rotation");
    if (auto it = q.find("env_intensity"); it != q.end() && !it->second.empty())
        req.lighting.indirect_intensity = parse_strict_float(it->second, "env_intensity");
    if (auto it = q.find("style"); it != q.end() && !it->second.empty())
        req.style.style = f::parse_style(it->second);
    if (auto it = q.find("floor"); it != q.end() && !it->second.empty())
        req.floor.mode = f::parse_floor_mode(it->second);
    if (auto it = q.find("floor_reflection"); it != q.end() && !it->second.empty())
        req.floor.reflection = parse_strict_float(it->second, "floor_reflection");
    if (auto it = q.find("shadow_opacity"); it != q.end() && !it->second.empty())
        req.floor.shadow_opacity = parse_strict_float(it->second, "shadow_opacity");
    if (auto it = q.find("shadow_softness"); it != q.end() && !it->second.empty())
        req.lighting.shadow_softness = parse_strict_float(it->second, "shadow_softness");
    const bool has_backdrop_param = q.contains("backdrop") && !q.at("backdrop").empty();
    if (has_backdrop_param)
        req.backdrop.mode = f::parse_backdrop_mode(q.at("backdrop"));
    if (auto it = q.find("backdrop_colors"); it != q.end() && !it->second.empty()) {
        const auto sep = it->second.find_first_of(",;");
        if (sep == std::string::npos || it->second.find_first_of(",;", sep + 1) != std::string::npos) {
            throw std::invalid_argument("backdrop_colors expects two hex colors as TOP_OR_CENTER,BOTTOM_OR_EDGE");
        }
        req.backdrop.top_or_center = parse_hex_color(trim(std::string_view(it->second).substr(0, sep)));
        req.backdrop.bottom_or_edge = parse_hex_color(trim(std::string_view(it->second).substr(sep + 1)));
        if (!has_backdrop_param && req.backdrop.mode == f::BackdropMode::solid) {
            req.backdrop.mode = f::BackdropMode::radial;
        }
    }
    if (auto it = q.find("tone_mapper"); it != q.end() && !it->second.empty())
        req.post.tone_mapper = f::parse_tone_mapper(it->second);
    if (auto it = q.find("exposure"); it != q.end() && !it->second.empty())
        req.post.exposure = parse_strict_float(it->second, "exposure");
    if (auto it = q.find("contrast"); it != q.end() && !it->second.empty())
        req.post.contrast = parse_strict_float(it->second, "contrast");
    if (auto it = q.find("saturation"); it != q.end() && !it->second.empty())
        req.post.saturation = parse_strict_float(it->second, "saturation");
    if (auto it = q.find("msaa"); it != q.end() && !it->second.empty()) {
        const auto msaa = parse_strict_u64(it->second, "msaa");
        if (msaa > 255) throw std::invalid_argument("msaa must be 0, 1, 2, or 4");
        req.post.msaa = static_cast<std::uint8_t>(msaa);
    }
    if (auto it = q.find("ssao"); it != q.end() && !it->second.empty())
        req.post.ssao = parse_bool(it->second);
    if (auto it = q.find("bloom"); it != q.end() && !it->second.empty())
        req.post.bloom = parse_bool(it->second);
    if (auto it = q.find("vignette"); it != q.end() && !it->second.empty())
        req.post.vignette = parse_bool(it->second);
    if (auto it = q.find("dof"); it != q.end() && !it->second.empty())
        req.post.dof = parse_bool(it->second);
    if (auto it = q.find("projection"); it != q.end() && !it->second.empty())
        base_orbit.projection = f::parse_projection(it->second);
    if (auto it = q.find("view"); it != q.end() && !it->second.empty())
        base_orbit = f::resolve_view(it->second, base_orbit);
    if (auto it = q.find("azimuth"); it != q.end() && !it->second.empty())
        base_orbit.azimuth_degrees = parse_strict_double(it->second, "azimuth");
    if (auto it = q.find("elevation"); it != q.end() && !it->second.empty())
        base_orbit.elevation_degrees = parse_strict_double(it->second, "elevation");
    if (auto it = q.find("zoom"); it != q.end() && !it->second.empty())
        base_orbit.zoom *= parse_strict_double(it->second, "zoom");
    if (auto it = q.find("padding"); it != q.end() && !it->second.empty())
        base_orbit.padding = parse_strict_double(it->second, "padding");
    if (auto it = q.find("fov"); it != q.end() && !it->second.empty()) {
        base_orbit.vertical_fov_degrees = parse_strict_double(it->second, "fov");
        if (!q.contains("projection") || q.at("projection").empty()) {
            base_orbit.projection = f::Projection::perspective;
        }
    }
    if (auto it = q.find("scene"); it != q.end() && !it->second.empty())
        req.scene = parse_strict_u64(it->second, "scene");

    const auto try_strict_index = [](std::string_view s) -> std::optional<std::size_t> {
        std::size_t v = 0;
        const auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (err == std::errc{} && end == s.data() + s.size()) return v;
        return std::nullopt;
    };
    const bool has_variant = q.contains("variant") && !q.at("variant").empty();
    const bool has_variant_idx = q.contains("variant_index") && !q.at("variant_index").empty();
    if (has_variant && has_variant_idx) {
        throw std::invalid_argument("use either variant or variant_index, not both");
    }
    if (has_variant_idx) {
        req.variant = parse_strict_u64(q.at("variant_index"), "variant_index");
    } else if (has_variant) {
        const std::string& spec = q.at("variant");
        std::optional<std::size_t> id;
        for (const auto& v : info.variants) {
            if (v.name != spec) continue;
            if (id) throw std::invalid_argument("more than one material variant has that name; use variant_index");
            id = v.id;
        }
        if (id) req.variant = *id;
        else if (const auto idx = try_strict_index(spec)) req.variant = *idx;
        else throw std::invalid_argument("unknown material variant: " + spec);
    }

    const bool has_clip = q.contains("clip") && !q.at("clip").empty();
    const bool has_clip_idx = q.contains("clip_index") && !q.at("clip_index").empty();
    if (has_clip && has_clip_idx) {
        throw std::invalid_argument("use either clip or clip_index, not both");
    }
    if (has_clip_idx) {
        req.clip = parse_strict_u64(q.at("clip_index"), "clip_index");
    } else if (has_clip) {
        const std::string& spec = q.at("clip");
        std::optional<std::size_t> id;
        for (const auto& c : info.clips) {
            if (c.name != spec) continue;
            if (id) throw std::invalid_argument("more than one animation clip has that name; use clip_index");
            id = c.id;
        }
        if (id) req.clip = *id;
        else if (const auto idx = try_strict_index(spec)) req.clip = *idx;
        else throw std::invalid_argument("unknown animation clip: " + spec);
    }
    if (req.clip && *req.clip >= info.clips.size()) {
        throw std::invalid_argument("animation clip index is out of range");
    }
    if (req.variant && *req.variant >= info.variants.size()) {
        throw std::invalid_argument("material variant index is out of range");
    }
    if (auto it = q.find("node"); it != q.end() && !it->second.empty()) {
        std::istringstream ns(it->second);
        std::string item;
        while (std::getline(ns, item, ',')) {
            item = trim(item);
            if (item.empty()) continue;
            bool matched = false;
            for (const auto& n : info.nodes) {
                if (n.name == item) { req.nodes.push_back(n.id); matched = true; }
            }
            if (!matched) {
                const auto idx = try_strict_index(item);
                if (!idx || *idx >= info.nodes.size()) {
                    throw std::invalid_argument("unknown node: " + item);
                }
                req.nodes.push_back(*idx);
            }
        }
    }

    f::Vec3 obj_rot{0, 0, 0};
    if (auto it = q.find("object_rotation"); it != q.end() && !it->second.empty())
        obj_rot = parse_vec3_str(it->second);
    const bool has_explode = q.contains("explode") && !q.at("explode").empty();
    const double explode = has_explode ? parse_strict_double(q.at("explode"), "explode") : default_explode;
    const bool has_explode_mode = q.contains("explode_mode") && !q.at("explode_mode").empty();
    f::ExplodeMode exp_mode = has_explode_mode ? f::parse_explode_mode(q.at("explode_mode")) : default_explode_mode;
    double time_sec = 0.0;
    const bool has_time = q.contains("time") && !q.at("time").empty();
    if (has_time) time_sec = parse_strict_double(q.at("time"), "time");
    std::optional<double> start_time, end_time;
    if (auto it = q.find("start_time"); it != q.end() && !it->second.empty()) start_time = parse_strict_double(it->second, "start_time");
    if (auto it = q.find("end_time"); it != q.end() && !it->second.empty()) end_time = parse_strict_double(it->second, "end_time");
    if ((start_time || end_time) && !req.clip) {
        throw std::invalid_argument("start_time and end_time require clip or clip_index");
    }
    if ((start_time || end_time) && has_time) {
        throw std::invalid_argument("start_time and end_time cannot be combined with time");
    }
    double t_start = 0.0;
    double t_end = req.clip ? info.clips[*req.clip].duration_seconds : 0.0;
    if (req.clip && (start_time || end_time)) {
        t_start = start_time.value_or(0.0);
        t_end = end_time.value_or(t_end);
        const double dur = info.clips[*req.clip].duration_seconds;
        if (!std::isfinite(t_start) || !std::isfinite(t_end) || t_start < 0.0 || t_end > dur || t_start > t_end) {
            throw std::invalid_argument("start_time and end_time must satisfy 0 <= start <= end <= clip duration");
        }
    }

    out_format = "webp";
    if (auto it = q.find("format"); it != q.end() && !it->second.empty()) out_format = to_lower(it->second);
    if (out_format != "webp" && out_format != "png" && out_format != "jpg" &&
        out_format != "jpeg" && out_format != "gif" && out_format != "rgba") {
        throw std::invalid_argument("format must be png, webp, jpg, jpeg, gif, or rgba");
    }
    out_quality = (out_format == "jpg" || out_format == "jpeg") ? 90.0f : 85.0f;
    if (auto it = q.find("quality"); it != q.end() && !it->second.empty()) out_quality = parse_strict_float(it->second, "quality");
    if (auto it = q.find("webp_quality"); it != q.end() && !it->second.empty() && out_format == "webp")
        out_quality = parse_strict_float(it->second, "webp_quality");
    if (auto it = q.find("jpeg_quality"); it != q.end() && !it->second.empty() && (out_format == "jpg" || out_format == "jpeg"))
        out_quality = parse_strict_float(it->second, "jpeg_quality");
    out_fps = 24.0f;
    if (auto it = q.find("fps"); it != q.end() && !it->second.empty()) out_fps = parse_strict_float(it->second, "fps");

    std::string motion;
    if (auto it = q.find("motion"); it != q.end()) motion = it->second;
    const bool inspect_sheet = q.contains("inspect_sheet") && parse_bool(q.at("inspect_sheet"));
    const bool ortho_sheet = q.contains("ortho_sheet") && parse_bool(q.at("ortho_sheet"));
    const bool contact_sheet = q.contains("contact_sheet") && parse_bool(q.at("contact_sheet"));

    const bool has_frames = q.contains("frames") && !q.at("frames").empty();
    unsigned frames = 1;
    if (has_frames) {
        const auto parsed_frames = parse_strict_u64(q.at("frames"), "frames");
        if (parsed_frames < 1 || parsed_frames > 120) {
            throw std::invalid_argument("frames must be in [1, 120]");
        }
        frames = static_cast<unsigned>(parsed_frames);
    }
    const int sheet_count = (inspect_sheet ? 1 : 0) + (ortho_sheet ? 1 : 0) + (contact_sheet ? 1 : 0);
    if (sheet_count > 1) {
        throw std::invalid_argument("use only one of contact_sheet, inspect_sheet, or ortho_sheet");
    }
    if (sheet_count > 0 && (!motion.empty() || has_frames)) {
        throw std::invalid_argument("motion and frames cannot be combined with sheet outputs");
    }
    if (has_frames && frames > 1 && motion.empty() && !req.clip) {
        throw std::invalid_argument("frames requires motion or an animation clip");
    }
    if (inspect_sheet) {
        static constexpr std::pair<const char*, f::Style> kPanels[4] = {
            {"pbr", f::Style::pbr},
            {"clay", f::Style::clay},
            {"clay-wire", f::Style::clay_wire},
            {"normals", f::Style::normals},
        };
        req.shots.reserve(4);
        for (const auto& [label, st] : kPanels) {
            f::Shot s;
            s.orbit = base_orbit;
            s.object_rotation_degrees = obj_rot;
            s.explode = explode;
            s.explode_mode = exp_mode;
            s.time_seconds = time_sec;
            f::StyleOptions so = req.style;
            so.style = st;
            s.style = so;
            req.shots.push_back(s);
            out_sheet_labels.emplace_back(label);
        }
    } else if (ortho_sheet) {
        static constexpr const char* kViews[6] = {"front", "right", "back", "left", "top", "bottom"};
        req.shots.reserve(6);
        for (const char* name : kViews) {
            f::Shot s;
            s.orbit = f::resolve_view(name, base_orbit);
            s.orbit.projection = f::Projection::orthographic;
            s.object_rotation_degrees = obj_rot;
            s.explode = explode;
            s.explode_mode = exp_mode;
            s.time_seconds = time_sec;
            req.shots.push_back(s);
            out_sheet_labels.emplace_back(name);
        }
    } else if (contact_sheet) {
        std::vector<std::string> view_names;
        if (auto it = q.find("views"); it != q.end() && !it->second.empty()) {
            std::istringstream vs(it->second);
            std::string item;
            while (std::getline(vs, item, ',')) {
                item = trim(item);
                if (!item.empty()) view_names.push_back(item);
            }
        }
        if (view_names.empty()) view_names = {"front", "three-quarter", "right", "back"};
        if (view_names.size() > 16) throw std::invalid_argument("contact_sheet supports at most 16 views");
        req.shots.reserve(view_names.size());
        for (const auto& name : view_names) {
            f::Shot s;
            s.orbit = f::resolve_view(name, base_orbit);
            s.object_rotation_degrees = obj_rot;
            s.explode = explode;
            s.explode_mode = exp_mode;
            s.time_seconds = time_sec;
            req.shots.push_back(s);
            out_sheet_labels.push_back(name);
        }
    } else if (!motion.empty()) {
        if (!is_safe_preset_name(motion)) throw std::invalid_argument("invalid motion preset name");
        auto mp = f::motion_preset(data_dir, motion);
        const bool has_az = q.contains("azimuth") && !q.at("azimuth").empty();
        const bool has_el = q.contains("elevation") && !q.at("elevation").empty();
        if ((mp.mode == "explode" || mp.mode == "spin") && has_preset) {
            mp.start = base_orbit;
        } else {
            mp.start.projection = base_orbit.projection;
            mp.start.vertical_fov_degrees = base_orbit.vertical_fov_degrees;
            mp.start.padding = base_orbit.padding;
            mp.start.zoom = base_orbit.zoom;
        }
        if (has_az) mp.start.azimuth_degrees = base_orbit.azimuth_degrees;
        if (has_el) mp.start.elevation_degrees = base_orbit.elevation_degrees;
        const unsigned n = (q.contains("frames") && !q.at("frames").empty()) ? frames : std::min(mp.frames, 60u);
        std::vector<double> elevs = {mp.start.elevation_degrees};
        if (mp.mode == "orbit-grid") {
            if (auto it = q.find("elevations"); it != q.end() && !it->second.empty()) {
                elevs.clear();
                std::istringstream es(it->second);
                std::string item;
                while (std::getline(es, item, ',')) {
                    item = trim(item);
                    if (!item.empty()) elevs.push_back(parse_strict_double(item, "elevations"));
                }
            } else if (!mp.elevations.empty()) {
                elevs = mp.elevations;
            }
            if (elevs.empty() || elevs.size() > 16) throw std::invalid_argument("orbit-grid requires 1 to 16 elevations over HTTP");
        }
        const std::size_t total = static_cast<std::size_t>(n) * elevs.size();
        if (total > 120) throw std::invalid_argument("motion frame count exceeds HTTP limit of 120 frames");
        req.lock_camera_pivot = (mp.mode != "push-in");
        req.shots.reserve(total);
        for (std::size_t frame = 0; frame < total; ++frame) {
            const std::size_t idx = frame % n;
            const double u = n > 1 ? static_cast<double>(idx) / static_cast<double>(n - 1) : 0.0;
            const double phase = n > 0 ? static_cast<double>(idx) / static_cast<double>(n) : 0.0;
            f::Shot s;
            s.orbit = mp.start;
            s.orbit.elevation_degrees = elevs[frame / n];
            s.object_rotation_degrees = obj_rot;
            s.explode = explode;
            s.explode_mode = (!has_explode_mode && default_explode == 0.0 && mp.explode_mode) ? *mp.explode_mode : exp_mode;
            if (mp.mode == "showcase") {
                const double sn = std::sin(phase * 2.0 * std::numbers::pi);
                const double cs = 0.5 - 0.5 * std::cos(phase * 2.0 * std::numbers::pi);
                s.orbit.azimuth_degrees += mp.sweep_degrees * sn;
                s.orbit.elevation_degrees += mp.elevation_swing * cs;
            } else if (mp.mode == "explode") {
                const double et = std::min(1.0, std::min(phase, 1.0 - phase) * 2.5);
                const double max_exp = (q.contains("explode") && !q.at("explode").empty()) ? explode : mp.explode_max;
                s.explode = max_exp * et * et * (3.0 - 2.0 * et);
            } else if (mp.mode == "spin") {
                s.object_rotation_degrees[1] += mp.sweep_degrees * phase;
            } else if (mp.mode == "reveal" || mp.mode == "push-in") {
                const double ease = u * u * (3.0 - 2.0 * u);
                if (mp.mode == "reveal") {
                    s.orbit.azimuth_degrees += mp.sweep_degrees * ease;
                    s.orbit.elevation_degrees = mp.start.elevation_degrees + (mp.end_elevation - mp.start.elevation_degrees) * ease;
                }
                s.orbit.zoom = (mp.start_zoom + (mp.end_zoom - mp.start_zoom) * ease) * mp.start.zoom;
            } else if (mp.mode == "turntable" || mp.mode == "orbit-grid") {
                s.orbit.azimuth_degrees += mp.sweep_degrees * phase;
            } else {
                throw std::invalid_argument("unknown motion mode " + mp.mode);
            }
            s.time_seconds = (req.clip && !has_time && mp.mode != "orbit-grid")
                ? (n > 1 ? t_start + (t_end - t_start) * u : t_start)
                : time_sec;
            req.shots.push_back(s);
        }
    } else if (frames > 1 && req.clip) {
        req.lock_camera_pivot = true;
        req.shots.reserve(frames);
        for (unsigned i = 0; i < frames; ++i) {
            f::Shot s;
            s.orbit = base_orbit;
            s.object_rotation_degrees = obj_rot;
            s.explode = explode;
            s.explode_mode = exp_mode;
            const double u = static_cast<double>(i) / static_cast<double>(frames - 1);
            s.time_seconds = t_start + (t_end - t_start) * u;
            req.shots.push_back(s);
        }
    } else {
        f::Shot s;
        s.orbit = base_orbit;
        s.object_rotation_degrees = obj_rot;
        s.explode = explode;
        s.explode_mode = exp_mode;
        s.time_seconds = (req.clip && !has_time && (start_time || end_time)) ? t_start : time_sec;
        req.shots.push_back(s);
    }
    if (out_sheet_labels.empty() && req.shots.size() > 1 &&
        out_format != "webp" && out_format != "gif") {
        throw std::invalid_argument("multi-frame HTTP renders require format=webp or format=gif");
    }
    return req;
}

f::ImageFormat parse_out_fmt(std::string_view fmt, std::string& mime) {
    if (fmt == "webp") { mime = "image/webp"; return f::ImageFormat::webp; }
    if (fmt == "jpg" || fmt == "jpeg") { mime = "image/jpeg"; return f::ImageFormat::jpeg; }
    if (fmt == "gif") { mime = "image/gif"; return f::ImageFormat::gif; }
    mime = "image/png";
    return f::ImageFormat::png;
}

struct RenderTask {
    const f::Asset* asset = nullptr;
    const f::RenderRequest* req = nullptr;
    std::promise<std::vector<f::Image>> promise;
};

// Dedicated single-thread Filament worker (strictly respects Filament's same-thread create/render/destroy contract).
class RenderWorker {
public:
    explicit RenderWorker(const f::RendererOptions& opts) {
        std::promise<f::Adapter> ready;
        auto ready_future = ready.get_future();
        worker_ = std::thread([this, opts, p = std::move(ready)]() mutable {
            std::optional<f::Renderer> renderer;
            try {
                renderer.emplace(opts);
                p.set_value(renderer->adapter());
            } catch (...) {
                p.set_exception(std::current_exception());
                return;
            }
            for (;;) {
                std::shared_ptr<RenderTask> task;
                {
                    std::unique_lock<std::mutex> lk(mu_);
                    cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
                    if (stop_ && queue_.empty()) break;
                    task = std::move(queue_.front());
                    queue_.pop_front();
                }
                try {
                    std::vector<f::Image> frames;
                    frames.reserve(task->req->shots.size());
                    renderer->render(*task->asset, *task->req, [&](std::size_t, f::Image&& img) {
                        frames.push_back(std::move(img));
                    });
                    task->promise.set_value(std::move(frames));
                } catch (...) {
                    task->promise.set_exception(std::current_exception());
                }
            }
        });
        try {
            adapter_ = ready_future.get();
        } catch (...) {
            if (worker_.joinable()) worker_.join();
            throw;
        }
    }

    ~RenderWorker() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = true;
        }
        cv_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

    const f::Adapter& adapter() const noexcept { return adapter_; }

    std::vector<f::Image> render(const f::Asset& asset, const f::RenderRequest& req) {
        auto task = std::make_shared<RenderTask>();
        task->asset = &asset;
        task->req = &req;
        auto fut = task->promise.get_future();
        {
            std::lock_guard<std::mutex> lk(mu_);
            queue_.push_back(std::move(task));
        }
        cv_.notify_one();
        return fut.get();
    }

private:
    f::Adapter adapter_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<RenderTask>> queue_;
    bool stop_ = false;
    std::thread worker_;
};

class RenderMemoryBudget {
public:
    explicit RenderMemoryBudget(std::size_t max_bytes) : max_bytes_(max_bytes) {}

    struct Lease {
        RenderMemoryBudget* budget = nullptr;
        std::size_t bytes = 0;
        Lease() = default;
        Lease(RenderMemoryBudget* b, std::size_t n) : budget(b), bytes(n) {}
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        Lease(Lease&& o) noexcept : budget(o.budget), bytes(o.bytes) { o.budget = nullptr; o.bytes = 0; }
        Lease& operator=(Lease&& o) noexcept {
            if (this != &o) { release(); budget = o.budget; bytes = o.bytes; o.budget = nullptr; o.bytes = 0; }
            return *this;
        }
        ~Lease() { release(); }
        void release() {
            if (budget && bytes > 0) budget->release(bytes);
            budget = nullptr;
            bytes = 0;
        }
        explicit operator bool() const noexcept { return budget != nullptr; }
    };

    std::size_t max_bytes() const noexcept { return max_bytes_; }

    Lease try_acquire(std::size_t bytes) {
        std::lock_guard<std::mutex> lk(mu_);
        if (bytes > max_bytes_ || reserved_ > max_bytes_ - bytes) return {};
        reserved_ += bytes;
        return Lease(this, bytes);
    }

private:
    void release(std::size_t bytes) {
        std::lock_guard<std::mutex> lk(mu_);
        reserved_ = reserved_ >= bytes ? reserved_ - bytes : 0;
    }

    std::size_t max_bytes_ = 0;
    std::mutex mu_;
    std::size_t reserved_ = 0;
};

std::uint64_t hash_bytes_64(const std::vector<std::uint8_t>& b) {
    std::uint64_t h = 14695981039346656037ull;
    // Hash length + full content (FNV-1a 64-bit is ~2 GB/s, <2 ms for 4 MB GLB).
    for (std::uint8_t byte : b) {
        h ^= byte;
        h *= 1099511628211ull;
    }
    return h;
}

class MemoryAssetCache {
public:
    explicit MemoryAssetCache(std::size_t max_bytes)
        : max_bytes_(max_bytes),
          max_entries_(max_bytes == 0 ? 0 : std::clamp<std::size_t>(max_bytes / (4u * 1024u * 1024u), 4u, 128u)) {}

    f::Asset get_or_load(const std::vector<std::uint8_t>& bytes, const std::string& label) {
        if (max_bytes_ == 0 || bytes.size() > max_bytes_) {
            return f::Asset::load_memory(bytes, label);
        }
        const std::uint64_t h = hash_bytes_64(bytes);
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->hash == h && it->bytes.size() == bytes.size() &&
                    it->label == label && std::memcmp(it->bytes.data(), bytes.data(), bytes.size()) == 0) {
                    auto entry = std::move(*it);
                    entries_.erase(it);
                    f::Asset hit = entry.asset;
                    entries_.push_back(std::move(entry));
                    return hit;
                }
            }
        }
        f::Asset loaded = f::Asset::load_memory(bytes, label);
        const std::size_t resident = f::detail::asset_memory_bytes(loaded);
        const std::size_t entry_bytes = bytes.size() + resident;
        if (entry_bytes > max_bytes_) {
            return loaded;
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            total_bytes_ += entry_bytes;
            entries_.push_back({h, label, bytes, loaded, entry_bytes});
            while (entries_.size() > max_entries_ || total_bytes_ > max_bytes_) {
                total_bytes_ -= entries_.front().accounted_bytes;
                entries_.erase(entries_.begin());
            }
        }
        return loaded;
    }

private:
    struct Entry {
        std::uint64_t hash = 0;
        std::string label;
        std::vector<std::uint8_t> bytes;
        f::Asset asset;
        std::size_t accounted_bytes = 0;
    };
    std::size_t max_bytes_ = 64u * 1024u * 1024u;
    std::size_t max_entries_ = 16;
    std::mutex mu_;
    std::vector<Entry> entries_;
    std::size_t total_bytes_ = 0;
};

} // namespace

int run_http_server(const ServeOptions& opts) {
    f::detail::send_renderer_logs_to_stderr();

#if defined(_WIN32)
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) throw std::runtime_error("WSAStartup failed");
    struct WsaGuard { ~WsaGuard() { WSACleanup(); } } wsa_guard;
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    g_stop.store(false, std::memory_order_relaxed);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    const fs::path data_dir = f::data_directory();
    // Eagerly initialize warm in-process renderer on its dedicated thread so the very first HTTP request has 0ms cold start.
    RenderWorker worker({parse_device_str(opts.device), opts.max_texture_size});
    MemoryAssetCache asset_cache(opts.cache_bytes);
    RenderMemoryBudget render_budget(opts.max_render_bytes);
    const auto adapter = worker.adapter();
    const std::string device_str = adapter.device == f::Device::hardware ? "gpu" : "cpu";
    const json presets_catalog = build_presets_json(data_dir);
    const json openapi_doc = build_openapi_spec();

    SocketFd server_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == kInvalidSocket) throw std::runtime_error("could not create TCP socket");
    int yes = 1;
    ::setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(opts.port);
    if (opts.host == "0.0.0.0" || opts.host.empty()) {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, opts.host.c_str(), &addr.sin_addr) != 1) {
        close_socket(server_fd);
        throw std::invalid_argument("invalid bind host IPv4 address: " + opts.host);
    }
    if (::bind(server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_socket(server_fd);
        throw std::runtime_error("could not bind " + opts.host + ":" + std::to_string(opts.port));
    }
    if (::listen(server_fd, 64) != 0) {
        close_socket(server_fd);
        throw std::runtime_error("could not listen on socket");
    }

    std::cerr << "frame3d-serve listening on http://" << opts.host << ":" << opts.port
              << " (adapter=" << adapter.name << ", device=" << device_str << ")\n" << std::flush;

    auto set_socket_timeouts = [](SocketFd s) {
#if defined(_WIN32)
        DWORD ms = 30000;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
        ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
#else
        timeval tv{};
        tv.tv_sec = 30;
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    };

    constexpr int kMaxConcurrentClients = 64;
    struct ClientSlot {
        SocketFd fd = kInvalidSocket;
        std::thread thread;
        bool done = false;
    };
    std::mutex clients_mu;
    std::unordered_map<std::uint64_t, ClientSlot> clients;
    std::atomic<int> active_clients{0};
    std::uint64_t next_client_id = 1;

    auto reap_finished_clients = [&]() {
        std::vector<std::thread> finished;
        {
            std::lock_guard<std::mutex> lk(clients_mu);
            for (auto it = clients.begin(); it != clients.end();) {
                if (it->second.done) {
                    if (it->second.thread.joinable()) finished.push_back(std::move(it->second.thread));
                    it = clients.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (auto& t : finished) t.join();
    };

    auto handle_client = [&](std::uint64_t cid, SocketFd client) {
        struct ClientGuard {
            std::mutex& mu;
            std::unordered_map<std::uint64_t, ClientSlot>& map;
            std::atomic<int>& count;
            std::uint64_t id;
            SocketFd sock;
            ~ClientGuard() {
                {
                    std::lock_guard<std::mutex> lk(mu);
                    if (auto it = map.find(id); it != map.end()) {
                        it->second.fd = kInvalidSocket;
                        it->second.done = true;
                    }
                }
                close_socket(sock);
                count.fetch_sub(1, std::memory_order_acq_rel);
            }
        } cg{clients_mu, clients, active_clients, cid, client};
        set_socket_timeouts(client);
        int nodelay = 1;
        ::setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

        try {
            // Read HTTP headers (up to 64 KB)
            std::string raw;
            raw.reserve(4096);
            char chunk[8192];
            std::size_t hdr_end = std::string::npos;
            while (hdr_end == std::string::npos) {
                const auto n = ::recv(client, chunk, sizeof(chunk), 0);
                if (n <= 0) return;
                raw.append(chunk, static_cast<std::size_t>(n));
                hdr_end = raw.find("\r\n\r\n");
                if (raw.size() > 65536 && hdr_end == std::string::npos) {
                    send_json(client, 431, "Request Header Fields Too Large", {{"error", "headers too large"}}, opts.cors_origin);
                    return;
                }
            }
            const std::size_t body_start = hdr_end + 4;
            std::istringstream hss(raw.substr(0, hdr_end));
            std::string req_line;
            if (!std::getline(hss, req_line)) return;
            if (!req_line.empty() && req_line.back() == '\r') req_line.pop_back();
            std::istringstream rl(req_line);
            std::string method, target, version;
            rl >> method >> target >> version;

            std::unordered_map<std::string, std::string> headers;
            std::string hline;
            while (std::getline(hss, hline)) {
                if (!hline.empty() && hline.back() == '\r') hline.pop_back();
                const auto colon = hline.find(':');
                if (colon != std::string::npos) {
                    headers[to_lower(trim(hline.substr(0, colon)))] = trim(hline.substr(colon + 1));
                }
            }

            if (method == "OPTIONS") {
                send_response(client, 204, "No Content", "text/plain", "", 0, opts.cors_origin);
                return;
            }

            std::string path = target;
            std::string query_str;
            if (const auto qpos = target.find('?'); qpos != std::string::npos) {
                path = target.substr(0, qpos);
                query_str = target.substr(qpos + 1);
            }
            const auto query = parse_query(query_str);

            if (method == "GET") {
                if (path == "/health" || path == "/healthz" || path == "/readyz" || path == "/") {
                    send_json(client, 200, "OK", {{"status", "ok"}, {"version", FRAME3D_VERSION},
                                                  {"adapter", adapter.name}, {"device", device_str}}, opts.cors_origin);
                    return;
                }
                if (path == "/info") {
                    send_json(client, 200, "OK", {{"version", FRAME3D_VERSION}, {"adapter", adapter.name},
                                                  {"device", device_str}, {"max_upload_bytes", opts.max_upload_bytes}}, opts.cors_origin);
                    return;
                }
                if (path == "/presets") {
                    send_json(client, 200, "OK", presets_catalog, opts.cors_origin);
                    return;
                }
                if (path == "/openapi.json") {
                    send_json(client, 200, "OK", openapi_doc, opts.cors_origin);
                    return;
                }
                send_json(client, 404, "Not Found", {{"error", "unknown endpoint"}}, opts.cors_origin);
                return;
            }

            if (method != "POST" || (path != "/render" && path != "/inspect" && path != "/convert")) {
                send_json(client, 404, "Not Found", {{"error", "unknown endpoint"}}, opts.cors_origin);
                return;
            }

            std::vector<std::uint8_t> body;
            const bool is_chunked = [&]() {
                auto it = headers.find("transfer-encoding");
                return it != headers.end() && to_lower(it->second).find("chunked") != std::string::npos;
            }();
            if (auto it = headers.find("expect"); it != headers.end() && to_lower(it->second).find("100-continue") != std::string::npos) {
                static constexpr char kContinue[] = "HTTP/1.1 100 Continue\r\n\r\n";
                if (!send_all(client, kContinue, sizeof(kContinue) - 1)) return;
            }
            if (is_chunked) {
                std::string buf = raw.size() > body_start ? raw.substr(body_start) : std::string{};
                auto fill_until = [&](std::size_t need) -> bool {
                    while (buf.size() < need) {
                        const auto n = ::recv(client, chunk, sizeof(chunk), 0);
                        if (n <= 0) return false;
                        buf.append(chunk, static_cast<std::size_t>(n));
                    }
                    return true;
                };
                for (;;) {
                    std::size_t line_end = buf.find("\r\n");
                    while (line_end == std::string::npos) {
                        if (buf.size() > 1024) {
                            send_json(client, 400, "Bad Request", {{"error", "invalid chunk header"}}, opts.cors_origin);
                            return;
                        }
                        const auto n = ::recv(client, chunk, sizeof(chunk), 0);
                        if (n <= 0) return;
                        buf.append(chunk, static_cast<std::size_t>(n));
                        line_end = buf.find("\r\n");
                    }
                    std::string size_str = trim(buf.substr(0, line_end));
                    if (auto semi = size_str.find(';'); semi != std::string::npos) size_str = trim(size_str.substr(0, semi));
                    std::uint64_t csz_u64 = 0;
                    const auto [cend, cerr] = std::from_chars(size_str.data(), size_str.data() + size_str.size(), csz_u64, 16);
                    if (size_str.empty() || cerr != std::errc{} || cend != size_str.data() + size_str.size()) {
                        send_json(client, 400, "Bad Request", {{"error", "invalid chunk size"}}, opts.cors_origin);
                        return;
                    }
                    const std::size_t csz = static_cast<std::size_t>(csz_u64);
                    buf.erase(0, line_end + 2);
                    if (csz == 0) break;
                    if (csz > opts.max_upload_bytes || body.size() + csz > opts.max_upload_bytes) {
                        send_json(client, 413, "Payload Too Large", {{"error", "upload exceeds max size"}}, opts.cors_origin);
                        return;
                    }
                    if (!fill_until(csz + 2)) return;
                    body.insert(body.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(csz));
                    buf.erase(0, csz + 2);
                }
                if (body.empty()) {
                    send_json(client, 400, "Bad Request", {{"error", "empty request body"}}, opts.cors_origin);
                    return;
                }
            } else {
                std::size_t content_len = 0;
                if (auto it = headers.find("content-length"); it != headers.end()) {
                    content_len = static_cast<std::size_t>(parse_strict_u64(trim(it->second), "Content-Length"));
                }
                if (content_len == 0) {
                    send_json(client, 400, "Bad Request", {{"error", "empty request body"}}, opts.cors_origin);
                    return;
                }
                if (content_len > opts.max_upload_bytes) {
                    send_json(client, 413, "Payload Too Large", {{"error", "upload exceeds max size"}}, opts.cors_origin);
                    return;
                }
                body.reserve(content_len);
                if (raw.size() > body_start) {
                    const std::size_t avail = std::min(content_len, raw.size() - body_start);
                    body.insert(body.end(), raw.begin() + static_cast<std::ptrdiff_t>(body_start),
                                raw.begin() + static_cast<std::ptrdiff_t>(body_start + avail));
                }
                while (body.size() < content_len) {
                    const auto want = static_cast<int>(std::min<std::size_t>(sizeof(chunk), content_len - body.size()));
                    const auto n = ::recv(client, chunk, want, 0);
                    if (n <= 0) return;
                    body.insert(body.end(), chunk, chunk + n);
                }
            }

            const UploadedFile up = parse_upload(body, headers, query);
            if (up.bytes.empty()) {
                send_json(client, 400, "Bad Request", {{"error", "empty model payload"}}, opts.cors_origin);
                return;
            }
            const std::string ext = detect_ext_from_bytes(up.bytes, up.filename);
            const bool is_zip = (ext == ".zip") &&
                                (up.bytes.size() >= 4 && up.bytes[0] == 'P' && up.bytes[1] == 'K');
            TempDirGuard tmp_guard;
            fs::path zip_entry;
            if (is_zip) {
                tmp_guard = create_unique_temp_dir("frame3d-http-");
                zip_entry = extract_zip_bundle(up.bytes, tmp_guard.path, opts.max_upload_bytes * 2);
            }
            const std::string label = up.filename.empty() ? ("upload" + ext) : up.filename;

            if (path == "/inspect") {
                const bool fast = query.contains("fast") && parse_bool(query.at("fast"));
                const f::AssetInfo info = is_zip
                    ? (fast ? f::Asset::inspect_fast(zip_entry) : f::Asset::inspect(zip_entry))
                    : (fast ? f::Asset::inspect_memory_fast(up.bytes, label) : f::Asset::inspect_memory(up.bytes, label));
                const std::string info_raw = f::detail::serialize_asset_info_json(info, -1);
                const std::string wrapped = "{\"ok\":true,\"info\":" + info_raw + "}";
                send_response(client, 200, "OK", "application/json", wrapped.data(), wrapped.size(), opts.cors_origin);
                return;
            }

            // Load asset (in-memory zero-disk fast path for single files; extracted dir for ZIP bundles).
            std::optional<f::MaterialPreview> mat_preview;
            if (auto it = query.find("material"); it != query.end() && !it->second.empty()) {
                auto& mp = mat_preview.emplace();
                mp.shape = f::material_shape(it->second);
                if (auto mi = query.find("material_index"); mi != query.end() && !mi->second.empty())
                    mp.material_index = parse_strict_u64(mi->second, "material_index");
                if (auto ti = query.find("tiles"); ti != query.end() && !ti->second.empty())
                    mp.tiles = parse_strict_float(ti->second, "tiles");
                if (auto di = query.find("displacement"); di != query.end() && !di->second.empty())
                    mp.displacement = parse_strict_float(di->second, "displacement");
            }

            const f::Asset asset = [&]() {
                if (is_zip) {
                    return mat_preview ? f::Asset::load_material(zip_entry, *mat_preview) : f::Asset::load(zip_entry);
                }
                if (mat_preview) {
                    tmp_guard = create_unique_temp_dir("frame3d-http-");
                    const fs::path fpath = tmp_guard.path / ("model" + ext);
                    std::ofstream ofs(fpath, std::ios::binary | std::ios::trunc);
                    if (!ofs ||
                        (!up.bytes.empty() &&
                         !ofs.write(reinterpret_cast<const char*>(up.bytes.data()),
                                    static_cast<std::streamsize>(up.bytes.size())))) {
                        throw std::runtime_error("failed to stage uploaded material model");
                    }
                    ofs.close();
                    if (!ofs) throw std::runtime_error("failed to flush staged material model");
                    return f::Asset::load_material(fpath, *mat_preview);
                }
                return asset_cache.get_or_load(up.bytes, label);
            }();

            if (path == "/convert") {
                const auto glb = asset.to_glb();
                send_response(client, 200, "OK", "model/gltf-binary", glb.data(), glb.size(), opts.cors_origin);
                return;
            }

            // POST /render
            const auto t0 = std::chrono::steady_clock::now();
            std::string fmt_str;
            float quality = 90.0f, fps = 24.0f;
            std::vector<std::string> sheet_labels;
            const f::RenderRequest req = build_http_request(query, data_dir, asset.info(), fmt_str, quality, fps, sheet_labels);

            // Enforce checked total-pixel memory budget across concurrent requests before queueing.
            const std::uint64_t frame_bytes = static_cast<std::uint64_t>(req.size.width) * req.size.height * 4ull;
            const std::uint64_t shot_count = std::max<std::size_t>(1, req.shots.size());
            const std::uint64_t max_budget = static_cast<std::uint64_t>(render_budget.max_bytes());
            if (frame_bytes == 0 || shot_count > max_budget / frame_bytes) {
                throw std::invalid_argument(
                    "requested render exceeds server pixel memory budget (" +
                    std::to_string(max_budget / (1024ull * 1024ull)) + " MB); reduce size or frames");
            }
            std::uint64_t needed_bytes = frame_bytes * shot_count;
            if (!sheet_labels.empty()) {
                // Account for the actual assembled contact sheet RGBA buffer (including grid padding,
                // gaps, and label strips) in addition to individual rendered tiles.
                const std::uint64_t actual_sheet_bytes = ContactSheet::sheet_bytes(req.size, shot_count);
                if (actual_sheet_bytes > max_budget || needed_bytes > max_budget - actual_sheet_bytes) {
                    throw std::invalid_argument("requested sheet exceeds server pixel memory budget; reduce size or views");
                }
                needed_bytes += actual_sheet_bytes;
            }
            auto mem_lease = render_budget.try_acquire(static_cast<std::size_t>(needed_bytes));
            if (!mem_lease) {
                send_json(client, 503, "Service Unavailable",
                          {{"error", "render memory budget temporarily exhausted; retry shortly"}}, opts.cors_origin);
                return;
            }

            std::vector<f::Image> frames = worker.render(asset, req);
            std::optional<ContactSheet> sheet;
            if (!sheet_labels.empty()) {
                const bool transparent_sheet = req.lighting.background[3] < 0.5f && req.backdrop.mode == f::BackdropMode::solid;
                sheet.emplace(req.size, frames.size(), transparent_sheet);
                for (std::size_t i = 0; i < frames.size(); ++i) {
                    sheet->add(i, frames[i], sheet_labels[i]);
                }
                frames.clear();
                frames.shrink_to_fit();
            }
            std::vector<std::uint8_t> encoded;
            std::string mime;
            if (fmt_str == "rgba") {
                mime = "application/octet-stream";
                encoded = sheet ? sheet->take_image().pixels : std::move(frames.front().pixels);
            } else {
                const f::ImageFormat fmt = parse_out_fmt(fmt_str, mime);
                if (sheet) {
                    encoded = f::encode(sheet->image(), fmt, quality);
                } else {
                    encoded = (frames.size() > 1 && (fmt == f::ImageFormat::webp || fmt == f::ImageFormat::gif))
                        ? f::encode_animation(frames, fmt, fps, quality)
                        : f::encode(frames.front(), fmt, quality);
                }
            }
            frames.clear();
            frames.shrink_to_fit();
            sheet.reset();
            // For compressed formats the raw RGBA buffers are already freed above; for zero-copy
            // raw RGBA, keep the pixel budget lease held until the response buffer is sent & freed.
            if (fmt_str != "rgba") {
                mem_lease.release();
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::ostringstream xhdr;
            xhdr << "X-Frame3D-Device: " << device_str << "\r\n"
                 << "X-Frame3D-Adapter: " << adapter.name << "\r\n"
                 << "X-Frame3D-Elapsed-Ms: " << std::fixed << std::setprecision(2) << ms << "\r\n";
            send_response(client, 200, "OK", mime, encoded.data(), encoded.size(), opts.cors_origin, xhdr.str());
            encoded.clear();
            encoded.shrink_to_fit();
            mem_lease.release();
        } catch (const std::invalid_argument& ex) {
            send_json(client, 400, "Bad Request", {{"error", ex.what()}}, opts.cors_origin);
        } catch (const std::exception& ex) {
            send_json(client, 422, "Unprocessable Entity", {{"error", ex.what()}}, opts.cors_origin);
        }
    };

    while (!g_stop.load(std::memory_order_relaxed)) {
        reap_finished_clients();
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(server_fd, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 100000; // 100ms wake interval so shutdown never hangs in accept()
        const int sel = ::select(static_cast<int>(server_fd) + 1, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

        sockaddr_in peer{};
        socklen_t peer_len = sizeof(peer);
        SocketFd client = ::accept(server_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (client == kInvalidSocket) {
            if (g_stop.load(std::memory_order_relaxed)) break;
            continue;
        }
        if (active_clients.load(std::memory_order_acquire) >= kMaxConcurrentClients) {
            send_json(client, 503, "Service Unavailable", {{"error", "server busy; retry shortly"}}, opts.cors_origin);
            close_socket(client);
            continue;
        }
        active_clients.fetch_add(1, std::memory_order_acq_rel);
        const std::uint64_t cid = next_client_id++;
        std::lock_guard<std::mutex> lk(clients_mu);
        auto& slot = clients[cid];
        slot.fd = client;
        slot.thread = std::thread(handle_client, cid, client);
    }

    close_socket(server_fd);
    // Gracefully drain in-flight responses for up to 1.5s, then unblock any stalled clients and join every thread.
    for (int i = 0; i < 150 && active_clients.load(std::memory_order_acquire) > 0; ++i) {
        reap_finished_clients();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    {
        std::lock_guard<std::mutex> lk(clients_mu);
        for (auto& [_, slot] : clients) {
            if (!slot.done && slot.fd != kInvalidSocket) {
                ::shutdown(slot.fd, kShutBoth);
            }
        }
    }
    std::vector<std::thread> remaining;
    {
        std::lock_guard<std::mutex> lk(clients_mu);
        for (auto& [_, slot] : clients) {
            if (slot.thread.joinable()) remaining.push_back(std::move(slot.thread));
        }
        clients.clear();
    }
    for (auto& t : remaining) t.join();
    return 0;
}

} // namespace frame3d::cli
