#include <frame3d/frame3d.hpp>
#include <nlohmann/json.hpp>
#include "detail.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#else
#include <sys/resource.h>
#endif

#include <algorithm>
#include <chrono>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace f = frame3d;
using Clock = std::chrono::steady_clock;

double milliseconds(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

long peak_rss_kib() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<long>(pmc.PeakWorkingSetSize / 1024);
    }
    return 0;
#else
    rusage usage{};
    return getrusage(RUSAGE_SELF, &usage) == 0 ? usage.ru_maxrss : 0;
#endif
}

int main(int argc, char** argv) try {
    std::vector<std::string> positional;
    f::Device device = f::Device::automatic;
    unsigned batch_frames = 12;
    std::optional<std::size_t> clip_index;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--device" && i + 1 < argc) {
            const std::string val = argv[++i];
            if (val == "gpu") device = f::Device::hardware;
            else if (val == "cpu") device = f::Device::software;
            else if (val == "auto") device = f::Device::automatic;
            else throw std::invalid_argument("unknown --device " + val);
        } else if (arg == "--batch" && i + 1 < argc) {
            batch_frames = static_cast<unsigned>(std::stoul(argv[++i]));
        } else if (arg == "--clip" && i + 1 < argc) {
            clip_index = static_cast<std::size_t>(std::stoull(argv[++i]));
        } else {
            positional.push_back(arg);
        }
    }
    if (positional.size() != 2) {
        throw std::invalid_argument("usage: frame3d_bench [--device auto|gpu|cpu] [--batch N] [--clip I] model.glb studio.ktx");
    }
    f::detail::send_renderer_logs_to_stderr();
    const auto load = Clock::now();
    const auto asset = f::Asset::load(positional[0]);
    const double load_ms = milliseconds(load);
    const auto init = Clock::now();
    f::Renderer renderer({device});
    const double init_ms = milliseconds(init);
    f::RenderRequest request;
    request.lighting.indirect_light = positional[1];
    if (clip_index) request.clip = *clip_index;
    auto measurements = nlohmann::json::array();
    for (const unsigned size : {128u, 256u, 512u}) {
        request.size = {size, size};
        request.shots = {f::Shot{}};
        std::vector<double> draws, png_encodes, webp_encodes;
        std::size_t png_bytes = 0, webp_bytes = 0;
        double first_render_ms = 0, first_total_ms = 0;
        for (int i = 0; i != 10; ++i) {
            const auto render_start = Clock::now();
            const auto frame = renderer.render(asset, request);
            const auto draw = milliseconds(render_start);
            const auto png_start = Clock::now();
            png_bytes = f::encode(frame, f::ImageFormat::png).size();
            const auto png_ms = milliseconds(png_start);
            const auto webp_start = Clock::now();
            webp_bytes = f::encode(frame, f::ImageFormat::webp).size();
            const auto webp_ms = milliseconds(webp_start);
            if (i == 0) {
                first_render_ms = draw;
                first_total_ms = draw + png_ms;
            } else {
                draws.push_back(draw);
                png_encodes.push_back(png_ms);
                webp_encodes.push_back(webp_ms);
            }
        }
        std::sort(draws.begin(), draws.end());
        std::sort(png_encodes.begin(), png_encodes.end());
        std::sort(webp_encodes.begin(), webp_encodes.end());
        measurements.push_back({
            {"size", size},
            {"first_render_ms", first_render_ms},
            {"first_ms", first_total_ms},
            {"render_median_ms", draws[draws.size() / 2]},
            {"encode_median_ms", png_encodes[png_encodes.size() / 2]},
            {"webp_encode_median_ms", webp_encodes[webp_encodes.size() / 2]},
            {"png_bytes", png_bytes},
            {"webp_bytes", webp_bytes},
        });
    }

    nlohmann::json batch_json = nullptr;
    if (batch_frames > 0) {
        request.size = {256, 256};
        request.shots.clear();
        const double clip_dur = request.clip ? asset.info().clips[*request.clip].duration_seconds : 0.0;
        for (unsigned i = 0; i < batch_frames; ++i) {
            f::Shot shot;
            if (request.clip && batch_frames > 1) {
                shot.time_seconds = clip_dur * (static_cast<double>(i) / (batch_frames - 1));
            } else {
                shot.orbit.azimuth_degrees = 35.0 + 360.0 * i / batch_frames;
            }
            request.shots.push_back(shot);
        }
        const auto batch_start = Clock::now();
        std::size_t total_webp_bytes = 0;
        renderer.render(asset, request, [&](std::size_t, f::Image&& frame) {
            total_webp_bytes += f::encode(frame, f::ImageFormat::webp).size();
        });
        const double batch_ms = milliseconds(batch_start);
        batch_json = {
            {"size", 256},
            {"frames", batch_frames},
            {"total_ms", batch_ms},
            {"per_frame_ms", batch_ms / batch_frames},
            {"total_webp_bytes", total_webp_bytes},
        };
    }

    std::cout << nlohmann::json{
        {"adapter", renderer.adapter().name},
        {"device", renderer.adapter().device == f::Device::hardware ? "gpu" : "cpu"},
        {"import_ms", load_ms},
        {"init_ms", init_ms},
        {"peak_rss_kib", peak_rss_kib()},
        {"measurements", measurements},
        {"batch", batch_json},
    }.dump(2) << '\n';
} catch (const std::exception& error) {
    std::cerr << "benchmark: " << error.what() << '\n';
    return 1;
}
