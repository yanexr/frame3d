#include "texture_provider.hpp"

#include <filament/Texture.h>
#include <libdeflate.h>
#include <webp/decode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

extern "C" {
int stbi_info_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp);
unsigned char* stbi_load_from_memory(const unsigned char* buffer, int len, int* x, int* y, int* comp, int req_comp);
void stbi_image_free(void* retval_from_stbi_load);
}

namespace frame3d::detail {
namespace {

namespace f = filament;
namespace gltf = filament::gltfio;
using Bytes = std::vector<std::uint8_t>;

constexpr int kMaxInputEdge = 16384;
constexpr std::uint64_t kMaxInputPixels = 16384ull * 8192ull; // allows full 8K×8K (67.1M) & 16K×8K maps

const std::array<float, 256>& srgb_to_linear_lut() {
    static const auto lut = [] {
        std::array<float, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const float c = static_cast<float>(i) / 255.0f;
            table[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return lut;
}

const std::array<std::uint8_t, 4096>& linear_to_srgb_lut() {
    static const auto lut = [] {
        std::array<std::uint8_t, 4096> table{};
        for (int i = 0; i < 4096; ++i) {
            const float c = static_cast<float>(i) / 4095.0f;
            const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
            table[i] = static_cast<std::uint8_t>(std::lround(std::clamp(s, 0.0f, 1.0f) * 255.0f));
        }
        return table;
    }();
    return lut;
}

inline std::uint8_t linear_to_srgb_u8(float c) {
    const int idx = static_cast<int>(std::clamp(c, 0.0f, 1.0f) * 4095.0f + 0.5f);
    return linear_to_srgb_lut()[static_cast<std::size_t>(idx)];
}

std::unique_ptr<Bytes> downsample_box(const std::uint8_t* src, int sw, int sh, int dw, int dh, bool srgb) {
    auto dst = std::make_unique<Bytes>(static_cast<std::size_t>(dw) * dh * 4);
    const auto& to_lin = srgb_to_linear_lut();
    const float sx = static_cast<float>(sw) / static_cast<float>(dw);
    const float sy = static_cast<float>(sh) / static_cast<float>(dh);

    // Fast path for exact 2x2 box downsampling (e.g. 4096->2048).
    if (sw == dw * 2 && sh == dh * 2) {
        for (int y = 0; y < dh; ++y) {
            const std::uint8_t* r0 = src + static_cast<std::size_t>(y * 2) * sw * 4;
            const std::uint8_t* r1 = r0 + static_cast<std::size_t>(sw) * 4;
            std::uint8_t* dst_row = dst->data() + static_cast<std::size_t>(y) * dw * 4;
            if (srgb) {
                for (int x = 0; x < dw; ++x) {
                    const std::uint8_t* p00 = r0 + static_cast<std::size_t>(x * 2) * 4;
                    const std::uint8_t* p10 = p00 + 4;
                    const std::uint8_t* p01 = r1 + static_cast<std::size_t>(x * 2) * 4;
                    const std::uint8_t* p11 = p01 + 4;
                    std::uint8_t* out = dst_row + static_cast<std::size_t>(x) * 4;
                    out[0] = linear_to_srgb_u8(0.25f * (to_lin[p00[0]] + to_lin[p10[0]] + to_lin[p01[0]] + to_lin[p11[0]]));
                    out[1] = linear_to_srgb_u8(0.25f * (to_lin[p00[1]] + to_lin[p10[1]] + to_lin[p01[1]] + to_lin[p11[1]]));
                    out[2] = linear_to_srgb_u8(0.25f * (to_lin[p00[2]] + to_lin[p10[2]] + to_lin[p01[2]] + to_lin[p11[2]]));
                    out[3] = static_cast<std::uint8_t>((unsigned(p00[3]) + p10[3] + p01[3] + p11[3] + 2u) >> 2);
                }
            } else {
                for (int x = 0; x < dw; ++x) {
                    const std::uint8_t* p00 = r0 + static_cast<std::size_t>(x * 2) * 4;
                    const std::uint8_t* p10 = p00 + 4;
                    const std::uint8_t* p01 = r1 + static_cast<std::size_t>(x * 2) * 4;
                    const std::uint8_t* p11 = p01 + 4;
                    std::uint8_t* out = dst_row + static_cast<std::size_t>(x) * 4;
                    for (int c = 0; c < 4; ++c) {
                        out[c] = static_cast<std::uint8_t>((unsigned(p00[c]) + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                    }
                }
            }
        }
        return dst;
    }

    for (int y = 0; y < dh; ++y) {
        const int y0 = static_cast<int>(y * sy);
        const int y1 = std::min(sh, std::max(y0 + 1, static_cast<int>(std::ceil((y + 1) * sy))));
        for (int x = 0; x < dw; ++x) {
            const int x0 = static_cast<int>(x * sx);
            const int x1 = std::min(sw, std::max(x0 + 1, static_cast<int>(std::ceil((x + 1) * sx))));
            const float inv = 1.0f / static_cast<float>((y1 - y0) * (x1 - x0));
            std::uint8_t* out = dst->data() + (static_cast<std::size_t>(y) * dw + x) * 4;
            if (srgb) {
                float acc[4]{0, 0, 0, 0};
                for (int py = y0; py < y1; ++py) {
                    const std::uint8_t* row = src + static_cast<std::size_t>(py) * sw * 4;
                    for (int px = x0; px < x1; ++px) {
                        const std::uint8_t* p = row + static_cast<std::size_t>(px) * 4;
                        acc[0] += to_lin[p[0]];
                        acc[1] += to_lin[p[1]];
                        acc[2] += to_lin[p[2]];
                        acc[3] += static_cast<float>(p[3]);
                    }
                }
                out[0] = linear_to_srgb_u8(acc[0] * inv);
                out[1] = linear_to_srgb_u8(acc[1] * inv);
                out[2] = linear_to_srgb_u8(acc[2] * inv);
                out[3] = static_cast<std::uint8_t>(std::clamp(acc[3] * inv + 0.5f, 0.0f, 255.0f));
            } else {
                std::uint32_t acc[4]{0, 0, 0, 0};
                const std::uint32_t count = static_cast<std::uint32_t>((y1 - y0) * (x1 - x0));
                const std::uint32_t half = count / 2;
                for (int py = y0; py < y1; ++py) {
                    const std::uint8_t* row = src + static_cast<std::size_t>(py) * sw * 4;
                    for (int px = x0; px < x1; ++px) {
                        const std::uint8_t* p = row + static_cast<std::size_t>(px) * 4;
                        acc[0] += p[0];
                        acc[1] += p[1];
                        acc[2] += p[2];
                        acc[3] += p[3];
                    }
                }
                out[0] = static_cast<std::uint8_t>((acc[0] + half) / count);
                out[1] = static_cast<std::uint8_t>((acc[1] + half) / count);
                out[2] = static_cast<std::uint8_t>((acc[2] + half) / count);
                out[3] = static_cast<std::uint8_t>((acc[3] + half) / count);
            }
        }
    }
    return dst;
}

struct DecodedImage {
    void* pixels = nullptr;
    std::size_t byte_size = 0;
    void (*deleter)(void*, std::size_t, void*) = nullptr;
    void* user = nullptr;
    const char* error = nullptr;
};

inline int paeth_predictor(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}

// Fast 8-bit non-interlaced PNG decoder backed by hardware-accelerated libdeflate (~4-5x faster than stb_image).
// Returns nullptr on exotic PNGs (palette, 16-bit, interlaced, tRNS) so caller seamlessly falls back to stb_image.
std::unique_ptr<Bytes> decode_png_fast(const std::uint8_t* data, std::size_t len, int& out_w, int& out_h) {
    static constexpr std::uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (len < 33 || std::memcmp(data, kSig, 8) != 0) return nullptr;

    auto read_be32 = [&](std::size_t off) -> std::uint32_t {
        return (std::uint32_t(data[off]) << 24) | (std::uint32_t(data[off + 1]) << 16) |
               (std::uint32_t(data[off + 2]) << 8) | std::uint32_t(data[off + 3]);
    };

    std::uint32_t w = 0, h = 0;
    std::uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    bool got_ihdr = false;
    std::size_t idat_total = 0;
    const std::uint8_t* single_idat = nullptr;
    std::size_t single_idat_len = 0;
    int idat_count = 0;

    std::size_t pos = 8;
    while (pos + 12 <= len) {
        const std::uint32_t clen = read_be32(pos);
        if (pos + 12 + clen > len) return nullptr;
        const char* tag = reinterpret_cast<const char*>(data + pos + 4);
        const std::uint8_t* body = data + pos + 8;
        if (std::memcmp(tag, "IHDR", 4) == 0) {
            if (clen < 13) return nullptr;
            w = read_be32(pos + 8);
            h = read_be32(pos + 12);
            bit_depth = body[8];
            color_type = body[9];
            if (body[10] != 0 || body[11] != 0) return nullptr;
            interlace = body[12];
            got_ihdr = true;
            if (bit_depth != 8 || interlace != 0 ||
                (color_type != 0 && color_type != 2 && color_type != 4 && color_type != 6)) {
                return nullptr;
            }
            if (w == 0 || h == 0 || w > static_cast<std::uint32_t>(kMaxInputEdge) ||
                h > static_cast<std::uint32_t>(kMaxInputEdge) ||
                static_cast<std::uint64_t>(w) * h > kMaxInputPixels) {
                return nullptr;
            }
        } else if (std::memcmp(tag, "tRNS", 4) == 0) {
            return nullptr; // Delegate simple-transparency chunk to stb_image.
        } else if (std::memcmp(tag, "IDAT", 4) == 0) {
            if (idat_count == 0) { single_idat = body; single_idat_len = clen; }
            idat_total += clen;
            ++idat_count;
        } else if (std::memcmp(tag, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + clen;
    }
    if (!got_ihdr || idat_total == 0) return nullptr;

    const std::uint8_t* zsrc = single_idat;
    std::size_t zlen = single_idat_len;
    Bytes idat_concat;
    if (idat_count > 1) {
        idat_concat.reserve(idat_total);
        pos = 8;
        while (pos + 12 <= len) {
            const std::uint32_t clen = read_be32(pos);
            if (pos + 12 + clen > len) return nullptr;
            const char* tag = reinterpret_cast<const char*>(data + pos + 4);
            if (std::memcmp(tag, "IDAT", 4) == 0) {
                idat_concat.insert(idat_concat.end(), data + pos + 8, data + pos + 8 + clen);
            } else if (std::memcmp(tag, "IEND", 4) == 0) {
                break;
            }
            pos += 12 + clen;
        }
        zsrc = idat_concat.data();
        zlen = idat_concat.size();
    }

    const std::size_t bpp = (color_type == 6) ? 4 : (color_type == 2 ? 3 : (color_type == 4 ? 2 : 1));
    const std::size_t stride = static_cast<std::size_t>(w) * bpp;
    const std::size_t raw_size = (stride + 1) * h;

    thread_local std::unique_ptr<libdeflate_decompressor, decltype(&libdeflate_free_decompressor)> dec(
        libdeflate_alloc_decompressor(), libdeflate_free_decompressor);
    if (!dec) return nullptr;
    Bytes raw(raw_size);
    std::size_t actual = 0;
    if (libdeflate_zlib_decompress(dec.get(), zsrc, zlen, raw.data(), raw.size(), &actual) != LIBDEFLATE_SUCCESS ||
        actual != raw_size) {
        return nullptr;
    }

    // In-place PNG unfiltering.
    for (std::uint32_t y = 0; y < h; ++y) {
        std::uint8_t* row = raw.data() + static_cast<std::size_t>(y) * (stride + 1);
        const std::uint8_t filter = row[0];
        std::uint8_t* cur = row + 1;
        const std::uint8_t* prev = y ? (cur - (stride + 1)) : nullptr;
        switch (filter) {
            case 0: break;
            case 1:
                for (std::size_t i = bpp; i < stride; ++i) cur[i] = static_cast<std::uint8_t>(cur[i] + cur[i - bpp]);
                break;
            case 2:
                if (prev) {
                    for (std::size_t i = 0; i < stride; ++i) cur[i] = static_cast<std::uint8_t>(cur[i] + prev[i]);
                }
                break;
            case 3:
                for (std::size_t i = 0; i < stride; ++i) {
                    const int a = i >= bpp ? cur[i - bpp] : 0;
                    const int b = prev ? prev[i] : 0;
                    cur[i] = static_cast<std::uint8_t>(cur[i] + ((a + b) >> 1));
                }
                break;
            case 4:
                for (std::size_t i = 0; i < stride; ++i) {
                    const int a = i >= bpp ? cur[i - bpp] : 0;
                    const int b = prev ? prev[i] : 0;
                    const int c = (i >= bpp && prev) ? prev[i - bpp] : 0;
                    cur[i] = static_cast<std::uint8_t>(cur[i] + paeth_predictor(a, b, c));
                }
                break;
            default:
                return nullptr;
        }
    }

    auto rgba = std::make_unique<Bytes>(static_cast<std::size_t>(w) * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t* src = raw.data() + static_cast<std::size_t>(y) * (stride + 1) + 1;
        std::uint8_t* dst = rgba->data() + static_cast<std::size_t>(y) * w * 4;
        if (bpp == 4) {
            std::memcpy(dst, src, static_cast<std::size_t>(w) * 4);
        } else if (bpp == 3) {
            for (std::uint32_t x = 0; x < w; ++x) {
                dst[x * 4 + 0] = src[x * 3 + 0];
                dst[x * 4 + 1] = src[x * 3 + 1];
                dst[x * 4 + 2] = src[x * 3 + 2];
                dst[x * 4 + 3] = 255;
            }
        } else if (bpp == 2) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t g = src[x * 2];
                dst[x * 4 + 0] = g; dst[x * 4 + 1] = g; dst[x * 4 + 2] = g;
                dst[x * 4 + 3] = src[x * 2 + 1];
            }
        } else {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t g = src[x];
                dst[x * 4 + 0] = g; dst[x * 4 + 1] = g; dst[x * 4 + 2] = g; dst[x * 4 + 3] = 255;
            }
        }
    }
    out_w = static_cast<int>(w);
    out_h = static_cast<int>(h);
    return rgba;
}

DecodedImage decode_texture_worker(
    const std::uint8_t* data, std::size_t byte_count,
    bool is_webp, bool srgb, int src_w, int src_h, int dst_w, int dst_h) {
    DecodedImage result;
    if (is_webp) {
        auto buf = std::make_unique<Bytes>(static_cast<std::size_t>(dst_w) * dst_h * 4);
        WebPDecoderConfig config;
        if (!WebPInitDecoderConfig(&config)) {
            result.error = "could not initialize WebP decoder";
            return result;
        }
        config.output.colorspace = MODE_RGBA;
        config.output.u.RGBA.rgba = buf->data();
        config.output.u.RGBA.stride = dst_w * 4;
        config.output.u.RGBA.size = buf->size();
        config.output.is_external_memory = 1;
        if (dst_w != src_w || dst_h != src_h) {
            config.options.use_scaling = 1;
            config.options.scaled_width = dst_w;
            config.options.scaled_height = dst_h;
        }
        const VP8StatusCode status = WebPDecode(data, byte_count, &config);
        WebPFreeDecBuffer(&config.output);
        if (status != VP8_STATUS_OK) {
            result.error = "could not decode WebP texture";
            return result;
        }
        auto* raw = buf.release();
        result.pixels = raw->data();
        result.byte_size = raw->size();
        result.deleter = [](void*, std::size_t, void* user) { delete static_cast<Bytes*>(user); };
        result.user = raw;
        return result;
    }

    // Fast path: hardware-accelerated libdeflate PNG decode (~4-5x faster than stb_image scalar inflate).
    int pw = 0, ph = 0;
    if (auto fast_png = decode_png_fast(data, byte_count, pw, ph); fast_png && pw == src_w && ph == src_h) {
        std::unique_ptr<Bytes> final_buf = (dst_w != src_w || dst_h != src_h)
            ? downsample_box(fast_png->data(), src_w, src_h, dst_w, dst_h, srgb)
            : std::move(fast_png);
        auto* raw = final_buf.release();
        result.pixels = raw->data();
        result.byte_size = raw->size();
        result.deleter = [](void*, std::size_t, void* user) { delete static_cast<Bytes*>(user); };
        result.user = raw;
        return result;
    }

    int w = 0, h = 0, comp = 0;
    std::unique_ptr<unsigned char, decltype(&stbi_image_free)> decoded(
        stbi_load_from_memory(data, static_cast<int>(byte_count), &w, &h, &comp, 4),
        stbi_image_free);
    if (!decoded || w != src_w || h != src_h) {
        result.error = "could not decode texture";
        return result;
    }
    if (dst_w != src_w || dst_h != src_h) {
        auto scaled = downsample_box(decoded.get(), src_w, src_h, dst_w, dst_h, srgb);
        auto* raw = scaled.release();
        result.pixels = raw->data();
        result.byte_size = raw->size();
        result.deleter = [](void*, std::size_t, void* user) { delete static_cast<Bytes*>(user); };
        result.user = raw;
        return result;
    }
    // Zero-copy upload straight from stb_image buffer.
    unsigned char* raw = decoded.release();
    result.pixels = raw;
    result.byte_size = static_cast<std::size_t>(dst_w) * dst_h * 4;
    result.deleter = [](void* buffer, std::size_t, void*) { stbi_image_free(buffer); };
    result.user = nullptr;
    return result;
}

class DecodePool {
public:
    explicit DecodePool(unsigned threads) {
        const unsigned n = std::clamp(threads, 1u, 8u);
        workers_.reserve(n);
        for (unsigned i = 0; i < n; ++i) {
            workers_.emplace_back([this] {
                for (;;) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(mu_);
                        cv_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
                        if (stop_ && tasks_.empty()) return;
                        task = std::move(tasks_.front());
                        tasks_.pop_front();
                    }
                    task();
                }
            });
        }
    }

    ~DecodePool() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& w : workers_) if (w.joinable()) w.join();
    }

