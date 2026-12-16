// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/vis/stats_overlay.h"

#include <algorithm>
#include <cmath>

#include "vr/log.h"
#include "vr/settings_keys.h"
#include "vr/vis/stats_panel.h"

namespace PSXR::VR::Vis {

namespace {

namespace Fx = FrameXr::Input;
using Fx::Posef;
using Fx::Vec3f;
using namespace FrameXr::Vis; // stats_place.h

// Azahar VR's visuals.cpp: the wrist panel fades in kStatsLevels steps of alpha, each a copy of
// the art; the grip on the stats, as the mapper's.
constexpr float kStatsAspect = static_cast<float>(kStatsHeight) / static_cast<float>(kStatsWidth);
constexpr int kStatsLevels = 8;
constexpr float kGripPress = 0.60f, kGripLetGo = 0.40f;

XrPosef ToXr(const Posef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

} // namespace

StatsOverlay::StatsOverlay(SettingsStore& s) : settings{s} {
    stats_art.Resize(kStatsWidth, kStatsHeight);
    NewSession();
}

StatsOverlay::~StatsOverlay() = default;

float StatsOverlay::FrontWidth() const {
    return kStatsFrontWidth * front_scale;
}

Fx::PanelQuad StatsOverlay::FrontQuad() const {
    return {front_pose, FrontWidth(), FrontWidth() * kStatsAspect, front_shown};
}

// Azahar's Impl::ShownQuad: as shown last frame, beside the menu, else in front.
Fx::PanelQuad StatsOverlay::ShownQuad() const {
    return front_beside ? Fx::PanelQuad{beside_pose, beside_w, beside_w * kStatsAspect, front_shown}
                        : FrontQuad();
}

// Azahar's Visuals::Create, the stats part.
void StatsOverlay::NewSession() {
    stats_rows_seq = 0;
    stats_setting_seen = settings.GetBool(Keys::kShowStats, Keys::kShowStatsDefault);
    stats_on = stats_setting_seen;
    // AzaharFrame statspos: each VR start places the stats in front of you again.
    stats_art_mode = -1;
    stats_queued = {};
    front_pending = true;
    front_shown = false;
    grab_hand = -1;
    stats_grip_down = {};
    wrist_facing = false;
    wrist_fade = 0.0f;
    stats_position_seen = static_cast<uint32_t>(std::clamp<int64_t>(
        settings.GetInt(Keys::kStatsPosition, Keys::kStatsPositionDefault), 0, 1));
    prepared = false;
}

// Azahar's RecentreStats (handled where its Frame reads g_shared.stats_recentre).
void StatsOverlay::Recentre() {
    front_pending = true;
    EndGrab("re-centred");
}

// Azahar's Impl::EndGrab.
void StatsOverlay::EndGrab(const char* why) {
    if (grab_hand < 0) {
        return;
    }
    grab_hand = -1;
    VR_LOG_INFO("xr: stats moved (%s): at %.2f, %.2f, %.2f, %.2f m wide", why,
                front_pose.position.x, front_pose.position.y, front_pose.position.z, FrontWidth());
}

bool StatsOverlay::WantsRows(Where where) const {
    return settings.GetBool(Keys::kShowStats, Keys::kShowStatsDefault) && where != Where::Home;
}

void StatsOverlay::SetRows(const std::vector<StatsRow>& r) {
    rows = r;
    rows_seq++;
}

// Azahar's Visuals::TakeInput, its first loop (AzaharFrame statspos).
void StatsOverlay::TakeInput(Where where, Fx::InputFrame& in, bool have_input, bool head_valid,
                             const Posef& head) {
    // AzaharFrame statspos: a grip with the beam on the stats (In Front) holds them; the hand's
    // grip and stick then move them and reach neither the screens nor the game.
    const Vec3f eye = head.position;
    for (int h = 0; h < Fx::kNumHands; h++) {
        auto& hand = in.hand[static_cast<std::size_t>(h)];
        const bool grip = hand.grip > (stats_grip_down[h] ? kGripLetGo : kGripPress);
        const bool grip_edge = grip && !stats_grip_down[h];
        stats_grip_down[h] = grip;
        const Fx::Ray ray = Fx::RayFromPose(hand.aim);
        if (grab_hand == h) {
            if (!grip || !have_input || !hand.active || !front_shown || front_beside ||
                where == Where::Menu || !head_valid) {
                EndGrab(grip ? "lost" : "let go");
                continue;
            }
            const float dt = std::clamp(static_cast<float>(in.time_ns - grab_last_ns) * 1e-9f,
                                        0.0f, 0.1f);
            grab_last_ns = in.time_ns;
            bool pushed = false;
            if (std::abs(hand.stick.y) > kStatsStickThreshold) {
                front_wanted = std::clamp(front_wanted + hand.stick.y * kStatsDepthSpeed * dt,
                                          kStatsMinDistance, kStatsMaxDistance);
                pushed = true;
            }
            if (std::abs(hand.stick.x) > kStatsStickThreshold) {
                front_scale = std::clamp(front_scale * std::exp(hand.stick.x * kStatsScaleRate * dt),
                                         kStatsMinScale, kStatsMaxScale);
            }
            const float now = Fx::Length(front_pose.position - eye);
            const Vec3f dir = grab.Direction(eye, ray, now);
            const float w = FrontWidth();
            const float d = StatsClearDistance(eye, dir, front_wanted, w, w * kStatsAspect,
                                               obstacles);
            if (pushed && d < front_wanted) {
                front_wanted = d; // not pushed on through a screen
            }
            front_pose = StatsPoseAt(eye, dir, d);
            hand.grip = 0.0f;
            hand.stick = {};
        } else if (grab_hand < 0 && grip_edge && have_input && hand.active && !hand.reticle &&
                   front_shown && !front_beside && where != Where::Menu && head_valid) {
            const auto hit = Fx::IntersectQuad(ray, FrontQuad());
            if (hit.in_bounds) {
                grab_hand = h;
                grab_last_ns = in.time_ns;
                grab.Begin(eye, front_pose, hit.point_world);
                front_before_screen = false; // where the player puts them stays
                front_wanted = Fx::Length(front_pose.position - eye);
                VR_LOG_INFO("xr: stats held (%s hand)", h == 0 ? "left" : "right");
                hand.grip = 0.0f;
                hand.stick = {};
            }
        }
    }
}

// Azahar's Visuals::Frame: the setting (Requests from other threads, the settings) and "Stats
// (AzaharFrame statspos: In Front or On Wrist, stats_place.h), while a game runs".
void StatsOverlay::Frame(const StatsView& v, FrameOverlay* out) {
    const bool stats_setting = settings.GetBool(Keys::kShowStats, Keys::kShowStatsDefault);
    if (stats_setting != stats_setting_seen) {
        stats_setting_seen = stats_setting;
        stats_on = stats_setting;
    }
    const Where where = v.where;
    const Posef& head = v.head;

    const uint32_t position = static_cast<uint32_t>(std::clamp<int64_t>(
        settings.GetInt(Keys::kStatsPosition, Keys::kStatsPositionDefault), 0, 1));
    if (position != stats_position_seen) {
        stats_position_seen = position;
        front_pending = true; // back to In Front: in front of you again
        EndGrab("Stats Position changed");
        VR_LOG_INFO("xr: Stats Position: %s", position == 0 ? "In Front" : "On Wrist");
    }
    if (!stats_on || where == Where::Home) {
        front_pending = true; // off, or no game: placed again when they next show
    }
    // What the stats may not go behind: the screens and the panels drawn so far.
    obstacles = v.obstacles;
    // PSXR: the Stats swapchain is made the first time they are on (Azahar's at Create).
    if (stats_on && !prepared) {
        prepared = true;
        OverlayPixels& p = out->upload[static_cast<int>(OverlayImage::Stats)];
        p.width = kStatsWidth;
        p.height = kStatsHeight;
        p.prepare = true;
    }
    const bool stats_live = stats_on && where != Where::Home && v.game_live && v.head_valid;
    // In Front: in a game where they were placed; AzaharVR statsmenu: while the in-game menu (or
    // PSXR's window as the menu) shows, beside it, placed each frame (it can be moved), their
    // place in the game kept for when it closes.
    const bool beside = stats_live && position == 0 && where == Where::Menu && v.menu_shown &&
                        v.menu_width > 0.0f && v.menu_height > 0.0f;
    const bool front = stats_live && position == 0 && (where == Where::Game || beside);
    if (beside) {
        EndGrab("in-game menu");
        beside_w = StatsBesideWidth(v.menu_width, v.menu_height, front_scale, kStatsAspect);
        beside_pose = StatsBesidePose(v.menu_pose, v.menu_width, v.menu_height, beside_w,
                                      beside_w * kStatsAspect, head.position);
    }
    if (beside != beside_logged) {
        beside_logged = beside;
        VR_LOG_INFO("xr: stats %s", beside ? "beside the in-game menu" : "back in place");
    }
    // PSXR next-visuals: Azahar's screens show from the start; a PS1, PS2 or PSP game's shows once
    // its picture comes, so stats placed before it are placed again then (not if moved meanwhile).
    if (front && !beside && !front_pending && front_before_screen && v.screen_shown) {
        front_pending = true;
        VR_LOG_INFO("xr: stats placed again: the game's screen shows");
    }
    if (front && !beside && front_pending) {
        front_before_screen = !v.screen_shown;
        const Vec3f dir = StatsFrontDirection(head);
        front_scale = 1.0f;
        front_wanted = StatsClearDistance(head.position, dir, kStatsFrontDistance,
                                          kStatsFrontWidth, kStatsFrontWidth * kStatsAspect,
                                          obstacles);
        front_pose = StatsPoseAt(head.position, dir, front_wanted);
        front_pending = false;
        VR_LOG_INFO("xr: stats placed in front: %.2f m from you, at %.2f, %.2f, %.2f",
                    front_wanted, front_pose.position.x, front_pose.position.y,
                    front_pose.position.z);
    }
    // On Wrist: on the left controller while it is tracked, faded in while it faces your eyes.
    const bool wrist_tracked = stats_live && position == 1 && v.have_input && v.left_tracked;
    Posef wrist_pose{};
    {
        const float dt =
            wrist_last_ns != 0
                ? std::clamp(static_cast<float>(v.now_ns - wrist_last_ns) * 1e-9f, 0.0f, 0.1f)
                : 0.0f;
        wrist_last_ns = v.now_ns;
        bool facing = false;
        if (wrist_tracked) {
            // AzaharFrame kiu131: on the Wrist Side chosen (Back by default).
            wrist_pose = WristStatsPose(
                v.left_aim, WristSideFrom(static_cast<uint32_t>(std::max<int64_t>(
                                0, settings.GetInt(Keys::kWristSide, Keys::kWristSideDefault)))));
            facing = WristShown(WristFacingDeg(wrist_pose, head.position), wrist_facing);
        }
        if (facing != wrist_facing && wrist_logs < 40) {
            wrist_logs++;
            VR_LOG_INFO("xr: wrist stats %s", facing ? "turned to you" : "turned away");
        }
        wrist_facing = facing;
        wrist_fade = wrist_tracked
                         ? std::clamp(wrist_fade + (facing ? dt : -dt) / kWristFadeSeconds, 0.0f,
                                      1.0f)
                         : 0.0f; // lost or hidden: gone at once
    }
    const int mode = front ? 0 : wrist_tracked ? 1 : -1;
    if (mode != 0) {
        EndGrab("hidden");
    }
    front_shown = false;
    front_beside = beside;
    // PSXR: nothing to draw before the shell's first rows.
    if (mode >= 0 && rows_seq > 0) {
        if (rows_seq != stats_rows_seq || mode != stats_art_mode) {
            stats_rows_seq = rows_seq;
            stats_art_mode = mode;
            if (mode == 0) {
                DrawStats(stats_art, rows);
            } else {
                DrawStatsWrist(stats_art, rows);
            }
            stats_art_dirty = true;
        }
        const int level =
            mode == 0 ? kStatsLevels : static_cast<int>(std::lround(wrist_fade * kStatsLevels));
        const bool changed = stats_queued.mode != mode || stats_queued.level != level;
        // Nothing new to show while it stays hidden: the art waits for the next fade in.
        if ((stats_art_dirty || changed) && !(level == 0 && stats_queued.level == 0)) {
            const uint32_t* px = reinterpret_cast<const uint32_t*>(stats_art.Pixels());
            if (level < kStatsLevels) {
                const std::size_t n = static_cast<std::size_t>(kStatsWidth) * kStatsHeight;
                stats_faded.resize(n);
                const uint32_t k = static_cast<uint32_t>(level * 256 / kStatsLevels);
                for (std::size_t i = 0; i < n; i++) {
                    uint32_t c = 0; // premultiplied: each channel scaled
                    for (int b = 0; b < 32; b += 8) {
                        c |= ((((px[i] >> b) & 0xFFu) * k) >> 8) << b;
                    }
                    stats_faded[i] = c;
                }
                px = stats_faded.data();
            }
            // PSXR: the session's async copy (overlay_images.h, Azahar's AsyncOverlay rules);
            // another art (In Front, On Wrist) never shows the one before at its new place.
            out->upload[static_cast<int>(OverlayImage::Stats)] = {
                px, static_cast<uint32_t>(kStatsWidth), static_cast<uint32_t>(kStatsHeight),
                stats_queued.mode != mode};
            stats_queued = {mode, level};
            stats_art_dirty = false;
        }
        if (stats_queued.mode == mode && stats_queued.level > 0) {
            const float w = mode == 0 ? (beside ? beside_w : FrontWidth()) : kWristWidth;
            OverlayQuad& q = out->quads[kQuadStats];
            q.visible = true;
            q.image = OverlayImage::Stats;
            q.pose = ToXr(mode == 0 ? (beside ? beside_pose : front_pose) : wrist_pose);
            q.width_m = w;
            q.height_m = w * kStatsAspect;
            // After the menu and PSXR's window (kQuadStats): drawn over them, beside the menu
            // over none of it.
            front_shown = mode == 0;
        }
    }
}

} // namespace PSXR::VR::Vis
