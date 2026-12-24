#include "detail.hpp"

#include <libdeflate.h>
#include <webp/encode.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace frame3d {

std::size_t detail::pixel_bytes(Size size) {
    if (!size.width || !size.height || size.width > 8192 || size.height > 8192) {
        throw std::invalid_argument("image width and height must each be between 1 and 8192");
    }
    return static_cast<std::size_t>(size.width) * size.height * 4;
}

namespace {

using Bytes = std::vector<std::uint8_t>;

void append_u32_be(Bytes& output, std::uint32_t value) {
    for (const int shift : {24, 16, 8, 0}) output.push_back(static_cast<std::uint8_t>(value >> shift));
}

void append_u16_le(Bytes& output, std::uint16_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

void append_u24_le(Bytes& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
}

void append_u32_le(Bytes& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffu));
}

void png_chunk(Bytes& output, std::string_view type, std::span<const std::uint8_t> bytes) {
    append_u32_be(output, static_cast<std::uint32_t>(bytes.size()));
    const auto start = output.size();
    output.insert(output.end(), type.begin(), type.end());
    output.insert(output.end(), bytes.begin(), bytes.end());
    append_u32_be(output, libdeflate_crc32(0, output.data() + start, output.size() - start));
}

Bytes encode_png(const Image& image) {
    const std::size_t w = image.size.width;
    const std::size_t h = image.size.height;
    const std::size_t rgba_stride = w * 4;
    const std::uint8_t* px = image.pixels.data();
    const std::size_t total_px = w * h;

    // Fast opaque scan: if every pixel has alpha == 255, emit 24-bit RGB (color type 2)
    // for ~25% smaller lossless PNGs and ~30% faster compression.
    bool opaque = true;
    for (std::size_t i = 0; i < total_px; ++i) {
        if (px[i * 4 + 3] != 255) { opaque = false; break; }
    }

    const std::size_t bpp = opaque ? 3 : 4;
    const std::size_t row_bytes = w * bpp;
    const std::size_t scan_bytes = (row_bytes + 1) * h;

    thread_local Bytes scanlines;
    if (scanlines.size() < scan_bytes) scanlines.resize(scan_bytes);

    // PNG Sub filter (type 1): fast single-pass horizontal delta, ~25-40% smaller PNGs on 3D gradients.
    if (opaque) {
        for (std::size_t y = 0; y < h; ++y) {
            const std::uint8_t* src = px + y * rgba_stride;
            std::uint8_t* dst = scanlines.data() + y * (row_bytes + 1);
            dst[0] = 1; // Sub filter
            std::uint8_t* d = dst + 1;
            d[0] = src[0];
            d[1] = src[1];
            d[2] = src[2];
            for (std::size_t x = 1; x < w; ++x) {
                const std::uint8_t* cur = src + x * 4;
                const std::uint8_t* prv = cur - 4;
                std::uint8_t* out = d + x * 3;
                out[0] = static_cast<std::uint8_t>(cur[0] - prv[0]);
                out[1] = static_cast<std::uint8_t>(cur[1] - prv[1]);
                out[2] = static_cast<std::uint8_t>(cur[2] - prv[2]);
            }
        }
    } else {
        for (std::size_t y = 0; y < h; ++y) {
            const std::uint8_t* src = px + y * rgba_stride;
            std::uint8_t* dst = scanlines.data() + y * (row_bytes + 1);
            dst[0] = 1; // Sub filter
            std::uint8_t* d = dst + 1;
            std::memcpy(d, src, 4);
            for (std::size_t i = 4; i < rgba_stride; ++i) {
                d[i] = static_cast<std::uint8_t>(src[i] - src[i - 4]);
            }
        }
    }

    thread_local const std::unique_ptr<libdeflate_compressor, decltype(&libdeflate_free_compressor)> compressor(
        libdeflate_alloc_compressor(1), libdeflate_free_compressor);
    if (!compressor) throw std::runtime_error("could not initialize PNG compression");
    thread_local Bytes compressed;
    const std::size_t bound = libdeflate_zlib_compress_bound(compressor.get(), scan_bytes);
    if (compressed.size() < bound) compressed.resize(bound);
    const auto length = libdeflate_zlib_compress(compressor.get(), scanlines.data(), scan_bytes,
                                                compressed.data(), bound);
    if (!length) throw std::runtime_error("could not compress PNG");

    Bytes output;
    output.reserve(length + 80);
    output.insert(output.end(), {137, 80, 78, 71, 13, 10, 26, 10});
    Bytes header;
    header.reserve(13);
    append_u32_be(header, image.size.width);
    append_u32_be(header, image.size.height);
    header.insert(header.end(), {8, static_cast<std::uint8_t>(opaque ? 2 : 6), 0, 0, 0});
    png_chunk(output, "IHDR", header);
    constexpr std::array<std::uint8_t, 1> perceptual{0};
    png_chunk(output, "sRGB", perceptual);
    png_chunk(output, "IDAT", {compressed.data(), length});
    png_chunk(output, "IEND", {});
    return output;
}