    template <class Fn>
    std::future<DecodedImage> submit(Fn&& fn) {
        auto task = std::make_shared<std::packaged_task<DecodedImage()>>(std::forward<Fn>(fn));
        auto fut = task->get_future();
        {
            std::lock_guard<std::mutex> lock(mu_);
            tasks_.emplace_back([task]() { (*task)(); });
        }
        cv_.notify_one();
        return fut;
    }

private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> tasks_;
    std::vector<std::thread> workers_;
    bool stop_ = false;
};

class BoundedTextureProvider final : public gltf::TextureProvider {
public:
    BoundedTextureProvider(f::Engine& engine, std::uint32_t max_edge)
        : engine_(engine), max_edge_(max_edge) {
        // Warm LUTs once on main thread before spawning worker tasks.
        (void)srgb_to_linear_lut();
        (void)linear_to_srgb_lut();
    }

    ~BoundedTextureProvider() override {
        cancelDecoding();
    }

    Texture* pushTexture(const std::uint8_t* data, std::size_t byte_count,
                         const char* mime, TextureFlags flags) override {
        if (pending_.empty() && ready_.empty()) pop_error_ = nullptr;
        if (!data || byte_count == 0 || byte_count > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            error_ = "invalid texture buffer size";
            return nullptr;
        }
        const std::string_view type = mime ? std::string_view(mime) : std::string_view{};
        int width = 0, height = 0, components = 0;
        const bool is_webp = (type == "image/webp") ||
            (byte_count >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0);
        if (is_webp) {
            if (!WebPGetInfo(data, byte_count, &width, &height)) {
                error_ = "invalid WebP texture header";
                return nullptr;
            }
        } else if (!stbi_info_from_memory(data, static_cast<int>(byte_count), &width, &height, &components)) {
            error_ = "unsupported texture encoding";
            return nullptr;
        }
        if (width <= 0 || height <= 0 || width > kMaxInputEdge || height > kMaxInputEdge ||
            static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > kMaxInputPixels) {
            error_ = "unsupported texture dimensions";
            return nullptr;
        }

        const bool srgb = (static_cast<std::uint64_t>(flags) & static_cast<std::uint64_t>(TextureFlags::sRGB)) != 0;
        int dst_w = width;
        int dst_h = height;
        const int longest = std::max(width, height);
        if (max_edge_ > 0 && longest > static_cast<int>(max_edge_)) {
            dst_w = std::max(1, static_cast<int>(static_cast<std::int64_t>(width) * max_edge_ / longest));
            dst_h = std::max(1, static_cast<int>(static_cast<std::int64_t>(height) * max_edge_ / longest));
        }

        using Usage = f::Texture::Usage;
        const auto usage = static_cast<Usage>(
            static_cast<std::uint16_t>(Usage::DEFAULT) | static_cast<std::uint16_t>(Usage::GEN_MIPMAPPABLE));
        auto* texture = f::Texture::Builder()
            .width(static_cast<std::uint32_t>(dst_w))
            .height(static_cast<std::uint32_t>(dst_h))
            .levels(0xff)
            .format(srgb ? f::Texture::InternalFormat::SRGB8_A8 : f::Texture::InternalFormat::RGBA8)
            .usage(usage)
            .build(engine_);
        if (!texture) {
            error_ = "could not allocate Filament texture";
            return nullptr;
        }

        if (!pool_) {
            const unsigned hc = std::thread::hardware_concurrency();
            pool_ = std::make_unique<DecodePool>(hc > 1 ? std::min(hc, 8u) : 2u);
        }
        PendingJob job;
        job.texture = texture;
        job.dst_w = dst_w;
        job.dst_h = dst_h;
        job.future = pool_->submit([data, byte_count, is_webp, srgb, width, height, dst_w, dst_h]() {
            return decode_texture_worker(data, byte_count, is_webp, srgb, width, height, dst_w, dst_h);
        });
        pending_.push_back(std::move(job));
        ++pushed_;
        error_ = nullptr;
        return texture;
    }

