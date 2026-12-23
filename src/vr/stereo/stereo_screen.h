// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-stereo, generalised by host3d: the game's 3D. The settings table's 3D Conversion row
// (per game: Off, Z-Buffer 3D, Geometry 3D; vr/menu/menu_settings_3d.cpp) and the rows that tune
// it, plus Display's Immersive, reach each console's core through its options (notes/
// WAVE2-CONTRACT.md):
//   PS2 (ARMSX2):      armsx2_stereo = disabled | enabled
//   PS1 (DuckStation): psxr_ps1_stereo = disabled | geometry | zbuffer; psxr_ps1_immersive
//   PSP (PPSSPP):      psxr_psp_vr = disabled | stereo | immersive
//   every core:        psxr_depth = enabled while Z-Buffer 3D is chosen (the host makes the eyes:
//                      vr/stereo/depth_shift_pass.h, settings through ZBufferSink)
//   Internal Resolution (PSXR picture): psxr_ps1_resolution_scale, ppsspp_internal_resolution,
//   armsx2_upscale, from the console's VR/internal_resolution_* key, two steps more in Immersive
//   (vr/stereo/immersive_resolution.h), less Dynamic Resolution's drop (never under the setting).
//   Geometry 3D's tuning, where the core has the option: <prefix>_stereo_separation (0..200 % of
//   the core's default, 3D Depth x 2, held by IPD / screen width), _stereo_convergence
//   (-100..100), _hud_depth (-50..50), _3d_fov (100..160), _dominant_eye (both | left | right).
// 3D Depth Off is plain 2D; with one kind of 3D in the core, 3D Depth is its switch. The core's
// <prefix>_has_3d and <prefix>_immersive_ok read-backs (SET_VARIABLE) say what the menu offers
// (Caps). PadFilter's stereo event (View, then L3 on the Frame; Menu, then B on Quest / XR Elite)
// switches Immersive Mode (Toggle).
//
// No libretro or OpenXR here: the core is reached through CoreAccess.

#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "vr/settings_store.h"
#include "vr/stereo/depth_shift_pass.h"
#include "vr/stereo/three_d_caps.h"

namespace PSXR::VR {

/// PSXR next-scale: World Scale as a core option's value: the game's own percent, else the global
/// one, clamped to 10..400, to a tenth ("100", "87.3").
std::string WorldScaleOption(const SettingsStore& settings, const std::string& game);

class StereoScreen {
public:
    /// Sets a core option; false when the core has no such option (or no core runs).
    using SetCoreOption = std::function<bool(const std::string& key, const std::string& value)>;
    /// The running core, as the 3D needs it.
    struct CoreAccess {
        SetCoreOption set;
        /// The values the core lists for an option (empty: no such option).
        std::function<std::vector<std::string>(const std::string& key)> values;
        /// A value the core set for its own option (SET_VARIABLE); empty: never.
        std::function<std::string(const std::string& key)> read_back;
        /// Tells the core a headset is there (GET_VIDEO_VIEWS_STATUS HMD) while Immersive runs.
        std::function<void(bool hmd)> set_hmd;
        /// Eye-Tracked Convergence's convergence, each time it moves; none: the option's again. For
        /// a core whose options reload its settings (PCSX2). Empty: `set`, in whole numbers.
        std::function<void(std::optional<float> convergence)> set_live;
    };

    static constexpr const char* kPs2Option = "armsx2_stereo";
    static constexpr const char* kPs1Option = "psxr_ps1_stereo";
    static constexpr const char* kPs1Immersive = "psxr_ps1_immersive";
    static constexpr const char* kPs2Immersive = "armsx2_immersive"; ///< psxr/ps2-immersive
    static constexpr const char* kPspOption = "psxr_psp_vr";
    static constexpr const char* kDepthOption = "psxr_depth";
    static constexpr const char* kOn = "enabled";
    static constexpr const char* kOff = "disabled";

    enum class Mode { Off = 0, ZBuffer = 1, Geometry = 2 };

    /// `game`: the per-game key the menu uses (menu_settings.h PerGameKey). `console`: "PS1",
    /// "PS2", "PSP" (empty: PS2, as before host3d).
    StereoScreen(SettingsStore& settings, std::string game, std::string console = {});
    ~StereoScreen();
    StereoScreen(const StereoScreen&) = delete;
    StereoScreen& operator=(const StereoScreen&) = delete;

