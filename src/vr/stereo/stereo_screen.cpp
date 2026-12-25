// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/stereo/stereo_screen.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "vr/dynamic_res.h"
#include "vr/dynamic_resolution_link.h"
#include "vr/log.h"
#include "vr/menu/menu_settings.h"
#include "vr/settings_keys.h"
#include "vr/stereo/eye_convergence.h"
#include "vr/stereo/immersive_resolution.h"
#include "vr/stereo/texture_filter.h"
#include "video_core/vr_hud_spacing.h" // PSXR n-immersive

namespace PSXR::VR {

namespace {

/// Every key a 3D setting is kept under (the global one; each has the game's own too).
constexpr const char* kWatched[] = {
    Keys::kGameType,
    Keys::kThreeDConversion, Keys::kGeometry3D, Keys::kThreeDDepth,   Keys::kConvergence,
    Keys::kHudDepth,         Keys::kDominantEye, Keys::kThreeDFov,    Keys::kWindowParallax,
    Keys::kDisplay,          Keys::kImmersiveMode,
    // PSXR picture: Internal Resolution (each console's; a game only reads its own).
    Keys::kInternalResolutionPs1, Keys::kInternalResolutionPs2, Keys::kInternalResolutionPsp,
    Keys::kTextureFilterPs1, Keys::kTextureFilterPs2, Keys::kTextureFilterPsp,
    // PSXR next-scale: World Scale (<prefix>_world_scale; the eased value goes by
    // PSXR_GET_WORLD_SCALE, vr/stereo/world_scale.h).
    Keys::kWorldScale,
    // PSXR n-immersive
    Keys::kCameraPullback, Keys::kHudSpacingX, Keys::kHudSpacingY,
    // Followed by the frame passes (vr/stereo/eye_convergence.h), Poll sends what comes of it.
    Keys::kEyeTrackedConvergence, Keys::kEyeConvergenceSpeed,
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

std::string WorldScaleOption(const SettingsStore& settings, const std::string& game) {
    const double v = DoubleFor(settings, game, Keys::kWorldScale, Keys::kWorldScaleDefault);
    const double p = std::isfinite(v) ? std::clamp(v, 10.0, 400.0) : Keys::kWorldScaleDefault;
    char text[16];
    std::snprintf(text, sizeof text, "%g", std::round(p * 10.0) / 10.0); // "100", "87.3"
    return text;
}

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
    if (!game.empty()) {
        settings.Erase(UI::PerGameKey(Keys::kSeen3DOld, game));
        seen_3d = known_3d = settings.GetBool(UI::PerGameKey(Keys::kSeen3D, game), false);
    }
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
    if (live_sent && core.set_live) {
        core.set_live(std::nullopt);
    }
    EyeConvergence::SetRows({});
    EyeConvergence::SetGeometry({});
}

void StereoScreen::MigrateOldSwitch() {
    // Geometry 3D's switch (vr-stereo) becomes 3D Depth on (Geometry 3D), once; Display's
    // Immersive becomes Immersive Mode On.
    const auto migrate_switch = [&](const std::string& old_key, const std::string& depth_key,
                                    const std::string& conversion_key, bool erase) {
        SettingValue v;
        if (!settings.Get(old_key, &v)) {
            return;
        }
        const bool on = settings.GetBool(old_key, false);
        if (on || erase) {
            if (!erase || !settings.Get(depth_key, &v)) {
                settings.Set(depth_key, static_cast<int64_t>(on ? Keys::kThreeDDepthOn : 0));
            }
            if (on) {
                settings.Set(conversion_key, static_cast<int64_t>(Keys::kThreeDGeometry));
            }
        }
        if (erase) {
            settings.Erase(old_key);
        } else if (on) {
            settings.Set(old_key, false);
        }
    };
    const auto migrate_display = [&](const std::string& old_key, const std::string& new_key,
                                     bool erase) {
        SettingValue v;
        if (!settings.Get(old_key, &v)) {
            return;
        }
        const bool immersive =
            settings.GetInt(old_key, Keys::kDisplayStereoScreen) == Keys::kDisplayImmersive;
        if (immersive || erase) {
            settings.Set(new_key, immersive);
        }
        if (erase) {
            settings.Erase(old_key);
        } else if (immersive) {
            settings.Set(old_key, static_cast<int64_t>(Keys::kDisplayStereoScreen));
        }
    };
    if (!game.empty()) {
        migrate_switch(UI::PerGameKey(Keys::kGeometry3D, game), UI::PerGameKey(Keys::kThreeDDepth, game),
                       UI::PerGameKey(Keys::kThreeDConversion, game), true);
        migrate_display(UI::PerGameKey(Keys::kDisplay, game),
                        UI::PerGameKey(Keys::kImmersiveMode, game), true);
    }
    if (settings.GetBool(Keys::kGeometry3D, false)) {
        migrate_switch(Keys::kGeometry3D, Keys::kThreeDDepth, Keys::kThreeDConversion, false);
    }
    migrate_display(Keys::kDisplay, Keys::kImmersiveMode, false);
    // Immersive Mode is each game's own: a value for every game (an older build's, or the old
    // Display's) is dropped, so a game never given it starts on the screen.
    settings.Erase(Keys::kImmersiveMode);
}

int StereoScreen::Number(const char* key, int fallback) const {
    return static_cast<int>(IntFor(settings, game, key, fallback));
}

StereoScreen::Mode StereoScreen::Chosen() const {
    if (Number(Keys::kThreeDDepth, Keys::kThreeDDepthDefault) <= 0) {
        return Mode::Off; // 3D Depth Off: plain 2D
    }
    const int stored = std::clamp(Number(Keys::kThreeDConversion, Keys::kThreeDConversionDefault), 0, 2);
    std::scoped_lock lock{mutex};
    // A 2D game (the core's <prefix>_has_3d read-back "false"): no 3D to convert; its layers have
    // the Diorama instead (the menu offers only Off for it too).
    if (!GameHas3D()) {
        return Mode::Off;
    }
    if (core.values) {
        const bool geometry = HasGeometry();
        const bool zbuffer = HasZBuffer();
        // One kind only: 3D Depth is its switch.
        if (geometry != zbuffer) {
            return geometry ? Mode::Geometry : Mode::ZBuffer;
        }
        if (!geometry && (CoreHas(kPs1Option, {}) || CoreHas(kPs2Option, {}) ||
                          CoreHas(kPspOption, {}) || CoreHas(kDepthOption, {}))) {
            return Mode::Off;
        }
    }
    return static_cast<Mode>(stored);
}

bool StereoScreen::GameHas3D() const {
    switch (GameTypeOf(settings, game)) {
    case Keys::kGameType2D:
        return false;
    case Keys::kGameType3D:
        return true;
    default:
        return !core.read_back || core.read_back(prefix + "_has_3d") != "false";
    }
}

bool StereoScreen::ImmersiveActive() const {
    if (!ImmersiveModeOn(settings, game)) {
        return false;
    }
    std::scoped_lock lock{mutex};
    return core.read_back && core.read_back(prefix + "_immersive_ok") == "true" &&
           GameTypeOf(settings, game) != Keys::kGameType2D;
}

bool StereoScreen::HasZBuffer() const {
    // Every core that lists psxr_depth sends its depth (PPSSPP since psxr/psp-depth: only on frames
    // with a 3D scene; the host eases between the shifted and the flat picture).
    return CoreHas(kDepthOption, kOn);
}

bool StereoScreen::HasGeometry() const {
    return console == "PS1"   ? CoreHas(kPs1Option, "geometry")
           : console == "PSP" ? CoreHas(kPspOption, "stereo")
                              : CoreHas(kPs2Option, kOn);
}

bool StereoScreen::HasImmersive() const {
    return console == "PS1"   ? CoreHas(kPs1Immersive, kOn)
           : console == "PSP" ? CoreHas(kPspOption, "immersive")
                              : CoreHas(kPs2Immersive, kOn);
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
        // Immersive is drawn an eye at a time too: the core then puts each eye half the headset's IPD
        // from the head camera (psxr_stereo.h), and 3D Depth and Convergence don't apply.
        o[kPs1Option] = geometry || immersive ? "geometry" : zbuffer ? "zbuffer" : kOff;
        o[kPs1Immersive] = immersive ? kOn : kOff;
        // Known as a 3D game from an earlier time: its fields and menus are in 3D from the start.
        const int type = GameTypeOf(settings, game);
        o[prefix + "_game_type"] = type == Keys::kGameType2D                ? "2d"
                                   : type == Keys::kGameType3D || known_3d ? "3d"
                                                                           : "auto";
    } else if (console == "PSP") {
        o[kPspOption] = immersive ? "immersive" : geometry ? "stereo" : kOff;
    } else {
        // Immersive: each eye from its own place where the core knows the game's world scale
        // (GSPsxrEyes.h); 3D Depth and Convergence don't apply. Else both eyes get one picture.
        const bool eyes = immersive && core.read_back &&
                          core.read_back(prefix + "_immersive_3d") == "true";
        o[kPs2Option] = geometry || eyes ? kOn : kOff;
        o[kPs2Immersive] = immersive ? kOn : kOff; // psxr/ps2-immersive: games with a camera profile
    }
    o[kDepthOption] = zbuffer ? kOn : kOff;
    // Geometry 3D's tuning, for the core's own drawing.
    const int depth = Number(Keys::kThreeDDepth, Keys::kThreeDDepthDefault);
    const int convergence = Number(Keys::kConvergence, Keys::kConvergenceDefault);
    const float max_shift = max_shift_fn ? TakenMaxShift() : 1.0f;
    o[prefix + "_stereo_separation"] =
        Snap(prefix + "_stereo_separation", GeometrySeparation(depth, convergence, max_shift));
    o[prefix + "_stereo_convergence"] = Snap(prefix + "_stereo_convergence", convergence);
    o[prefix + "_hud_depth"] =
        Snap(prefix + "_hud_depth", Number(Keys::kHudDepth, Keys::kHudDepthDefault));
    o[prefix + "_3d_fov"] = Snap(prefix + "_3d_fov", Number(Keys::kThreeDFov, Keys::kThreeDFovDefault));
    // Internal Resolution: the setting, two steps more while Immersive runs (Azahar's
    // AdjustResolution); back to the setting when it stops.
    {
        const int scale = ScaleFor(immersive);
        auto [key, value] = InternalResolutionOption(console, scale);
        o[key] = value;
        g_drawn_scale.store(static_cast<uint32_t>(scale), std::memory_order_relaxed); // Stats
    }
    for (auto& [key, value] : TextureFilterCoreOptions(
             console, Number(TextureFilterKey(console), Keys::kTextureFilterDefault))) {
        o[key] = value;
    }
    // PSXR next-scale: World Scale, the percent as stored (a grip's value is exact, not a stop):
    // what a core uses where the frontend doesn't answer PSXR_GET_WORLD_SCALE.
    o[prefix + "_world_scale"] = WorldScaleOption(settings, game);
    // PSXR n-immersive: Camera Pullback (cm) and HUD Spacing (%), as they are (a core may list fewer steps).
    const auto whole = [&](const char* key, double fallback, double least, double most) {
        const double v = DoubleFor(settings, game, key, fallback);
        return std::to_string(std::lround(std::isfinite(v) ? std::clamp(v, least, most) : fallback));
    };
    o[prefix + "_camera_pullback"] = whole(Keys::kCameraPullback, Keys::kCameraPullbackDefault,
                                           Keys::kCameraPullbackMin, Keys::kCameraPullbackMax);
    for (const auto& [axis, key] : {std::pair{"_hud_spacing_x", Keys::kHudSpacingX},
                                    std::pair{"_hud_spacing_y", Keys::kHudSpacingY}}) {
        o[prefix + axis] = whole(key, Keys::kHudSpacingDefault, VideoCore::HudSpacing::kMinSpacing,
                                 VideoCore::HudSpacing::kMaxSpacing);
    }
    const int dominant = Number(Keys::kDominantEye, Keys::kDominantBoth);
    o[prefix + "_dominant_eye"] = dominant == Keys::kDominantLeft    ? "left"
                                  : dominant == Keys::kDominantRight ? "right"
                                                                     : "both";
    // On, the core asks where the head is each frame (PSXR_GET_HEAD_OFFSET; PS2: PsxrVrHost.cpp).
    o[prefix + "_window_parallax"] =
        geometry && Number(Keys::kWindowParallax, Keys::kWindowParallaxDefault ? 1 : 0) != 0 ? kOn : kOff;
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
    const Mode mode = Chosen();
    std::scoped_lock lock{mutex};
    // Immersive needs the core's word for the game, which comes once it runs: it starts without.
    for (auto& [key, value] : OptionsFor(mode, false)) {
        options->emplace(key, value);
    }
}

void StereoScreen::Attach(CoreAccess access) {
    {
        std::scoped_lock lock{mutex};
        core = std::move(access);
        sent.clear();
        live_sent.reset();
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

float StereoScreen::TakenMaxShift() const {
    // The value Apply's watch took last (within 2 % of the live one); the live one the first time.
    if (last_max_shift <= 0.0f) {
        last_max_shift = max_shift_fn();
    }
    return last_max_shift;
}

int StereoScreen::ResolutionScale(bool immersive) const {
    std::scoped_lock lock{mutex};
    return ScaleFor(immersive);
}

int StereoScreen::BaseScale() const {
    const InternalResolutionKey r = InternalResolutionFor(console);
    return std::clamp(Number(r.key, r.fallback), 1, r.max);
}

int StereoScreen::ScaleFor(bool immersive) const {
    const int ceiling = ImmersiveResolution(BaseScale(), immersive);
    const int drop = drop_fn ? std::max(0, drop_fn()) : 0;
    return std::max(1, ceiling - drop); // down to 1x while the GPU cannot keep up (dynamic_res.cpp)
}

void StereoScreen::SetResolutionDrop(std::function<int()> drop,
                                     std::function<void(int scale)> took_effect) {
    {
        std::scoped_lock lock{mutex};
        drop_fn = std::move(drop);
        took_effect_fn = std::move(took_effect);
    }
    Apply();
}

void StereoScreen::ResolutionDropChanged() {
    Apply();
}

void StereoScreen::AttachDynamicResolution() {
    {
        std::scoped_lock lock{mutex};
        dynamic_res = true;
        last_drop = DynamicResolution::Drop();
    }
    SetResolutionDrop([] { return DynamicResolution::Drop(); },
                      [](int scale) { DynamicResolution::Applied(scale); });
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
        const ZBufferSettings z = ZBufferFor(mode, immersive);
        zbuffer_sink(z);
        // PSXR next-rows: what Z-Buffer 3D draws with, each time it changes.
        char line[160];
        std::snprintf(line, sizeof line,
                      "%s, depth %d%%, convergence %d, HUD depth %d, dominant eye %d, window "
                      "parallax %s",
                      z.on ? "on" : "off", z.depth_pct, z.convergence, z.hud_depth,
                      static_cast<int>(z.dominant), z.parallax ? "on" : "off");
        if (zbuffer_logged != line) {
            zbuffer_logged = line;
            VR_LOG_INFO("3D: Z-Buffer 3D %s", line);
        }
    }
    if (!core.set) {
        return;
    }
    const std::map<std::string, std::string> options = OptionsFor(mode, immersive);
    PublishEyes(mode, immersive, options);
    for (const auto& [key, value] : options) {
        auto it = sent.find(key);
        if (it != sent.end() && it->second == value) {
            continue;
        }
        if (live_sent && !core.set_live && key == prefix + "_stereo_convergence") {
            sent[key] = value; // the eyes have the option: it goes there when they let go
            continue;
        }
        if (core.set(key, value)) {
            sent[key] = value;
            VR_LOG_INFO("3D: %s = %s", key.c_str(), value.c_str());
            if (took_effect_fn && key == InternalResolutionOption(console, 1).first) {
                took_effect_fn(ScaleFor(immersive));
            }
        }
    }
    if (core.set_hmd) {
        core.set_hmd(immersive);
    }
}

bool StereoScreen::CanFollowEyes() const {
    // The PS2's options reload its settings: only with a way round them (PsxrVrHost.cpp). The
    // libretro core of it has none.
    return CoreHas(prefix + "_stereo_convergence", {}) && (core.set_live || prefix != "armsx2");
}

void StereoScreen::PublishEyes(Mode mode, bool immersive,
                               const std::map<std::string, std::string>& options) const {
    using EyeConvergence::Geometry;
    const auto number = [&](const char* suffix) {
        const auto it = options.find(prefix + suffix);
        return it == options.end() ? 0.0f : static_cast<float>(std::atoi(it->second.c_str()));
    };
    Geometry g;
    if (mode == Mode::Geometry && !immersive && CanFollowEyes()) {
        const float separation = number("_stereo_separation") / 100.0f;
        g.kind = prefix == "armsx2" ? Geometry::Kind::Depth : Geometry::Kind::Offset;
        g.rest = number("_stereo_convergence");
        g.far_shift = 0.02f * separation; // GSRendererHW.cpp: 0.02 of the clip space's 2, each eye
        const float max_shift = max_shift_fn ? TakenMaxShift() : 1.0f;
        g.most = std::max(0.0f, 0.5f * max_shift - kSeparationPerEye * separation) /
                 DepthShift::kMaxConvergencePerEye * 100.0f;
    }
    EyeConvergence::SetGeometry(g);
    EyeConvergence::Rows rows;
    rows.on = !immersive && (mode == Mode::ZBuffer || g.kind != Geometry::Kind::None) &&
              BoolFor(settings, game, Keys::kEyeTrackedConvergence, Keys::kEyeTrackedConvergenceDefault);
    rows.speed = Number(Keys::kEyeConvergenceSpeed, Keys::kEyeConvergenceSpeedDefault);
    EyeConvergence::SetRows(rows);
}

void StereoScreen::SendLive(std::optional<float> live) {
    if (!core.set) {
        return;
    }
    // Not logged and not in the settings. The dead band keeps a still gaze's noise from the core.
    if (core.set_live) {
        if (live && live_sent && std::abs(*live - *live_sent) < 0.3f) {
            return;
        }
        core.set_live(live);
        live_sent = live;
        return;
    }
    const std::string key = prefix + "_stereo_convergence";
    if (!live) {
        const auto it = sent.find(key);
        core.set(key, it != sent.end() ? it->second : "0");
        live_sent.reset();
        return;
    }
    if (live_sent && std::abs(*live - *live_sent) < 0.6f) {
        return;
    }
    const long whole = std::lround(*live);
    if (core.set(key, std::to_string(whole))) {
        live_sent = static_cast<float>(whole);
    }
}

void StereoScreen::Poll() {
    if (const std::optional<float> live = EyeConvergence::Live(); live || live_sent) {
        std::scoped_lock lock{mutex};
        SendLive(live);
    }
    bool changed = false;
    bool first_3d = false;
    {
        std::scoped_lock lock{mutex};
        std::string rb;
        if (core.read_back) {
            const std::string has_3d = core.read_back(prefix + "_has_3d");
            // The PS1 core goes by the picture (picture_3d.h) and can take it back after a 2D game's
            // scene in 3D: kept for the next time once it says that it is one for good.
            const bool ps1 = console == "PS1";
            if (!known_3d && (ps1 ? core.read_back(prefix + "_known_3d") == "true" : has_3d == "true")) {
                known_3d = true;
                first_3d = true;
            }
            seen_3d = known_3d || (has_3d == "true") || (seen_3d && !ps1);
            rb = has_3d + "/" + core.read_back(prefix + "_immersive_ok") + "/" +
                 core.read_back(prefix + "_immersive_3d") + "/" + core.read_back(prefix + "_immersive_window");
        }
        const float ms = max_shift_fn ? max_shift_fn() : 1.0f;
        // The headset's measured eye distance wanders a little: a new value only past 2 % (on the
        // Frame the separation went 190, 200, 190 several times a second, each a new GS setup).
        if (rb != last_read_back || std::abs(ms - last_max_shift) > 0.02f * std::max(last_max_shift, 0.01f)) {
            last_read_back = rb;
            last_max_shift = ms;
            changed = true;
        }
        if (dynamic_res && drop_fn) {
            const int drop = drop_fn();
            if (drop != last_drop) {
                last_drop = drop;
                changed = true;
            }
        }
    }
    if (dynamic_res) {
        // PSXR next-rows: Dynamic Resolution's ceiling and floor are this game's (the setting, two
        // more in Immersive), and the factor the core was told.
        const bool immersive = ImmersiveActive();
        const int base = BaseScale();
        DynamicRes::NoteFactor(settings.GetBool(Keys::kDynamicResolution, Keys::DynamicResolutionDefault()),
                               base, ImmersiveResolution(base, immersive),
                               static_cast<int>(g_drawn_scale.load(std::memory_order_relaxed)),
                               ImmersiveResolution(4, immersive) - 4, InternalResolutionFor(console).max);
    }
    changed |= first_3d;
    if (first_3d && !game.empty()) {
        const std::string key = UI::PerGameKey(Keys::kSeen3D, game);
        if (!settings.GetBool(key, false)) {
            settings.Set(key, true);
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
    c.geometry = HasGeometry();
    c.zbuffer = HasZBuffer();
    c.immersive = HasImmersive();
    if (core.read_back) {
        // What the game can do, not the scene on screen: a 3D game's videos and title screens are 2D
        // too. A core without layers (PS2) has no Diorama to offer instead, so it keeps the rows.
        // The game's own Game Type goes over all of it.
        const int type = GameTypeOf(settings, game);
        c.has_3d = type == Keys::kGameType3D ||
                   (type != Keys::kGameType2D && (seen_3d || !CoreHas("psxr_layers", {}) || GameHas3D()));
        c.immersive_ok =
            type != Keys::kGameType2D && core.read_back(prefix + "_immersive_ok") == "true";
    }
    // PSXR next-scale: a core with World Scale, and (PS2) a game whose Immersive has a scale.
    c.immersive_eyes = !(core.read_back && core.read_back(prefix + "_immersive_3d") == "false");
    c.world_scale = CoreHas(prefix + "_world_scale", {}) && c.immersive_eyes;
    const std::string window = core.read_back ? core.read_back(prefix + "_immersive_window") : std::string();
    c.immersive_window = !window.empty();
    c.immersive_window_sizes = window == "true";
    c.camera_pullback = CoreHas(prefix + "_camera_pullback", {});
    c.hud_spacing = CoreHas(prefix + "_hud_spacing_x", {}) && CoreHas(prefix + "_hud_spacing_y", {});
    c.geometry_depth = CoreHas(prefix + "_stereo_separation", {});
    c.geometry_convergence = CoreHas(prefix + "_stereo_convergence", {});
    c.geometry_hud_depth = CoreHas(prefix + "_hud_depth", {});
    c.geometry_dominant_eye = CoreHas(prefix + "_dominant_eye", {});
    c.geometry_fov = CoreHas(prefix + "_3d_fov", {});
    c.geometry_parallax = CoreHas(prefix + "_window_parallax", {});
    c.geometry_eyes = CanFollowEyes();
    return c;
}

StereoScreen::Result StereoScreen::Toggle() {
    // Immersive Mode on and off (owner 2026-12-09: the chord is Immersive's, not the 3D's).
    {
        std::scoped_lock lock{mutex};
        if (!core.set) {
            return Result::NoCore;
        }
        if (!HasImmersive()) {
            VR_LOG_INFO("3D: this core has no Immersive");
            return Result::NoStereo;
        }
    }
    if (game.empty()) {
        return Result::NoStereo; // no game: nothing to keep it for
    }
    const bool on = !ImmersiveModeOn(settings, game);
    settings.Set(UI::PerGameKey(Keys::kImmersiveMode, game), on); // the subscription applies it
    VR_LOG_INFO("3D: toggle, Immersive Mode %s", on ? "On" : "Off");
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
