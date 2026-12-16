// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: the Stats tab's 17 rows, Azahar VR's (vr_shared frame_xr/vis/stats_rows.h, in its
// groups and order), from PSXR's numbers. The CPU, GPU and heat readers are Azahar's
// (src/frame_xr/vis/visuals.cpp CpuSampler, GpuClockMhz, GpuBusySysfsPct, SysStatsPoller): /proc/stat
// and sysfs, the sysfs reads on their own thread.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "frame_xr/vis/stats_rows.h"
#include "vr/game_second.h"

namespace PSXR::VR::SharedMenu {

/// What the shell reads for the rows; the rest (CPU, GPU, heat) StatsSource reads itself.
struct StatsNumbers {
    GameSecond game;              ///< the core's last second (CoreControl::LastSecond)
    double display_hz = -1.0;     ///< frames the runtime gave last second (< 0: none yet)
    uint32_t late_frames = 0;     ///< pacing's late pictures last second
    uint32_t factor = 0;          ///< the Internal Resolution the game is drawn at (0: none)
    uint32_t super_res = 0;       ///< VR/super_resolution: 0 Off, 1 AMD CAS, 2 SGSR 1, 3 SGSR 2
    uint32_t frame_gen_mode = 0;  ///< VR/frame_gen
    uint8_t frame_gen_state = 0;  ///< FrameGen::FrameGenState (Azahar's values)
    uint32_t frame_gen_generated_fps = 0, frame_gen_total_fps = 0;
    float gpu_busy_pct = -1.0f;   ///< PSXR next-scale: Azahar's GPU stat (DynamicRes::GpuBusyPct; < 0: sysfs)
};

using StatsGroups = std::vector<std::vector<std::pair<std::string, std::string>>>;

class StatsSource {
public:
    StatsSource();
    ~StatsSource();
    StatsSource(const StatsSource&) = delete;
    StatsSource& operator=(const StatsSource&) = delete;

    /// The rows in Azahar's groups (Game, Display, Picture, Frame Gen, Hardware, Limit), for
    /// HostState::stats. Reads /proc/stat (CPU since the call before): once a second at most.
    StatsGroups Rows(const StatsNumbers& numbers);
    /// PSXR next-visuals: the rows of the last Rows() as Azahar's stats panel draws them (with
    /// their gauges, tones and groups: vr/vis/stats_overlay.h).
    const std::vector<FrameXr::Vis::StatsRow>& LastRows() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/// "App FPS=60|Speed=100%|..." for the log.
std::string StatsLine(const StatsGroups& groups);

} // namespace PSXR::VR::SharedMenu
