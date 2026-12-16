// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// AzaharVR statsorder: the stats panel's rows (In Front, On Wrist and the in-game menu's Stats
// tab), from numbers already read, with no OpenXR or settings calls (unit tested in
// src/tests/frame_xr/vis.cpp). In groups, in this order:
//
//   Game      App FPS, Speed, Frame Time, Peak Frame Time, Slow Frames
//   Display   Display, Late Frames
//   Picture   Resolution, Upscaling
//   Frame Gen Frame Gen, Frame Gen FPS
//   Hardware  CPU, GPU, GPU Clock, CPU Temp, GPU Temp
//   Limit     Limit

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "frame_xr/vis/frame_gen_logic.h"
#include "frame_xr/vis/thermal_stats.h"

namespace FrameXr::Vis {

enum class StatsGroup : uint8_t { Game, Display, Picture, FrameGen, Hardware, Limit };

struct StatsRow {
    std::string label;
    std::string value;
    float gauge = -1.0f; ///< optional 0..1 utilization / temperature bar fill (< 0: none)
    int tone = 0;        ///< 0 normal/cool, 1 warm (amber), 2 hot (red)
    StatsGroup group = StatsGroup::Game;
};

/// What the rows say.
struct StatsInput {
    // Game (EmuStats)
    double game_fps = 0.0;
    double emulation_speed = 0.0; ///< 1.0 = 100 %
    double frame_ms = 0.0;
    double frame_peak_ms = 0.0;
    uint32_t slow_frames = 0;
    // Display
    double display_hz = -1.0; ///< < 0: not measured yet
    uint32_t late_frames = 0;
    // Picture
    uint32_t factor = 0;         ///< the factor the game is drawn at now (0: none yet)
    bool dynamic = false;        ///< Dynamic Resolution is on (and the console has it)
    uint32_t super_res = 0;      ///< Super Resolution: 0 Off, 1 AMD CAS, 2 SGSR 1, 3 SGSR 2
    uint32_t meta_super_res = 0; ///< Meta Super Resolution in use: 0 Off, 1 Normal, 2 Quality
    // Frame Gen
    uint32_t frame_gen_mode = 0; ///< vr_frame_gen
    FrameGenState frame_gen_state = FrameGenState::Off;
    FrameGenLiveStats frame_gen_fps{};
    // Hardware (< 0: none)
    float cpu_pct = -1.0f;
    float gpu_pct = -1.0f;
    int gpu_mhz = -1;
    ThermalReading heat{};
    // Limit
    BottleneckVerdict limit{};
};

/// The Resolution row's value: "5x", "4x (Dynamic)"; "-" before the first frame.
std::string StatsResolutionText(uint32_t factor, bool dynamic);
/// The Upscaling row's value: the Super Resolution choice as the menu names it, or Meta's.
std::string StatsUpscalingText(uint32_t super_res, uint32_t meta_super_res);
/// The Frame Gen row's value and tone: the mode as the menu names it, or what stops it.
std::string StatsFrameGenText(uint32_t mode, FrameGenState state, int* tone);
/// The Frame Gen FPS row's value: "120 (+60)", "60 (bypass)", "-" while off or not running.
std::string StatsFrameGenFpsText(uint32_t mode, FrameGenState state, FrameGenLiveStats fps);

std::vector<StatsRow> BuildStatsRows(const StatsInput& in);

} // namespace FrameXr::Vis