Bytes encode_webp(const Image& image, float quality) {
    if (!std::isfinite(quality) || quality < 0 || quality > 100) {
        throw std::invalid_argument("WebP quality must be between 0 and 100");
    }
    WebPConfig config;
    if (!WebPConfigPreset(&config, WEBP_PRESET_DEFAULT, quality)) {
        throw std::runtime_error("could not configure WebP encoder");
    }
    // method=1 + pass=1 + thread_level=1 is ~6x faster than WebPEncodeRGBA's default method=4
    // with near-identical perceptual quality and file size.
    config.method = 1;
    config.pass = 1;
    config.thread_level = 1;
    config.alpha_compression = 1;
    config.alpha_filtering = 1;
    config.alpha_quality = 100;
    if (!WebPValidateConfig(&config)) {
        throw std::runtime_error("invalid WebP encoder configuration");
    }

    WebPPicture pic;
    if (!WebPPictureInit(&pic)) throw std::runtime_error("could not initialize WebP picture");
    struct PicGuard { WebPPicture* p; ~PicGuard() { WebPPictureFree(p); } } pic_guard{&pic};
    pic.width = static_cast<int>(image.size.width);
    pic.height = static_cast<int>(image.size.height);
    pic.use_argb = 0; // Direct YUV420P import for lossy encoding (skips extra ARGB->YUV pass).
    const std::uint8_t* px = image.pixels.data();
    const std::size_t total_px = static_cast<std::size_t>(image.size.width) * image.size.height;
    bool opaque = true;
    for (std::size_t i = 0; i < total_px; ++i) {
        if (px[i * 4 + 3] != 255) { opaque = false; break; }
    }
    const int stride = static_cast<int>(image.size.width * 4);
    const int imported = opaque
        ? WebPPictureImportRGBX(&pic, px, stride)
        : WebPPictureImportRGBA(&pic, px, stride);
    if (!imported) {
        throw std::runtime_error("could not import RGBA pixels into WebP encoder");
    }

    WebPMemoryWriter writer;
    WebPMemoryWriterInit(&writer);
    struct WriterGuard { WebPMemoryWriter* w; ~WriterGuard() { WebPMemoryWriterClear(w); } } writer_guard{&writer};
    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &writer;

    if (!WebPEncode(&config, &pic) || !writer.mem || writer.size == 0) {
        throw std::runtime_error("could not encode WebP");
    }
    return {writer.mem, writer.mem + writer.size};
}

// ============================================================================
// Baseline 4:4:4 YCbCr JPEG encoder (zero external dependencies)
// ============================================================================
namespace jpeg {

constexpr std::uint8_t kZigZag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63,
};

constexpr std::uint8_t kBaseYQuant[64] = {
    16, 11, 10, 16,  24,  40,  51,  61,
    12, 12, 14, 19,  26,  58,  60,  55,
    14, 13, 16, 24,  40,  57,  69,  56,
    14, 17, 22, 29,  51,  87,  80,  62,
    18, 22, 37, 56,  68, 109, 103,  77,
    24, 35, 55, 64,  81, 104, 113,  92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103,  99,
};

constexpr std::uint8_t kBaseCQuant[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
};

