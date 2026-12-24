#pragma once

#include <frame3d/frame3d.hpp>

namespace frame3d::cli {

class ContactSheet {
public:
    static Size sheet_size(Size tile, std::size_t count);
    static std::size_t sheet_bytes(Size tile, std::size_t count);

    ContactSheet(Size tile, std::size_t count, bool transparent);
    void add(std::size_t index, const Image& frame, std::string_view label);
    const Image& image() const noexcept { return image_; }
    Image take_image() noexcept { return std::move(image_); }

private:
    std::size_t columns_;
    bool transparent_;
    Image image_;
};

} // namespace frame3d::cli
