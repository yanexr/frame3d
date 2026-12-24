#pragma once

#include <filament/Engine.h>
#include <gltfio/TextureProvider.h>

#include <cstdint>
#include <memory>

namespace frame3d::detail {

std::unique_ptr<filament::gltfio::TextureProvider> create_bounded_texture_provider(
    filament::Engine& engine, std::uint32_t max_edge);

} // namespace frame3d::detail