    /// The kind of 3D that runs: Off while 3D Depth is Off; the core's one kind if it has one;
    /// else 3D Conversion as the game has it (its own value, else the global one).
    Mode Chosen() const;
    /// The 3D is on (a mode is chosen).
    bool On() const {
        return Chosen() != Mode::Off;
    }
    /// Immersive Mode is On and the core says the game has it.
    bool ImmersiveActive() const;
    /// The core options to start the core with (not over ones already there: the command line's).
    void AddStartOptions(std::map<std::string, std::string>* options) const;
    /// The running core (empty `set`: none). From now on a change of the settings reaches it.
    void Attach(CoreAccess core);
    /// Old form: a core reached only by its options (tests, vr-stereo's callers).
    void Attach(SetCoreOption set_option);
    /// Z-Buffer 3D's settings go here (Runtime::SetZBuffer) whenever they change.
    void SetZBufferSink(std::function<void(const ZBufferSettings&)> sink);
    /// IPD / screen width (Runtime::MaxShift): Geometry 3D's separation is held by it.
    void SetMaxShift(std::function<float()> max_shift);
    /// Dynamic Resolution (the display lane's): `drop` is how many steps under the ceiling (the
    /// setting, two more in Immersive) to draw at, never under the setting; `took_effect` hears the
    /// multiplier each time a new one went to the core. Call ResolutionDropChanged when `drop`'s
    /// answer changes.
    void SetResolutionDrop(std::function<int()> drop, std::function<void(int scale)> took_effect);
    void ResolutionDropChanged();
    /// PSXR next-rows: Dynamic Resolution (vr/dynamic_res.h): Poll gives it VR/dynamic_resolution,
    /// the setting, the ceiling and the factor drawn each frame, and draws at its drop when that
    /// changes.
    void AttachDynamicResolution();
    /// The Internal Resolution multiplier the core is told to draw at now (setting, Immersive's
    /// steps, the drop).
    int ResolutionScale(bool immersive) const;
    /// The core's thread, once a frame: a read-back or the screen's limit changed, the options
    /// follow.
    void Poll();
    /// How long the PS1 core has to call a game 3D for it to be one from the start the next time (tests).
    std::chrono::steady_clock::duration known_after = std::chrono::minutes(5);
    /// What the core can do (the menu's 3D rows).
    ThreeDCaps Caps() const;

    enum class Result { On, Off, NoCore, NoStereo };
    /// PadFilter's stereo event: Immersive Mode on or off, kept as the game's own value. NoStereo:
    /// the core has no Immersive at all, and nothing is written.
    Result Toggle();

    /// The core's option values for the settings now (unit tests; Apply sends them).
    std::map<std::string, std::string> OptionsFor(Mode mode, bool immersive) const;

private:
    void Apply();
    void MigrateOldSwitch();
    void PublishEyes(Mode mode, bool immersive,
                     const std::map<std::string, std::string>& options) const; ///< `mutex` held
    void SendLive(std::optional<float> live); ///< `mutex` held
    bool CanFollowEyes() const;
    int ScaleFor(bool immersive) const; ///< ResolutionScale, `mutex` held
    float TakenMaxShift() const; ///< `mutex` held
    int Number(const char* key, int fallback) const;
    std::string Snap(const std::string& key, int value) const;
    bool CoreHas(const std::string& key, const std::string& value) const;
    bool HasGeometry() const;
    bool HasZBuffer() const;
    bool HasImmersive() const;
    int BaseScale() const; ///< Internal Resolution's setting, in the console's range
    ZBufferSettings ZBufferFor(Mode mode, bool immersive) const;

    SettingsStore& settings;
    const std::string game;
    const std::string console;
    std::string prefix; ///< armsx2, psxr_ps1, psxr_psp
    mutable std::mutex mutex; ///< core, sink, max_shift_fn, sent
    CoreAccess core;
    std::function<void(const ZBufferSettings&)> zbuffer_sink;
    std::string zbuffer_logged; ///< PSXR next-rows: the Z-Buffer 3D settings as logged last
    std::function<float()> max_shift_fn;
    std::function<int()> drop_fn;
    std::function<void(int)> took_effect_fn;
    std::map<std::string, std::string> sent;
    std::string last_read_back;
    std::string last_has_3d; ///< <prefix>_has_3d as Poll read it last
    bool known_3d = false; ///< Keys::kSeen3D: a 3D game since an earlier time, `mutex` held
    bool seen_3d = false;  ///< known_3d, or the core says it is one now, `mutex` held
    std::chrono::steady_clock::time_point has_3d_since{};
    mutable float last_max_shift = -1.0f; ///< the largest shift as taken (2 % dead band)
    bool dynamic_res = false; ///< AttachDynamicResolution
    int last_drop = 0;        ///< the drop Poll saw last, `mutex` held
    std::optional<float> live_sent; ///< Eye-Tracked Convergence's value the core has, `mutex` held
    std::vector<int> subs;
};

const char* ToString(StereoScreen::Result result);

/// Geometry 3D's separation (percent of the core's default: 100 = 1.1% of the picture's width per
/// eye) for 3D Depth `depth` (0..100), held so that a far point's eyes are never farther apart
/// than `max_shift` of the width, with Convergence `convergence` (layer_depth.h).
int GeometrySeparation(int depth, int convergence, float max_shift);

} // namespace PSXR::VR
