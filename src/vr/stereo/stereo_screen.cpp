// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/stereo/stereo_screen.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "vr/log.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_keys.h"

namespace PSXR::VR {

namespace {

/// Every key a 3D setting is kept under (the global one; each has the game's own too).
constexpr const char* kWatched[] = {
    Keys::kThreeDConversion, Keys::kGeometry3D, Keys::kThreeDDepth,   Keys::kConvergence,
    Keys::kHudDepth,         Keys::kDominantEye, Keys::kThreeDFov,    Keys::kWindowParallax,
    Keys::kDisplay,
};

/// Geometry 3D's separation at 100%: 1.1% of the picture's width per eye (Azahar's 3D Depth 50).
constexpr float kSeparationPerEye = 0.011f;

std::string PrefixOf(const std::string& console) {
    if (console == "PS1") {
        return "psxr_ps1";
    }
    if (console == "PSP") {
        return "psxr_psp";
    }
    return "armsx2";
}

} // namespace

int GeometrySeparation(int depth, int convergence, float max_shift) {
    int sep = std::clamp(depth, 0, 100) * 2;
    if (max_shift > 0.0f && max_shift < 1.0f) {
        const float conv = std::max(DepthShift::ClampConvergence(convergence), 0) / 100.0f *
                           DepthShift::kMaxConvergencePerEye;
        const float room = 0.5f * max_shift - conv; // per eye
        const int most = room > 0.0f ? static_cast<int>(room / kSeparationPerEye * 100.0f) : 0;
        sep = std::min(sep, most / 10 * 10);
    }
    return std::clamp(sep, 0, 200);
}

StereoScreen::StereoScreen(SettingsStore& settings_, std::string game_, std::string console_)
    : settings(settings_), game(std::move(game_)), console(std::move(console_)),
      prefix(PrefixOf(console)) {
    settings.SetDefault(Keys::kGeometry3D, Keys::kGeometry3DDefault);
    MigrateOldSwitch();
    // The menu writes the global value or the game's own one: either can change what the game uses.
    auto changed = [this](const std::string&, const SettingValue&) { Apply(); };
    for (const char* key : kWatched) {
        subs.push_back(settings.Subscribe(key, changed));
        if (!game.empty()) {
            subs.push_back(settings.Subscribe(UI::PerGameKey(key, game), changed));
        }
    }
}

StereoScreen::~StereoScreen() {
    for (int s : subs) {
        settings.Unsubscribe(s);
    }
}

void StereoScreen::MigrateOldSwitch() {
    // Geometry 3D's switch (vr-stereo) becomes 3D Conversion's Geometry 3D, once.
    SettingValue v;
    if (!game.empty()) {
        const std::string old_key = UI::PerGameKey(Keys::kGeometry3D, game);
        if (settings.Get(old_key, &v)) {
            if (!settings.Get(UI::PerGameKey(Keys::kThreeDConversion, game), &v)) {
                settings.Set(UI::PerGameKey(Keys::kThreeDConversion, game),
                             static_cast<int64_t>(settings.GetBool(old_key, false)
                                                      ? Keys::kThreeDGeometry
                                                      : Keys::kThreeDOff));
            }
            settings.Erase(old_key);
        }
    }
    if (settings.GetBool(Keys::kGeometry3D, false)) {
        if (settings.GetInt(Keys::kThreeDConversion, Keys::kThreeDOff) == Keys::kThreeDOff) {
            settings.Set(Keys::kThreeDConversion, static_cast<int64_t>(Keys::kThreeDGeometry));
        }
        settings.Set(Keys::kGeometry3D, false);
    }
}

int StereoScreen::Number(const char* key, int fallback) const {
    const int64_t global = settings.GetInt(key, fallback);
    if (game.empty()) {
        return static_cast<int>(global);
    }
    return static_cast<int>(settings.GetInt(UI::PerGameKey(key, game), global));
}

StereoScreen::Mode StereoScreen::Chosen() const {
    SettingValue v;
    if (!game.empty()) {
        if (settings.Get(UI::PerGameKey(Keys::kThreeDConversion, game), &v)) {
            return static_cast<Mode>(std::clamp<int64_t>(
                settings.GetInt(UI::PerGameKey(Keys::kThreeDConversion, game), 0), 0, 2));
        }
        if (settings.Get(UI::PerGameKey(Keys::kGeometry3D, game), &v)) {
            return settings.GetBool(UI::PerGameKey(Keys::kGeometry3D, game), false) ? Mode::Geometry
                                                                                     : Mode::Off;
        }
    }
    const int64_t global = settings.GetInt(Keys::kThreeDConversion, Keys::kThreeDOff);
    if (global != Keys::kThreeDOff) {
        return static_cast<Mode>(std::clamp<int64_t>(global, 0, 2));
    }
    return settings.GetBool(Keys::kGeometry3D, false) ? Mode::Geometry : Mode::Off;
}

bool StereoScreen::ImmersiveActive() const {
    if (Number(Keys::kDisplay, Keys::kDisplayStereoScreen) != Keys::kDisplayImmersive) {
        return false;
    }
    std::scoped_lock lock{mutex};
    return core.read_back && core.read_back(prefix + "_immersive_ok") == "true";
}

bool StereoScreen::CoreHas(const std::string& key, const std::string& value) const {
    if (!core.values) {
        return false;
    }
    const std::vector<std::string> v = core.values(key);
    return value.empty() ? !v.empty() : std::find(v.begin(), v.end(), value) != v.end();
}

std::string StereoScreen::Snap(const std::string& key, int value) const {
    // The nearest of the values the core lists (they go in steps of 10).
    std::string best = std::to_string(value);
    if (!core.values) {
        return best;
    }
    int best_d = -1;
    for (const std::string& s : core.values(key)) {
        char* end = nullptr;
        const long n = std::strtol(s.c_str(), &end, 10);
        if (end == s.c_str()) {
            continue;
        }
        const int d = std::abs(static_cast<int>(n) - value);
        if (best_d < 0 || d < best_d) {
            best_d = d;
            best = s;
        }
    }
    return best;
}

std::map<std::string, std::string> StereoScreen::OptionsFor(Mode mode, bool immersive) const {
    std::map<std::string, std::string> o;
    const bool geometry = mode == Mode::Geometry && !immersive;
    const bool zbuffer = mode == Mode::ZBuffer && !immersive;
    if (console == "PS1") {
        o[kPs1Option] = geometry ? "geometry" : zbuffer ? "zbuffer" : kOff;
        o[kPs1Immersive] = immersive ? kOn : kOff;
    } else if (console == "PSP") {
        o[kPspOption] = immersive ? "immersive" : geometry ? "stereo" : kOff;
    } else {
        o[kPs2Option] = geometry ? kOn : kOff;
    }
    o[kDepthOption] = zbuffer ? kOn : kOff;
    // Geometry 3D's tuning, for the core's own drawing.
    const int depth = Number(Keys::kThreeDDepth, Keys::kThreeDDepthDefault);
    const int convergence = Number(Keys::kConvergence, Keys::kConvergenceDefault);
    const float max_shift = max_shift_fn ? max_shift_fn() : 1.0f;
    o[prefix + "_stereo_separation"] =
        Snap(prefix + "_stereo_separation", GeometrySeparation(depth, convergence, max_shift));
    o[prefix + "_stereo_convergence"] = Snap(prefix + "_stereo_convergence", convergence);
    o[prefix + "_hud_depth"] =
        Snap(prefix + "_hud_depth", Number(Keys::kHudDepth, Keys::kHudDepthDefault));
    o[prefix + "_3d_fov"] = Snap(prefix + "_3d_fov", Number(Keys::kThreeDFov, Keys::kThreeDFovDefault));
    const int dominant = Number(Keys::kDominantEye, Keys::kDominantBoth);
    o[prefix + "_dominant_eye"] = dominant == Keys::kDominantLeft    ? "left"
                                  : dominant == Keys::kDominantRight ? "right"
                                                                     : "both";
    // A running core only gets the options it has.
    if (core.values) {
        std::erase_if(o, [&](const auto& kv) { return !CoreHas(kv.first, {}); });
    }
    return o;
}

ZBufferSettings StereoScreen::ZBufferFor(Mode mode, bool immersive) const {
    ZBufferSettings z;
    z.on = mode == Mode::ZBuffer && !immersive;
    z.depth_pct = std::clamp(Number(Keys::kThreeDDepth, Keys::kThreeDDepthDefault), 0, 100);
    z.convergence = std::clamp(Number(Keys::kConvergence, Keys::kConvergenceDefault), -100, 100);
    z.hud_depth = std::clamp(Number(Keys::kHudDepth, Keys::kHudDepthDefault), -50, 50);
    z.dominant = static_cast<DepthShift::DominantEye>(
        std::clamp(Number(Keys::kDominantEye, Keys::kDominantBoth), 0, 2));
    z.parallax = Number(Keys::kWindowParallax, Keys::kWindowParallaxDefault ? 1 : 0) != 0;
    return z;
}

void StereoScreen::AddStartOptions(std::map<std::string, std::string>* options) const {
    std::scoped_lock lock{mutex};
    // Immersive needs the core's word for the game, which comes once it runs: it starts without.
    for (auto& [key, value] : OptionsFor(Chosen(), false)) {
        options->emplace(key, value);
    }
}

void StereoScreen::Attach(CoreAccess access) {
    {
        std::scoped_lock lock{mutex};
        core = std::move(access);
        sent.clear();
        last_read_back.clear();
        last_max_shift = -1.0f;
    }
    if (core.set) {
        Apply();
    }
}

void StereoScreen::Attach(SetCoreOption set_option) {
    CoreAccess access;
    access.set = std::move(set_option);
    Attach(std::move(access));
}

void StereoScreen::SetZBufferSink(std::function<void(const ZBufferSettings&)> sink) {
    {
        std::scoped_lock lock{mutex};
        zbuffer_sink = std::move(sink);
    }
    Apply();
}

void StereoScreen::SetMaxShift(std::function<float()> max_shift) {
    std::scoped_lock lock{mutex};
    max_shift_fn = std::move(max_shift);
}

void StereoScreen::Apply() {
    const Mode mode = Chosen();
    const bool immersive = ImmersiveActive();
    std::scoped_lock lock{mutex};
    if (zbuffer_sink) {
        zbuffer_sink(ZBufferFor(mode, immersive));
    }
    if (!core.set) {
        return;
    }
    for (const auto& [key, value] : OptionsFor(mode, immersive)) {
        auto it = sent.find(key);
        if (it != sent.end() && it->second == value) {
            continue;
        }
        if (core.set(key, value)) {
            sent[key] = value;
            VR_LOG_INFO("3D: %s = %s", key.c_str(), value.c_str());
        }
    }
    if (core.set_hmd) {
        core.set_hmd(immersive);
    }
}

void StereoScreen::Poll() {
    bool changed = false;
    {
        std::scoped_lock lock{mutex};
        std::string rb;
        if (core.read_back) {
            rb = core.read_back(prefix + "_has_3d") + "/" + core.read_back(prefix + "_immersive_ok");
        }
        const float ms = max_shift_fn ? max_shift_fn() : 1.0f;
        if (rb != last_read_back || std::abs(ms - last_max_shift) > 1e-4f) {
            last_read_back = rb;
            last_max_shift = ms;
            changed = true;
        }
    }
    if (changed) {
        Apply();
    }
}

ThreeDCaps StereoScreen::Caps() const {
    std::scoped_lock lock{mutex};
    ThreeDCaps c;
    if (!core.set || !core.values) {
        return c;
    }
    // Known once the core listed its options (SET_VARIABLES, at its start).
    if (!CoreHas(kDepthOption, {}) && !CoreHas(kPs1Option, {}) && !CoreHas(kPs2Option, {}) &&
        !CoreHas(kPspOption, {})) {
        return c;
    }
    c.known = true;
    if (console == "PS1") {
        c.geometry = CoreHas(kPs1Option, "geometry");
    } else if (console == "PSP") {
        c.geometry = CoreHas(kPspOption, "stereo");
    } else {
        c.geometry = CoreHas(kPs2Option, kOn);
    }
    c.zbuffer = CoreHas(kDepthOption, kOn);
    c.immersive = console == "PS1"   ? CoreHas(kPs1Immersive, kOn)
                  : console == "PSP" ? CoreHas(kPspOption, "immersive")
                                     : false;
    if (core.read_back) {
        c.has_3d = core.read_back(prefix + "_has_3d") != "false";
        c.immersive_ok = core.read_back(prefix + "_immersive_ok") == "true";
    }
    c.geometry_depth = CoreHas(prefix + "_stereo_separation", {});
    c.geometry_convergence = CoreHas(prefix + "_stereo_convergence", {});
    c.geometry_hud_depth = CoreHas(prefix + "_hud_depth", {});
    c.geometry_dominant_eye = CoreHas(prefix + "_dominant_eye", {});
    c.geometry_fov = CoreHas(prefix + "_3d_fov", {});
    return c;
}

StereoScreen::Result StereoScreen::Toggle() {
    const Mode now = Chosen();
    Mode next = Mode::Off;
    {
        std::scoped_lock lock{mutex};
        if (!core.set) {
            return Result::NoCore;
        }
    }
    if (now == Mode::Off) {
        bool geometry = true, zbuffer = false;
        {
            std::scoped_lock lock{mutex};
            if (core.values) {
                const ThreeDCaps c = [&] {
                    ThreeDCaps caps;
                    caps.geometry = console == "PS1" ? CoreHas(kPs1Option, "geometry")
                                    : console == "PSP" ? CoreHas(kPspOption, "stereo")
                                                       : CoreHas(kPs2Option, kOn);
                    caps.zbuffer = CoreHas(kDepthOption, kOn);
                    return caps;
                }();
                geometry = c.geometry;
                zbuffer = c.zbuffer;
            } else {
                // A core reached only by its options: it has Geometry 3D if it takes the option.
                geometry = core.set(console == "PS1"   ? kPs1Option
                                    : console == "PSP" ? kPspOption
                                                       : kPs2Option,
                                    kOff);
                if (geometry) {
                    sent.erase(console == "PS1"   ? kPs1Option
                               : console == "PSP" ? kPspOption
                                                  : kPs2Option);
                }
            }
        }
        if (!geometry && !zbuffer) {
            VR_LOG_INFO("3D: this core has no 3D Conversion");
            return Result::NoStereo;
        }
        // The game's last mode, if the core has it; else Geometry 3D, else Z-Buffer 3D.
        const int last = Number(Keys::kThreeDConversionLast, Keys::kThreeDOff);
        if (last == Keys::kThreeDZBuffer && zbuffer) {
            next = Mode::ZBuffer;
        } else if (last == Keys::kThreeDGeometry && geometry) {
            next = Mode::Geometry;
        } else {
            next = geometry ? Mode::Geometry : Mode::ZBuffer;
        }
    }
    const auto write = [&](const char* key, int value) {
        settings.Set(game.empty() ? std::string(key) : UI::PerGameKey(key, game),
                     static_cast<int64_t>(value));
    };
    if (now != Mode::Off) {
        write(Keys::kThreeDConversionLast, static_cast<int>(now));
    }
    // Kept as the game's own value (the global one without a game); the subscription applies it.
    write(Keys::kThreeDConversion, static_cast<int>(next));
    VR_LOG_INFO("3D: toggle, 3D Conversion %s",
                next == Mode::Off ? "Off" : next == Mode::ZBuffer ? "Z-Buffer 3D" : "Geometry 3D");
    return next == Mode::Off ? Result::Off : Result::On;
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
