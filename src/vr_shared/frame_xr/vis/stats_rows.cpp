// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include <array>
#include <fmt/format.h>

#include "frame_xr/vis/stats_rows.h"

namespace FrameXr::Vis {

namespace {

// The menu's names (tab_menu.cpp OptionsFor: SuperResolution, MetaSuperResolution, FrameGen).
constexpr std::array<const char*, 4> kSuperRes{"Off", "AMD CAS", "SGSR 1", "SGSR 2"};
constexpr std::array<const char*, 3> kMetaSuperRes{"Off", "Normal", "Quality"};
constexpr std::array<const char*, 6> kFrameGen{"Off", "2x", "3x", "60", "90", "120"};
constexpr const char* kDegreesC = "\xC2\xB0"
                                  "C"; // °C

} // namespace

std::string StatsResolutionText(uint32_t factor, bool dynamic) {
    if (factor == 0) {
        return "-";
    }
    return dynamic ? fmt::format("{}x (Dynamic)", factor) // draft
                   : fmt::format("{}x", factor);
}

std::string StatsUpscalingText(uint32_t super_res, uint32_t meta_super_res) {
    const std::string sr = super_res < kSuperRes.size() ? kSuperRes[super_res] : "Off";
    if (meta_super_res == 0 || meta_super_res >= kMetaSuperRes.size()) {
        return sr;
    }
    const std::string meta = fmt::format("Meta {}", kMetaSuperRes[meta_super_res]); // draft
    return super_res == 0 || super_res >= kSuperRes.size() ? meta
                                                           : fmt::format("{} + {}", sr, meta);
}

std::string StatsFrameGenText(uint32_t mode, FrameGenState state, int* tone) {
    if (tone != nullptr) {
        *tone = 0;
    }
    if (!FrameGenEnabled(mode)) {
        return kFrameGen[0];
    }
    const char* problem = state == FrameGenState::MissingDll       ? "No DLL"
                          : state == FrameGenState::UnsupportedGpu ? "Unsupported"
                          : state == FrameGenState::Error          ? "Error"
                                                                   : nullptr;
    if (problem != nullptr) {
        if (tone != nullptr) {
            *tone = 2;
        }
        return problem;
    }
    return kFrameGen[mode];
}

std::string StatsFrameGenFpsText(uint32_t mode, FrameGenState state, FrameGenLiveStats fps) {
    const bool running = FrameGenEnabled(mode) && state != FrameGenState::MissingDll &&
                         state != FrameGenState::UnsupportedGpu && state != FrameGenState::Error;
    if (!running || fps.total_fps == 0) {
        return "-";
    }
    return fps.generated_fps > 0 ? fmt::format("{} (+{})", fps.total_fps, fps.generated_fps)
                                 : fmt::format("{} (bypass)", fps.total_fps);
}

std::vector<StatsRow> BuildStatsRows(const StatsInput& in) {
    std::vector<StatsRow> rows;
    rows.reserve(17);
    const auto add = [&rows](StatsGroup group, std::string label, std::string value,
                             float gauge = -1.0f, int tone = 0) {
        rows.push_back({std::move(label), std::move(value), gauge, tone, group});
    };
    const auto pct_row = [&add](StatsGroup group, const char* label, float pct) {
        if (pct < 0.0f) {
            add(group, label, "-");
        } else {
            add(group, label, fmt::format("{:.0f}%", pct), GaugeFill(pct, 0.0f, 100.0f),
                GaugeTone(pct, 75.0f, 90.0f));
        }
    };
    const auto temp_row = [&add](const char* label, bool have, float c) {
        if (!have) {
            add(StatsGroup::Hardware, label, "-");
        } else {
            add(StatsGroup::Hardware, label, fmt::format("{:.0f} {}", c, kDegreesC),
                GaugeFill(c, 30.0f, 100.0f), GaugeTone(c, 75.0f, 88.0f));
        }
    };

    add(StatsGroup::Game, "App FPS", fmt::format("{:.0f}", in.game_fps));
    add(StatsGroup::Game, "Speed", fmt::format("{:.0f}%", in.emulation_speed * 100.0));
    add(StatsGroup::Game, "Frame Time", fmt::format("{:.2f} ms", in.frame_ms));
    add(StatsGroup::Game, "Peak Frame Time", fmt::format("{:.2f} ms", in.frame_peak_ms));
    add(StatsGroup::Game, "Slow Frames", fmt::format("{}", in.slow_frames));

    add(StatsGroup::Display, "Display",
        in.display_hz >= 0.0 ? fmt::format("{:.0f} Hz", in.display_hz) : std::string{"-"});
    add(StatsGroup::Display, "Late Frames", fmt::format("{}", in.late_frames));

    add(StatsGroup::Picture, "Resolution", // draft
        StatsResolutionText(in.factor, in.dynamic));
    add(StatsGroup::Picture, "Upscaling", // draft
        StatsUpscalingText(in.super_res, in.meta_super_res));

    int fg_tone = 0;
    std::string fg = StatsFrameGenText(in.frame_gen_mode, in.frame_gen_state, &fg_tone);
    add(StatsGroup::FrameGen, "Frame Gen", std::move(fg), -1.0f, fg_tone);
    add(StatsGroup::FrameGen, "Frame Gen FPS", // draft
        StatsFrameGenFpsText(in.frame_gen_mode, in.frame_gen_state, in.frame_gen_fps));

    pct_row(StatsGroup::Hardware, "CPU", in.cpu_pct);
    pct_row(StatsGroup::Hardware, "GPU", in.gpu_pct);
    add(StatsGroup::Hardware, "GPU Clock",
        in.gpu_mhz >= 0 ? fmt::format("{} MHz", in.gpu_mhz) : std::string{"-"});
    temp_row("CPU Temp", in.heat.have_cpu, in.heat.cpu_c);
    temp_row("GPU Temp", in.heat.have_gpu, in.heat.gpu_c);

    add(StatsGroup::Limit, "Limit", in.limit.label, -1.0f, in.limit.tone);
    return rows;
}

} // namespace FrameXr::Vis