    Texture* popTexture() override {
        if (ready_.empty()) return nullptr;
        auto* texture = ready_.front();
        ready_.pop_front();
        ++popped_;
        return texture;
    }

    void updateQueue() override {
        while (!pending_.empty()) {
            auto& job = pending_.front();
            if (job.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                break;
            }
            finalize_job(std::move(job));
            pending_.pop_front();
        }
    }

    void waitForCompletion() override {
        while (!pending_.empty()) {
            finalize_job(std::move(pending_.front()));
            pending_.pop_front();
        }
    }

    void cancelDecoding() override {
        while (!pending_.empty()) {
            auto job = std::move(pending_.front());
            pending_.pop_front();
            if (job.future.valid()) {
                auto decoded = job.future.get();
                if (decoded.pixels && decoded.deleter) {
                    decoded.deleter(decoded.pixels, decoded.byte_size, decoded.user);
                }
            }
        }
    }

    const char* getPushMessage() const override { return error_; }
    const char* getPopMessage() const override { return pop_error_; }
    std::size_t getPushedCount() const override { return pushed_; }
    std::size_t getPoppedCount() const override { return popped_; }
    std::size_t getDecodedCount() const override { return decoded_; }

private:
    struct PendingJob {
        Texture* texture = nullptr;
        int dst_w = 0;
        int dst_h = 0;
        std::future<DecodedImage> future;
    };

