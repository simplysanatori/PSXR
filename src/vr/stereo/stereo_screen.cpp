// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/stereo/stereo_screen.h"

#include <utility>

#include "vr/log.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {

StereoScreen::StereoScreen(SettingsStore& settings_, std::string game_)
    : settings(settings_), game(std::move(game_)) {
    settings.SetDefault(Keys::kGeometry3D, Keys::kGeometry3DDefault);
    // The menu writes the global value or the game's own one: either can change what the game uses.
    auto changed = [this](const std::string&, const SettingValue&) { Apply(On()); };
    sub_global = settings.Subscribe(Keys::kGeometry3D, changed);
    if (!game.empty()) {
        sub_game = settings.Subscribe(UI::PerGameKey(Keys::kGeometry3D, game), changed);
    }
}

StereoScreen::~StereoScreen() {
    settings.Unsubscribe(sub_global);
    if (sub_game) {
        settings.Unsubscribe(sub_game);
    }
}

bool StereoScreen::On() const {
    if (!game.empty()) {
        SettingValue own;
        if (settings.Get(UI::PerGameKey(Keys::kGeometry3D, game), &own)) {
            return settings.GetBool(UI::PerGameKey(Keys::kGeometry3D, game), false);
        }
    }
    return settings.GetBool(Keys::kGeometry3D, Keys::kGeometry3DDefault);
}

void StereoScreen::AddStartOptions(std::map<std::string, std::string>* options) const {
    options->emplace(kPs2Option, On() ? kOn : kOff);
}

void StereoScreen::Attach(SetCoreOption set) {
    std::scoped_lock lock{mutex};
    set_option = std::move(set);
}

void StereoScreen::Apply(bool on) {
    std::scoped_lock lock{mutex};
    if (set_option && set_option(kPs2Option, on ? kOn : kOff)) {
        VR_LOG_INFO("stereo: Geometry 3D %s", on ? "on" : "off");
    }
}

StereoScreen::Result StereoScreen::Toggle() {
    const bool on = !On();
    {
        // The core first: one with no 3D gets nothing written for it.
        std::scoped_lock lock{mutex};
        if (!set_option) {
            return Result::NoCore;
        }
        if (!set_option(kPs2Option, on ? kOn : kOff)) {
            VR_LOG_INFO("stereo: this core has no Geometry 3D");
            return Result::NoStereo;
        }
    }
    // Kept as the game's own value (the global one without a game); the subscription applies it
    // again, which changes nothing.
    UI::WriteSetting(settings, UI::SettingId::Geometry3D, on ? 1.0 : 0.0,
                     game.empty() ? UI::Scope::Global : UI::Scope::PerGame, game);
    VR_LOG_INFO("stereo: toggle, Geometry 3D %s", on ? "on" : "off");
    return on ? Result::On : Result::Off;
}

const char* ToString(StereoScreen::Result result) {
    switch (result) {
    case StereoScreen::Result::On:
        return "on";
    case StereoScreen::Result::Off:
        return "off";
    case StereoScreen::Result::NoCore:
        return "no core";
    case StereoScreen::Result::NoStereo:
        return "no 3D in this core";
    }
    return "?";
}

} // namespace PSXR::VR
