#pragma once

#include <frame3d/frame3d.hpp>

namespace frame3d::cli {

using Motion = frame3d::MotionPreset;
using ScenePreset = frame3d::ScenePreset;

using frame3d::data_directory;
using frame3d::parse_style;
using frame3d::parse_floor_mode;
using frame3d::parse_backdrop_mode;
using frame3d::parse_explode_mode;
using frame3d::parse_tone_mapper;
using frame3d::parse_projection;
using frame3d::resolve_view;
using frame3d::lighting_preset;
using frame3d::motion_preset;
using frame3d::scene_preset;

} // namespace frame3d::cli