    void finalize_job(PendingJob job) {
        DecodedImage decoded = job.future.get();
        if (decoded.error || !decoded.pixels) {
            pop_error_ = decoded.error ? decoded.error : "texture decode failed";
        } else {
            f::Texture::PixelBufferDescriptor buffer(
                decoded.pixels, decoded.byte_size,
                f::Texture::Format::RGBA, f::Texture::Type::UBYTE,
                decoded.deleter, decoded.user);
            job.texture->setImage(engine_, 0, std::move(buffer));
            if (job.dst_w > 1 || job.dst_h > 1) {
                job.texture->generateMipmaps(engine_);
            }
        }
        ready_.push_back(job.texture);
        ++decoded_;
    }

    f::Engine& engine_;
    std::uint32_t max_edge_;
    std::unique_ptr<DecodePool> pool_;
    std::deque<PendingJob> pending_;
    std::deque<Texture*> ready_;
    std::size_t pushed_ = 0, popped_ = 0, decoded_ = 0;
    const char* error_ = nullptr;
    const char* pop_error_ = nullptr;
};

} // namespace

std::unique_ptr<gltf::TextureProvider> create_bounded_texture_provider(
    f::Engine& engine, std::uint32_t max_edge) {
    return std::make_unique<BoundedTextureProvider>(engine, max_edge);
}

} // namespace frame3d::detail
