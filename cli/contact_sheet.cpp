#include "contact_sheet.hpp"
#include "detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace frame3d::cli {
namespace {

constexpr std::uint32_t gap = 8, label_height = 18;
// Five-bit rows for labels on the sheet. No system font is needed.
constexpr std::array<std::array<unsigned, 7>, 26> glyphs{{
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,14}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17}, {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4}, {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
}};

} // namespace

Size ContactSheet::sheet_size(Size tile, std::size_t count) {
    detail::pixel_bytes(tile);
    if (!count || count > 36) throw std::invalid_argument("a contact sheet needs between 1 and 36 views");
    const auto columns = static_cast<std::uint64_t>(std::ceil(std::sqrt(static_cast<double>(count))));
    const auto rows = (static_cast<std::uint64_t>(count) + columns - 1) / columns;
    const std::uint64_t width = columns * (static_cast<std::uint64_t>(tile.width) + gap) + gap;
    const std::uint64_t height = rows * (static_cast<std::uint64_t>(tile.height) + label_height + gap) + gap;
    if (width > std::numeric_limits<std::uint32_t>::max() ||
        height > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("contact sheet dimensions overflow");
    }
    const Size size{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
    detail::pixel_bytes(size);
    return size;
}

std::size_t ContactSheet::sheet_bytes(Size tile, std::size_t count) {
    return detail::pixel_bytes(sheet_size(tile, count));
}

ContactSheet::ContactSheet(Size tile, std::size_t count, bool transparent)
    : columns_(static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(count))))),
      transparent_(transparent) {
    image_.size = sheet_size(tile, count);
    image_.pixels.resize(detail::pixel_bytes(image_.size));
    if (!transparent_) {
        for (std::size_t i = 0; i < image_.pixels.size(); i += 4) {
            image_.pixels[i] = 27;
            image_.pixels[i + 1] = 29;
            image_.pixels[i + 2] = 33;
            image_.pixels[i + 3] = 255;
        }
    }
}

void ContactSheet::add(std::size_t index, const Image& frame, std::string_view label) {
    const auto x = gap + (index % columns_) * (frame.size.width + gap);
    const auto y = gap + (index / columns_) * (frame.size.height + label_height + gap);
    const auto source_stride = frame.size.width * 4;
    auto pixel = [&](std::size_t column, std::size_t row) {
        return image_.pixels.data() + (row * image_.size.width + column) * 4;
    };
    for (std::size_t row = 0; row < frame.size.height; ++row) {
        std::memcpy(pixel(x, y + row), frame.pixels.data() + row * source_stride, source_stride);
    }
    const auto caption_y = y + frame.size.height + 5;
    const auto letters = std::min(label.size(), frame.size.width / std::size_t{6});
    for (std::size_t i = 0; i < letters; ++i) {
        const char c = label[i] >= 'a' && label[i] <= 'z' ? char(label[i] - 'a' + 'A') : label[i];
        if (c < 'A' || c > 'Z') continue;
        for (std::size_t row = 0; row < 7; ++row) {
            for (std::size_t col = 0; col < 5; ++col) {
                if (!(glyphs[c - 'A'][row] & (16u >> col))) continue;
                auto* p = pixel(x + i * 6 + col, caption_y + row);
                p[0] = p[1] = p[2] = 238;
                p[3] = 255;
            }
        }
    }
}

} // namespace frame3d::cli
