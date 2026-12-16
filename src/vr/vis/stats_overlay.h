// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: the stats panel in the headset ("Show Stats"), as Azahar VR's Visuals draws
// it (c00087c07 src/frame_xr/vis/visuals.cpp, its stats part, copied function by function):
//
//   - In Front: placed once ahead of you and a little below when a game runs, then fixed in the
//     room, never behind the game's screen or a panel (stats_place.h); a grip with the beam on it
//     holds it, and that hand's stick sets its distance and size;
//   - beside the in-game menu (or PSXR's window as the menu) while that shows, placed each frame;
//   - On Wrist: on the left controller ("Wrist Side": the back of the wrist or the inside), faded
//     in while it faces your eyes.
//
// The rows are Azahar's 17 (vis/stats_rows.h), which the shell builds once a second from PSXR's
// numbers (shared_menu/stats_source.h). The picture goes to the session's Stats overlay
// (frame_hooks.h): drawn on the CPU only when the rows, the position or the wrist's fade change.
// The XR thread only.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "frame_xr/input/geometry.h"
#include "frame_xr/input/input_frame.h"
#include "frame_xr/vis/panel_art.h"
#include "frame_xr/vis/stats_place.h"
#include "frame_xr/vis/stats_rows.h"
#include "vr/frame_hooks.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Vis {

/// Azahar's Visuals::Where: no game (PSXR's window at home), the in-game menu, the game.
enum class Where { Home, Menu, Game };

/// What the shell hands the stats each frame (Azahar's Visuals::Frame arguments, PSXR's names).
struct StatsView {
    Where where = Where::Home;
    /// Azahar's FrameInfo::screens_live: a game runs (its picture shows, a screen or Immersive).
    bool game_live = false;
    bool have_input = false;
    int64_t now_ns = 0; ///< steady clock (Azahar's info.display_time, for the wrist's fade)
    /// The head (Azahar's LatestViewPose), LOCAL space; not valid: none this frame.
    bool head_valid = false;
    FrameXr::Input::Posef head{};
    /// Azahar's Window::menu: the in-game menu's panel (or PSXR's window as the menu) this frame.
    bool menu_shown = false;
    FrameXr::Input::Posef menu_pose{};
    float menu_width = 0.0f, menu_height = 0.0f;
    /// The game's screen and the panels drawn this frame, which the stats never go behind.
    std::vector<FrameXr::Input::PanelQuad> obstacles;
    /// PSXR next-visuals: the game's screen is among them (drawn this frame).
    bool screen_shown = false;
    /// The left controller (Azahar's activity[0]): tracked, and its aim pose.
    bool left_tracked = false;
    FrameXr::Input::Posef left_aim{};
};

class StatsOverlay {
public:
    explicit StatsOverlay(SettingsStore& settings);
    ~StatsOverlay();
    StatsOverlay(const StatsOverlay&) = delete;
    StatsOverlay& operator=(const StatsOverlay&) = delete;

    /// Azahar's Visuals::Create, the stats part: a new session. Placed in front of you again, the
    /// art drawn again for the new swapchain.
    void NewSession();
    /// Azahar's RecentreStats: Reset Position. In Front, placed in front of you again.
    void Recentre();
    /// On (Show Stats) and a game runs: the shell builds the rows once a second.
    bool WantsRows(Where where) const;
    /// The rows (Azahar's StatsRows), once a second while WantsRows.
    void SetRows(const std::vector<FrameXr::Vis::StatsRow>& rows);
    /// Azahar's Visuals::TakeInput, the stats part: a grip with the beam on the stats (In Front,
    /// in a game) holds them; that hand's grip and stick then move them and are taken out of `in`
    /// (neither the screen's grip nor the game sees them).
    void TakeInput(Where where, FrameXr::Input::InputFrame& in, bool have_input, bool head_valid,
                   const FrameXr::Input::Posef& head);
    /// Azahar's Visuals::Frame, the stats part: placed, drawn when it changed, its quad
    /// (kQuadStats) and picture (OverlayImage::Stats) into `out`.
    void Frame(const StatsView& view, FrameOverlay* out);
    /// Azahar's StatsOccluder: the panel In Front (or beside the menu) as shown last frame; not
    /// visible when it isn't. A beam on it stops there.
    FrameXr::Input::PanelQuad ShownQuad() const;
    /// The hand whose grip holds the panel, or -1.
    int GrabHand() const {
        return grab_hand;
    }

private:
    void EndGrab(const char* why);
    float FrontWidth() const;
    FrameXr::Input::PanelQuad FrontQuad() const;

    SettingsStore& settings;
    FrameXr::Vis::PanelArt stats_art;
    std::vector<FrameXr::Vis::StatsRow> rows;
    uint64_t rows_seq = 0;
    bool prepared = false; ///< the Stats swapchain asked for (the first time Show Stats is on)

    // Azahar's Visuals::Impl, the stats part.
    bool stats_on = false;
    bool stats_setting_seen = false;
    uint64_t stats_rows_seq = 0; ///< Azahar's stats_xr_seq: the rows the art has
    // AzaharFrame statspos: the art drawn (0 In Front, 1 On Wrist, -1 none) and whether the
    // swapchain has it yet; the image queued as (art, alpha level).
    int stats_art_mode = -1;
    bool stats_art_dirty = false;
    struct StatsImage {
        int mode = -1;
        int level = 0;
    };
    StatsImage stats_queued{};
    std::vector<uint32_t> stats_faded;
    uint32_t stats_position_seen = 0;
    // In Front: placed when it next shows (pending), then where it stays.
    bool front_pending = true;
    /// PSXR next-visuals: placed while the game had no screen yet (it boots) and not moved since:
    /// placed again when its screen first shows, so they don't end up behind a near one.
    bool front_before_screen = false;
    bool front_shown = false; ///< submitted last frame (the beam stops at it)
    FrameXr::Input::Posef front_pose{};
    float front_wanted = FrameXr::Vis::kStatsFrontDistance; ///< the distance asked for (the stick)
    float front_scale = 1.0f;
    int grab_hand = -1;
    FrameXr::Vis::StatsGrab grab;
    int64_t grab_last_ns = 0;
    std::array<bool, 2> stats_grip_down{};
    std::vector<FrameXr::Input::PanelQuad> obstacles; ///< the screens and panels, last frame
    // On Wrist.
    bool wrist_facing = false;
    float wrist_fade = 0.0f;
    int64_t wrist_last_ns = 0;
    int wrist_logs = 0;
    // AzaharVR statsmenu: beside the in-game menu (last frame), where and how wide.
    bool front_beside = false;
    bool beside_logged = false;
    FrameXr::Input::Posef beside_pose{};
    float beside_w = 0.0f;
};

} // namespace PSXR::VR::Vis
