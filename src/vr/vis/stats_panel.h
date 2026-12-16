// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-FileCopyrightText: 2026 PSXR contributors

// PSXR next-visuals: the stats panel's art, copied from Azahar VR c00087c07
// src/frame_xr/vis/panels.h and panels.cpp (kStatsWidth, kStatsHeight, DrawStats, DrawStatsWrist
// and the ToneColor they use), unchanged. panels.cpp can't come whole into src/vr_shared: the
// rest of it is the controls help, its diagram and the beam atlas, which need the controller
// drawings and help content PSXR doesn't have.

#pragma once

#include <vector>

#include "frame_xr/vis/panel_art.h"
#include "frame_xr/vis/stats_rows.h"

namespace PSXR::VR::Vis {

using FrameXr::Vis::PanelArt;
using FrameXr::Vis::StatsRow;

/// The stats panel's own art (AzaharVR statsorder: 520 high for its 17 rows in six groups,
/// stats_rows.h; was 390).
constexpr int kStatsWidth = 512;
constexpr int kStatsHeight = 520;
/// A list of rows, a thin rule and a little space between two groups.
void DrawStats(PanelArt& art, const std::vector<StatsRow>& rows);
/// AzaharFrame statspos: the same rows for the wrist (a panel a third the size): a grid of tiles
/// three across (as many rows of them as it takes, 3 to 6), each a large value over its small
/// label, so it reads at arm's length.
void DrawStatsWrist(PanelArt& art, const std::vector<StatsRow>& rows);

} // namespace PSXR::VR::Vis
