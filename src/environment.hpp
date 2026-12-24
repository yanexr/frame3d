#pragma once

#include "detail.hpp"

#include <filament/Engine.h>
#include <filament/IndirectLight.h>
#include <filament/Skybox.h>
#include <filament/Texture.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace frame3d::detail {

struct PrefilterCache;

struct PrefilterCacheDeleter {
    void operator()(PrefilterCache* p) const noexcept;
};
using PrefilterCachePtr = std::unique_ptr<PrefilterCache, PrefilterCacheDeleter>;

struct LoadedEnvironment {
    std::string key;
    bool is_procedural = false;
    std::vector<FileStamp> file_stamps;
    filament::Texture* reflections = nullptr;
    filament::Texture* irradiance = nullptr;
    filament::Texture* skybox_cubemap = nullptr;
    filament::IndirectLight* indirect_light = nullptr;
    filament::Skybox* skybox = nullptr;

    void destroy(filament::Engine* engine);
};

LoadedEnvironment load_environment(filament::Engine& engine,
                                   const std::filesystem::path& spec,
                                   float intensity,
                                   bool software_adapter = false,
                                   PrefilterCachePtr* cache = nullptr);

} // namespace frame3d::detail