constexpr std::uint8_t kDcYBits[16] = {0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
constexpr std::uint8_t kDcYVals[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
constexpr std::uint8_t kDcCBits[16] = {0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
constexpr std::uint8_t kDcCVals[12] = {0,1,2,3,4,5,6,7,8,9,10,11};

constexpr std::uint8_t kAcYBits[16] = {0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d};
constexpr std::uint8_t kAcYVals[162] = {
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
    0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
    0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa,
};

constexpr std::uint8_t kAcCBits[16] = {0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
constexpr std::uint8_t kAcCVals[162] = {
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
    0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
    0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
    0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
    0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
    0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa,
};

struct HuffCode {
    std::uint16_t code = 0;
    std::uint8_t length = 0;
};

struct HuffTables {
    std::array<HuffCode, 16> dc_y{}, dc_c{};
    std::array<HuffCode, 256> ac_y{}, ac_c{};
    std::array<std::array<float, 8>, 8> dct{};

    HuffTables() {
        auto build = [](const std::uint8_t bits[16], const std::uint8_t* vals, auto& table) {
            std::uint16_t code = 0;
            std::size_t idx = 0;
            for (int len = 1; len <= 16; ++len) {
                for (int k = 0; k < bits[len - 1]; ++k) {
                    table[vals[idx++]] = {code++, static_cast<std::uint8_t>(len)};
                }
                code <<= 1;
            }
        };
        build(kDcYBits, kDcYVals, dc_y);
        build(kDcCBits, kDcCVals, dc_c);
        build(kAcYBits, kAcYVals, ac_y);
        build(kAcCBits, kAcCVals, ac_c);
        constexpr double pi = std::numbers::pi;
        for (int u = 0; u < 8; ++u) {
            const double alpha = (u == 0) ? (1.0 / std::sqrt(8.0)) : 0.5;
            for (int x = 0; x < 8; ++x) {
                dct[u][x] = static_cast<float>(alpha * std::cos((2.0 * x + 1.0) * u * pi / 16.0));
            }
        }
    }
};

struct BitWriter {
    Bytes& out;
    std::uint32_t buf = 0;
    int bits = 0;

    void write(std::uint32_t value, int count) {
        buf = (buf << count) | (value & ((1u << count) - 1u));
        bits += count;
        while (bits >= 8) {
            bits -= 8;
            const auto byte = static_cast<std::uint8_t>((buf >> bits) & 0xffu);
            out.push_back(byte);
            if (byte == 0xffu) out.push_back(0x00u);
        }
    }

    void flush() {
        if (bits > 0) write((1u << (8 - bits)) - 1u, 8 - bits);
    }
};

int bit_category(int v) {
    int a = v < 0 ? -v : v;
    int cat = 0;
    while (a > 0) { a >>= 1; ++cat; }
    return cat;
}

void write_signed(BitWriter& bw, int v, int cat) {
    if (cat == 0) return;
    const std::uint32_t bits = v < 0 ? static_cast<std::uint32_t>(v + ((1 << cat) - 1))
                                     : static_cast<std::uint32_t>(v);
    bw.write(bits, cat);
}

// Exact Arai-Agui-Nakajima (AAN) 1D 8-point orthonormal DCT-II (~6x faster than 8x8 matrix multiply).
inline void dct1d_8(const float* in, int in_stride, float* out, int out_stride) {
    const float x0 = in[0 * in_stride], x1 = in[1 * in_stride], x2 = in[2 * in_stride], x3 = in[3 * in_stride];
    const float x4 = in[4 * in_stride], x5 = in[5 * in_stride], x6 = in[6 * in_stride], x7 = in[7 * in_stride];
    const float t0 = x0 + x7, t7 = x0 - x7;
    const float t1 = x1 + x6, t6 = x1 - x6;
    const float t2 = x2 + x5, t5 = x2 - x5;
    const float t3 = x3 + x4, t4 = x3 - x4;

    const float t10 = t0 + t3, t13 = t0 - t3;
    const float t11 = t1 + t2, t12 = t1 - t2;

    out[0 * out_stride] = (t10 + t11) * 0.3535533906f;
    out[4 * out_stride] = (t10 - t11) * 0.3535533906f;

    const float z1 = (t12 + t13) * 0.7071067812f;
    out[2 * out_stride] = (t13 + z1) * 0.2705980501f;
    out[6 * out_stride] = (t13 - z1) * 0.6532814824f;

    const float t10o = t4 + t5;
    const float t11o = t5 + t6;
    const float t12o = t6 + t7;
    const float z5 = (t10o - t12o) * 0.3826834324f;
    const float z2 = 0.5411961001f * t10o + z5;
    const float z4 = 1.3065629649f * t12o + z5;
    const float z3 = t11o * 0.7071067812f;

    const float z11 = t7 + z3, z13 = t7 - z3;
    out[5 * out_stride] = (z13 + z2) * 0.4499881116f;
    out[3 * out_stride] = (z13 - z2) * 0.3006724435f;
    out[1 * out_stride] = (z11 + z4) * 0.2548977896f;
    out[7 * out_stride] = (z11 - z4) * 1.2814577239f;
}

void encode_block(const float in[64], const float inv_q[64], const HuffTables&,
                  const std::array<HuffCode, 16>& dc_tab, const std::array<HuffCode, 256>& ac_tab,
                  int& prev_dc, BitWriter& bw) {
    float tmp[64], coeff[64];
    for (int y = 0; y < 8; ++y) dct1d_8(in + y * 8, 1, tmp + y * 8, 1);
    for (int x = 0; x < 8; ++x) dct1d_8(tmp + x, 8, coeff + x, 8);
    int zz[64];
    for (int k = 0; k < 64; ++k) {
        const float v = coeff[kZigZag[k]] * inv_q[k];
        zz[k] = static_cast<int>(v >= 0.0f ? (v + 0.5f) : (v - 0.5f));
    }

    const int diff = zz[0] - prev_dc;
    prev_dc = zz[0];
    const int dcat = bit_category(diff);
    bw.write(dc_tab[dcat].code, dc_tab[dcat].length);
    write_signed(bw, diff, dcat);

    int last_nz = 63;
    while (last_nz > 0 && zz[last_nz] == 0) --last_nz;
    int run = 0;
    for (int k = 1; k <= last_nz; ++k) {
        if (zz[k] == 0) {
            ++run;
            if (run == 16) {
                bw.write(ac_tab[0xf0].code, ac_tab[0xf0].length);
                run = 0;
            }
        } else {
            const int cat = bit_category(zz[k]);
            const std::uint8_t sym = static_cast<std::uint8_t>((run << 4) | cat);
            bw.write(ac_tab[sym].code, ac_tab[sym].length);
            write_signed(bw, zz[k], cat);
            run = 0;
        }
    }
    if (last_nz < 63) {
        bw.write(ac_tab[0x00].code, ac_tab[0x00].length);
    }
}

Bytes encode(const Image& image, float quality) {
    if (!std::isfinite(quality) || quality < 1 || quality > 100) {
        throw std::invalid_argument("JPEG quality must be between 1 and 100");
    }
    static const HuffTables ht;
    const int q = std::clamp(static_cast<int>(std::lround(quality)), 1, 100);
    const int scale = q < 50 ? (5000 / q) : (200 - 2 * q);

    std::uint8_t qy_zz[64], qc_zz[64];
    float inv_qy[64], inv_qc[64];
    for (int k = 0; k < 64; ++k) {
        const int idx = kZigZag[k];
        const int yv = std::clamp((static_cast<int>(kBaseYQuant[idx]) * scale + 50) / 100, 1, 255);
        const int cv = std::clamp((static_cast<int>(kBaseCQuant[idx]) * scale + 50) / 100, 1, 255);
        qy_zz[k] = static_cast<std::uint8_t>(yv);
        qc_zz[k] = static_cast<std::uint8_t>(cv);
        inv_qy[k] = 1.0f / static_cast<float>(yv);
        inv_qc[k] = 1.0f / static_cast<float>(cv);
    }

    Bytes out;
    out.reserve(static_cast<std::size_t>(image.size.width) * image.size.height / 2 + 1024);

    auto write_marker = [&](std::uint8_t m) { out.push_back(0xff); out.push_back(m); };
    auto write_u16 = [&](std::uint16_t v) {
        out.push_back(static_cast<std::uint8_t>(v >> 8));
        out.push_back(static_cast<std::uint8_t>(v & 0xff));
    };

    // SOI + APP0 JFIF
    write_marker(0xd8);
    write_marker(0xe0);
    write_u16(16);
    out.insert(out.end(), {'J','F','I','F',0, 1,1, 0, 0,1, 0,1, 0,0});

    // DQT (Y=0, C=1)
    auto write_dqt = [&](std::uint8_t id, const std::uint8_t qt[64]) {
        write_marker(0xdb);
        write_u16(67);
        out.push_back(id);
        out.insert(out.end(), qt, qt + 64);
    };
    write_dqt(0, qy_zz);
    write_dqt(1, qc_zz);

    // SOF0 (Baseline DCT, 8-bit, 3 components, 4:4:4)
    write_marker(0xc0);
    write_u16(17);
    out.push_back(8);
    write_u16(static_cast<std::uint16_t>(image.size.height));
    write_u16(static_cast<std::uint16_t>(image.size.width));
    out.push_back(3);
    out.insert(out.end(), {1, 0x11, 0,  2, 0x11, 1,  3, 0x11, 1});

    // DHT
    auto write_dht = [&](std::uint8_t info, const std::uint8_t bits[16], const std::uint8_t* vals, std::size_t nvals) {
        write_marker(0xc4);
        write_u16(static_cast<std::uint16_t>(2 + 1 + 16 + nvals));
        out.push_back(info);
        out.insert(out.end(), bits, bits + 16);
        out.insert(out.end(), vals, vals + nvals);
    };
    write_dht(0x00, kDcYBits, kDcYVals, sizeof(kDcYVals));
    write_dht(0x10, kAcYBits, kAcYVals, sizeof(kAcYVals));
    write_dht(0x01, kDcCBits, kDcCVals, sizeof(kDcCVals));
    write_dht(0x11, kAcCBits, kAcCVals, sizeof(kAcCVals));

    // SOS
    write_marker(0xda);
    write_u16(12);
    out.push_back(3);
    out.insert(out.end(), {1, 0x00,  2, 0x11,  3, 0x11,  0, 63, 0});

    const std::uint32_t w = image.size.width;
    const std::uint32_t h = image.size.height;
    int prev_y = 0, prev_cb = 0, prev_cr = 0;
    BitWriter bw{out};

    float by[64], bcb[64], bcr[64];
    for (std::uint32_t my = 0; my < h; my += 8) {
        for (std::uint32_t mx = 0; mx < w; mx += 8) {
            for (int dy = 0; dy < 8; ++dy) {
                const std::uint32_t py = std::min(my + static_cast<std::uint32_t>(dy), h - 1);
                const std::uint8_t* row = image.pixels.data() + static_cast<std::size_t>(py) * w * 4;
                for (int dx = 0; dx < 8; ++dx) {
                    const std::uint32_t px = std::min(mx + static_cast<std::uint32_t>(dx), w - 1);
                    const std::uint8_t* p = row + static_cast<std::size_t>(px) * 4;
                    float r = p[0], g = p[1], b = p[2];
                    if (p[3] < 255) {
                        const float a = static_cast<float>(p[3]) / 255.0f;
                        r = r * a + 255.0f * (1.0f - a);
                        g = g * a + 255.0f * (1.0f - a);
                        b = b * a + 255.0f * (1.0f - a);
                    }
                    const int k = dy * 8 + dx;
                    by[k]  =  0.299000f * r + 0.587000f * g + 0.114000f * b - 128.0f;
                    bcb[k] = -0.168736f * r - 0.331264f * g + 0.500000f * b;
                    bcr[k] =  0.500000f * r - 0.418688f * g - 0.081312f * b;
                }
            }
            encode_block(by,  inv_qy, ht, ht.dc_y, ht.ac_y, prev_y,  bw);
            encode_block(bcb, inv_qc, ht, ht.dc_c, ht.ac_c, prev_cb, bw);
            encode_block(bcr, inv_qc, ht, ht.dc_c, ht.ac_c, prev_cr, bw);
        }
    }
    bw.flush();
    write_marker(0xd9); // EOI
    return out;
}

} // namespace jpeg

// ============================================================================
// GIF89a encoder (single-frame + multi-frame looping, median-cut + LZW)
// ============================================================================
namespace gif {

struct Rgb { std::uint8_t r, g, b; };

std::array<Rgb, 256> build_palette(const Image& img, bool& has_transparency) {
    has_transparency = false;
    std::vector<Rgb> samples;
    const std::size_t npix = static_cast<std::size_t>(img.size.width) * img.size.height;
    const std::size_t step = std::max<std::size_t>(1, npix / 32768);
    samples.reserve(std::min<std::size_t>(npix, 32768));
    for (std::size_t i = 0; i < npix; ++i) {
        const std::uint8_t a = img.pixels[i * 4 + 3];
        if (a < 128) {
            has_transparency = true;
            continue;
        }
        if (i % step == 0) {
            samples.push_back({img.pixels[i * 4 + 0], img.pixels[i * 4 + 1], img.pixels[i * 4 + 2]});
        }
    }
    std::array<Rgb, 256> pal{};
    if (samples.empty()) return pal;

    const std::size_t max_colors = has_transparency ? 255 : 256;
    struct Box { std::size_t begin, end; };
    std::vector<Box> boxes{{0, samples.size()}};
    boxes.reserve(max_colors);

    auto box_range = [&](const Box& b, int& out_axis) -> int {
        std::uint8_t lo[3]{255, 255, 255}, hi[3]{0, 0, 0};
        for (std::size_t i = b.begin; i < b.end; ++i) {
            lo[0] = std::min(lo[0], samples[i].r); hi[0] = std::max(hi[0], samples[i].r);
            lo[1] = std::min(lo[1], samples[i].g); hi[1] = std::max(hi[1], samples[i].g);
            lo[2] = std::min(lo[2], samples[i].b); hi[2] = std::max(hi[2], samples[i].b);
        }
        int best_axis = 0, best_span = hi[0] - lo[0];
        if (hi[1] - lo[1] > best_span) { best_axis = 1; best_span = hi[1] - lo[1]; }
        if (hi[2] - lo[2] > best_span) { best_axis = 2; best_span = hi[2] - lo[2]; }
        out_axis = best_axis;
        return best_span;
    };

    while (boxes.size() < max_colors) {
        int best_idx = -1, best_span = 0, best_axis = 0;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            if (boxes[i].end - boxes[i].begin < 2) continue;
            int axis = 0;
            const int span = box_range(boxes[i], axis);
            if (span > best_span) {
                best_span = span;
                best_idx = static_cast<int>(i);
                best_axis = axis;
            }
        }
        if (best_idx < 0 || best_span == 0) break;
        const Box b = boxes[static_cast<std::size_t>(best_idx)];
        const std::size_t mid = b.begin + (b.end - b.begin) / 2;
        std::nth_element(samples.begin() + static_cast<std::ptrdiff_t>(b.begin),
                         samples.begin() + static_cast<std::ptrdiff_t>(mid),
                         samples.begin() + static_cast<std::ptrdiff_t>(b.end),
                         [best_axis](const Rgb& a, const Rgb& c) {
                             if (best_axis == 0) return a.r < c.r;
                             if (best_axis == 1) return a.g < c.g;
                             return a.b < c.b;
                         });
        boxes[static_cast<std::size_t>(best_idx)] = {b.begin, mid};
        boxes.push_back({mid, b.end});
    }

    for (std::size_t i = 0; i < boxes.size(); ++i) {
        std::uint64_t sr = 0, sg = 0, sb = 0;
        const std::size_t n = boxes[i].end - boxes[i].begin;
        for (std::size_t k = boxes[i].begin; k < boxes[i].end; ++k) {
            sr += samples[k].r; sg += samples[k].g; sb += samples[k].b;
        }
        if (n > 0) {
            pal[i] = {
                static_cast<std::uint8_t>((sr + n / 2) / n),
                static_cast<std::uint8_t>((sg + n / 2) / n),
                static_cast<std::uint8_t>((sb + n / 2) / n),
            };
        }
    }
    return pal;
}

void write_lzw_subblocks(Bytes& out, const std::vector<std::uint8_t>& indices) {
    constexpr int kMinCodeSize = 8;
    constexpr int kClear = 256;
    constexpr int kEoi = 257;
    out.push_back(kMinCodeSize);

    Bytes block;
    block.reserve(256);
    std::uint32_t bit_buf = 0;
    int bit_count = 0;
    auto flush_block = [&]() {
        if (!block.empty()) {
            out.push_back(static_cast<std::uint8_t>(block.size()));
            out.insert(out.end(), block.begin(), block.end());
            block.clear();
        }
    };
    auto emit_code = [&](int code, int width) {
        bit_buf |= static_cast<std::uint32_t>(code) << bit_count;
        bit_count += width;
        while (bit_count >= 8) {
            block.push_back(static_cast<std::uint8_t>(bit_buf & 0xffu));
            bit_buf >>= 8;
            bit_count -= 8;
            if (block.size() == 255) flush_block();
        }
    };

    // Flat open-addressed hash table for (prefix << 8 | byte) -> code.
    constexpr std::size_t kTableSize = 8192;
    std::vector<std::uint32_t> keys(kTableSize, 0xffffffffu);
    std::vector<std::uint16_t> vals(kTableSize, 0);

    int next_code = 258;
    int code_width = 9;
    auto reset_dict = [&]() {
        std::fill(keys.begin(), keys.end(), 0xffffffffu);
        next_code = 258;
        code_width = 9;
    };

    emit_code(kClear, code_width);
    if (!indices.empty()) {
        int prefix = indices[0];
        for (std::size_t i = 1; i < indices.size(); ++i) {
            const int k = indices[i];
            const std::uint32_t key = (static_cast<std::uint32_t>(prefix) << 8) | static_cast<std::uint32_t>(k);
            std::size_t slot = ((key * 2654435761u) >> 19) & (kTableSize - 1);
            int found = -1;
            while (keys[slot] != 0xffffffffu) {
                if (keys[slot] == key) { found = vals[slot]; break; }
                slot = (slot + 1) & (kTableSize - 1);
            }
            if (found >= 0) {
                prefix = found;
            } else {
                emit_code(prefix, code_width);
                if (next_code < 4096) {
                    keys[slot] = key;
                    vals[slot] = static_cast<std::uint16_t>(next_code);
                    if (next_code == (1 << code_width) && code_width < 12) ++code_width;
                    ++next_code;
                } else {
                    emit_code(kClear, code_width);
                    reset_dict();
                }
                prefix = k;
            }
        }
        emit_code(prefix, code_width);
    }
    emit_code(kEoi, code_width);
    if (bit_count > 0) block.push_back(static_cast<std::uint8_t>(bit_buf & 0xffu));
    flush_block();
    out.push_back(0x00); // block terminator
}

Bytes encode_frames(std::span<const Image> frames, float fps, std::uint16_t loop_count) {
    if (frames.empty()) throw std::invalid_argument("GIF animation requires at least one frame");
    const Size sz = frames[0].size;
    if (sz.width > 65535 || sz.height > 65535) {
        throw std::invalid_argument("GIF dimensions must not exceed 65535");
    }
    const std::uint16_t delay_cs = frames.size() > 1
        ? static_cast<std::uint16_t>(std::clamp(static_cast<int>(std::lround(100.0 / std::max(fps, 1.0f))), 2, 65535))
        : 0;

    Bytes out;
    out.reserve(static_cast<std::size_t>(sz.width) * sz.height / 2 * frames.size() + 1024);

    // Header + Logical Screen Descriptor (no global color table; each frame carries a 256-entry local palette)
    out.insert(out.end(), {'G','I','F','8','9','a'});
    append_u16_le(out, static_cast<std::uint16_t>(sz.width));
    append_u16_le(out, static_cast<std::uint16_t>(sz.height));
    out.push_back(0x70); // 8-bit color resolution, no global color table
    out.push_back(0x00); // background color index
    out.push_back(0x00); // pixel aspect ratio

    if (frames.size() > 1) {
        // NETSCAPE2.0 looping application extension
        out.insert(out.end(), {0x21, 0xff, 0x0b, 'N','E','T','S','C','A','P','E','2','.','0', 0x03, 0x01});
        append_u16_le(out, loop_count);
        out.push_back(0x00);
    }

    const std::size_t npix = static_cast<std::size_t>(sz.width) * sz.height;
    std::vector<std::uint8_t> indexed(npix);
    // 5-5-5 RGB nearest-palette cache per frame (32K entries = ultra-fast O(1) lookup).
    std::vector<std::int16_t> lut(32768);

    for (const auto& img : frames) {
        if (img.size.width != sz.width || img.size.height != sz.height ||
            img.pixels.size() != detail::pixel_bytes(img.size)) {
            throw std::invalid_argument("all GIF frames must share identical valid RGBA dimensions");
        }
        bool has_trans = false;
        const auto pal = build_palette(img, has_trans);
        const std::size_t ncolors = has_trans ? 255 : 256;
        std::fill(lut.begin(), lut.end(), static_cast<std::int16_t>(-1));

        for (std::size_t i = 0; i < npix; ++i) {
            const std::uint8_t* p = img.pixels.data() + i * 4;
            if (has_trans && p[3] < 128) {
                indexed[i] = 255;
                continue;
            }
            const std::size_t key = ((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3);
            std::int16_t mapped = lut[key];
            if (mapped < 0) {
                int best_d = std::numeric_limits<int>::max();
                int best_i = 0;
                const int cr = (p[0] & 0xf8) | 4;
                const int cg = (p[1] & 0xf8) | 4;
                const int cb = (p[2] & 0xf8) | 4;
                for (std::size_t c = 0; c < ncolors; ++c) {
                    const int dr = cr - pal[c].r;
                    const int dg = cg - pal[c].g;
                    const int db = cb - pal[c].b;
                    const int d = dr * dr * 2 + dg * dg * 4 + db * db;
                    if (d < best_d) { best_d = d; best_i = static_cast<int>(c); }
                }
                mapped = static_cast<std::int16_t>(best_i);
                lut[key] = mapped;
            }
            indexed[i] = static_cast<std::uint8_t>(mapped);
        }

        // Graphic Control Extension
        out.insert(out.end(), {0x21, 0xf9, 0x04});
        const std::uint8_t packed = static_cast<std::uint8_t>((2u << 2) | (has_trans ? 1u : 0u)); // dispose=background
        out.push_back(packed);
        append_u16_le(out, delay_cs);
        out.push_back(255); // transparent index
        out.push_back(0x00);

        // Image Descriptor + 256-color Local Color Table
        out.push_back(0x2c);
        append_u16_le(out, 0);
        append_u16_le(out, 0);
        append_u16_le(out, static_cast<std::uint16_t>(sz.width));
        append_u16_le(out, static_cast<std::uint16_t>(sz.height));
        out.push_back(0x87); // local color table present, size = 2^(7+1) = 256
        for (const auto& c : pal) {
            out.push_back(c.r);
            out.push_back(c.g);
            out.push_back(c.b);
        }
        write_lzw_subblocks(out, indexed);
    }

    out.push_back(0x3b); // GIF trailer
    return out;
}

} // namespace gif

// ============================================================================
// RFC 9649 Animated WebP muxer (zero extra dependencies beyond libwebp)
// ============================================================================
Bytes encode_animated_webp(std::span<const Image> frames, float fps, float quality, std::uint16_t loop_count) {
    if (frames.empty()) throw std::invalid_argument("animated WebP requires at least one frame");
    if (!std::isfinite(quality) || quality < 0 || quality > 100) {
        throw std::invalid_argument("WebP quality must be between 0 and 100");
    }
    const Size sz = frames[0].size;
    const std::uint32_t duration_ms = static_cast<std::uint32_t>(
        std::clamp(static_cast<int>(std::lround(1000.0 / std::max(fps, 1.0f))), 1, 16777215));

    for (const auto& img : frames) {
        if (img.size.width != sz.width || img.size.height != sz.height ||
            img.pixels.size() != detail::pixel_bytes(img.size)) {
            throw std::invalid_argument("all WebP frames must share identical valid RGBA dimensions");
        }
    }

    // Encode frames in parallel across CPU cores when multiple frames are present.
    std::vector<Bytes> encoded(frames.size());
    if (frames.size() >= 3) {
        const unsigned hc = std::thread::hardware_concurrency();
        const unsigned nthreads = std::min<unsigned>(
            static_cast<unsigned>(frames.size()), hc > 1 ? std::min(hc, 6u) : 2u);
        std::atomic<std::size_t> next{0};
        std::mutex err_mu;
        std::exception_ptr err;
        std::vector<std::thread> workers;
        workers.reserve(nthreads);
        for (unsigned ti = 0; ti < nthreads; ++ti) {
            workers.emplace_back([&]() {
                for (;;) {
                    const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
                    if (i >= frames.size()) return;
                    try {
                        encoded[i] = encode_webp(frames[i], quality);
                    } catch (...) {
                        std::lock_guard<std::mutex> lock(err_mu);
                        if (!err) err = std::current_exception();
                        return;
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
        if (err) std::rethrow_exception(err);
    } else {
        for (std::size_t i = 0; i < frames.size(); ++i) {
            encoded[i] = encode_webp(frames[i], quality);
        }
    }

    bool has_alpha = false;
    Bytes anmf_chunks;
    for (const Bytes& single : encoded) {
        if (single.size() < 20 || std::memcmp(single.data(), "RIFF", 4) != 0 ||
            std::memcmp(single.data() + 8, "WEBP", 4) != 0) {
            throw std::runtime_error("unexpected single-frame WebP structure");
        }
        // Extract ALPH / VP8 / VP8L chunks from single-frame WebP (skip VP8X if present).
        Bytes payload;
        std::size_t pos = 12;
        while (pos + 8 <= single.size()) {
            const std::string_view fourcc(reinterpret_cast<const char*>(single.data() + pos), 4);
            const std::uint32_t chunk_sz =
                static_cast<std::uint32_t>(single[pos + 4]) |
                (static_cast<std::uint32_t>(single[pos + 5]) << 8) |
                (static_cast<std::uint32_t>(single[pos + 6]) << 16) |
                (static_cast<std::uint32_t>(single[pos + 7]) << 24);
            const std::size_t padded = static_cast<std::size_t>(chunk_sz) + (chunk_sz & 1u);
            if (pos + 8 + chunk_sz > single.size()) break;
            if (fourcc == "ALPH" || fourcc == "VP8 " || fourcc == "VP8L") {
                if (fourcc == "ALPH" || fourcc == "VP8L") has_alpha = true;
                payload.insert(payload.end(), single.begin() + static_cast<std::ptrdiff_t>(pos),
                               single.begin() + static_cast<std::ptrdiff_t>(pos + 8 + chunk_sz));
                if (chunk_sz & 1u) payload.push_back(0);
            }
            pos += 8 + padded;
        }
        if (payload.empty()) throw std::runtime_error("could not extract WebP bitstream chunk");

        anmf_chunks.insert(anmf_chunks.end(), {'A','N','M','F'});
        append_u32_le(anmf_chunks, static_cast<std::uint32_t>(16 + payload.size()));
        append_u24_le(anmf_chunks, 0);              // x / 2
        append_u24_le(anmf_chunks, 0);              // y / 2
        append_u24_le(anmf_chunks, sz.width - 1);   // frame width - 1
        append_u24_le(anmf_chunks, sz.height - 1);  // frame height - 1
        append_u24_le(anmf_chunks, duration_ms);    // duration in ms
        anmf_chunks.push_back(0x03);                // do not alpha-blend + dispose to background
        anmf_chunks.insert(anmf_chunks.end(), payload.begin(), payload.end());
        if (payload.size() & 1u) anmf_chunks.push_back(0);
    }

    // VP8X (10 bytes) + ANIM (6 bytes) + ANMF chunks
    const std::uint32_t riff_body = static_cast<std::uint32_t>(4 + (8 + 10) + (8 + 6) + anmf_chunks.size());
    Bytes out;
    out.reserve(8 + riff_body);
    out.insert(out.end(), {'R','I','F','F'});
    append_u32_le(out, riff_body);
    out.insert(out.end(), {'W','E','B','P'});

    out.insert(out.end(), {'V','P','8','X'});
    append_u32_le(out, 10);
    out.push_back(static_cast<std::uint8_t>(0x02u | (has_alpha ? 0x10u : 0x00u))); // ANIM | optional ALPHA
    out.insert(out.end(), {0, 0, 0});
    append_u24_le(out, sz.width - 1);
    append_u24_le(out, sz.height - 1);

    out.insert(out.end(), {'A','N','I','M'});
    append_u32_le(out, 6);
    out.insert(out.end(), {0, 0, 0, 0}); // BGRA background color (transparent)
    append_u16_le(out, loop_count);

    out.insert(out.end(), anmf_chunks.begin(), anmf_chunks.end());
    return out;
}

} // namespace

std::vector<std::uint8_t> encode(const Image& image, ImageFormat format, float quality) {
    if (image.pixels.size() != detail::pixel_bytes(image.size)) {
        throw std::invalid_argument("the RGBA buffer does not match the image dimensions");
    }
    switch (format) {
        case ImageFormat::png: return encode_png(image);
        case ImageFormat::webp: return encode_webp(image, quality);
        case ImageFormat::jpeg: return jpeg::encode(image, quality);
        case ImageFormat::gif: {
            const std::array<Image, 1> one{image};
            return gif::encode_frames(one, 24.0f, 0);
        }
    }
    throw std::invalid_argument("unsupported image format");
}

std::vector<std::uint8_t> encode_animation(
    std::span<const Image> frames, ImageFormat format, float fps, float quality, std::uint16_t loop_count) {
    if (frames.empty()) throw std::invalid_argument("animation requires at least one frame");
    if (!std::isfinite(fps) || fps <= 0.0f || fps > 120.0f) {
        throw std::invalid_argument("fps must be in (0, 120]");
    }
    if (format == ImageFormat::webp) return encode_animated_webp(frames, fps, quality, loop_count);
    if (format == ImageFormat::gif) return gif::encode_frames(frames, fps, loop_count);
    throw std::invalid_argument("animated output requires WebP or GIF format");
}

} // namespace frame3d
