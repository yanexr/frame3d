#pragma once

#include <cstdint>
#include <string>

namespace frame3d::cli {

struct ServeOptions {
    std::string host = "0.0.0.0";
    std::uint16_t port = 8080;
    std::string device = "auto";
    std::uint32_t max_texture_size = 0;
    std::size_t max_upload_bytes = 128u * 1024u * 1024u;
    std::size_t cache_bytes = 64u * 1024u * 1024u;
    std::size_t max_render_bytes = 256u * 1024u * 1024u;
    std::string cors_origin = "*";
};

int run_http_server(const ServeOptions& options);

} // namespace frame3d::cli
