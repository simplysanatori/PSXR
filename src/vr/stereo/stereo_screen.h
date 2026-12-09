// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-stereo: the 3D of the game on the Stereo Screen. The settings table's Geometry 3D row
// (per game, off by default; PS2 only for now) says whether the core draws the game once for each
// eye; the core takes it as its stereo option (ARMSX2's armsx2_stereo: Full SBS, each eye's part
// of the frame sent with SET_VIDEO_VIEWS), and the screen then shows each eye its own part
// (core_frame.h, session.cpp). PadFilter's stereo event (View, then L3 on the Frame; Menu, then B
// on Quest / XR Elite) switches it on and back off. Immersive is never chosen from here.
//
// No libretro or OpenXR here: the core is reached through a function that sets one core option.

#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <string>

#include "vr/settings_store.h"

namespace PSXR::VR {

class StereoScreen {
public:
    /// Sets a core option; false when the core has no such option (or no core runs).
    using SetCoreOption = std::function<bool(const std::string& key, const std::string& value)>;

    /// The core options it drives, with the value for "on" and "off".
    static constexpr const char* kPs2Option = "armsx2_stereo";
    static constexpr const char* kOn = "enabled";
    static constexpr const char* kOff = "disabled";

    /// `game`: the per-game key the menu uses (menu_settings.h PerGameKey).
    StereoScreen(SettingsStore& settings, std::string game);
    ~StereoScreen();
    StereoScreen(const StereoScreen&) = delete;
    StereoScreen& operator=(const StereoScreen&) = delete;

    /// Whether the game is shown in 3D now (its own value, else the global one).
    bool On() const;
    /// The core options to start the core with (not over ones already there: the command line's).
    void AddStartOptions(std::map<std::string, std::string>* options) const;
    /// The running core (empty: none). From now on a change of the setting reaches it.
    void Attach(SetCoreOption set_option);

    enum class Result { On, Off, NoCore, NoStereo };
    /// PadFilter's stereo event: Geometry 3D on if it was off, else off; kept as the game's own
    /// value. NoStereo: the core has no 3D (PS1, PSP for now), and nothing is written.
    Result Toggle();

private:
    void Apply(bool on);

    SettingsStore& settings;
    const std::string game;
    std::mutex mutex; ///< set_option
    SetCoreOption set_option;
    int sub_global = 0;
    int sub_game = 0;
};

const char* ToString(StereoScreen::Result result);

} // namespace PSXR::VR
