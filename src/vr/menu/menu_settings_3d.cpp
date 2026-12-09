// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR host3d: see menu_settings_3d.h. Names and tooltips: notes/3D-NAMES.md's approved table
// (Azahar VR's, src/frame_xr/menu/tab_menu.cpp; HUD Depth's and Window Parallax's as the table
// has them). Immersive Mode's tooltip and "Turn up 3D Depth to change it." are the owner's
// (2026-12-09, 3D-NAMES.md); the other lock reason and 3D Depth's "Off" are drafts.

#include "vr/menu/menu_settings_3d.h"

#include <algorithm>
#include <utility>

#include "vr/settings_keys.h"

namespace PSXR::VR::UI {

namespace {

SettingRow Base(SettingId id, const char* key, RowKind kind, const char* label, const char* tooltip,
                Stored stored, double default_value) {
    SettingRow row;
    row.id = id;
    row.key = key;
    row.section = MenuSection::Display;
    row.kind = kind;
    row.label = label;
    row.tooltip = tooltip;
    row.stored = stored;
    row.default_value = default_value;
    row.scope = Scope::PerGame;
    return row;
}

SettingRow Slider(SettingId id, const char* key, const char* label, const char* tooltip,
                  double default_value, double minimum, double maximum, double step,
                  const char* unit) {
    SettingRow row = Base(id, key, RowKind::Slider, label, tooltip, Stored::Int, default_value);
    row.minimum = minimum;
    row.maximum = maximum;
    row.step = step;
    row.unit = unit;
    return row;
}

} // namespace

void AddThreeDRows(std::vector<SettingRow>& rows) {
    using enum SettingId;
    rows.push_back(Base(ThreeDHeader, "", RowKind::Header, "Stereoscopic 3D", "", Stored::Bool, 0));
    {
        SettingRow row = Slider(ThreeDDepth, Keys::kThreeDDepth, "3D Depth", "How strong the 3D is.",
                                Keys::kThreeDDepthDefault, 0, 100, 5, "%");
        row.zero_label = "Off";
        rows.push_back(std::move(row));
    }
    {
        SettingRow row = Base(ThreeDConversion, Keys::kThreeDConversion, RowKind::Segmented,
                              "3D Conversion",
                              "Adds 3D to games that show both eyes the same picture.", Stored::Int,
                              Keys::kThreeDConversionDefault);
        row.options = {{"Off", Keys::kThreeDOff, {}},
                       {"Z-Buffer 3D", Keys::kThreeDZBuffer,
                        "Fast, but edges around objects can smear."},
                       {"Geometry 3D", Keys::kThreeDGeometry, "Cleaner edges, but uses more GPU."}};
        rows.push_back(std::move(row));
    }
    rows.push_back(Base(WindowParallax, Keys::kWindowParallax, RowKind::Switch, "Window Parallax",
                        "Moving your head sideways slides near things against far ones, like "
                        "looking through a window.",
                        Stored::Bool, Keys::kWindowParallaxDefault ? 1.0 : 0.0));
    rows.push_back(Slider(HudDepth, Keys::kHudDepth, "HUD Depth",
                          "How far in front of or behind the screen the HUD sits.",
                          Keys::kHudDepthDefault, -50, 50, 10, ""));
    rows.push_back(Slider(Convergence, Keys::kConvergence, "Convergence",
                          "Moves the whole 3D picture closer or farther.",
                          Keys::kConvergenceDefault, -100, 100, 10, ""));
    rows.push_back(Slider(ThreeDFov, Keys::kThreeDFov, "3D Field of View",
                          "Shows more of the 3D world. 2D and the HUD stay the same.",
                          Keys::kThreeDFovDefault, 100, 160, 10, ""));
    {
        SettingRow row = Base(DominantEye, Keys::kDominantEye, RowKind::Segmented, "Dominant Eye",
                              "Which eye sees the picture unshifted.", Stored::Int,
                              Keys::kDominantBoth);
        row.options = {{"Both Eyes", Keys::kDominantBoth, "Both eyes shift a little."},
                       {"Left", Keys::kDominantLeft, {}},
                       {"Right", Keys::kDominantRight, {}}};
        rows.push_back(std::move(row));
    }
    {
        // Owner's tooltip (2026-12-09); Azahar's row has its own kinds (Wide, Full), PSXR's is Off / On.
        SettingRow row = Base(ImmersiveMode, Keys::kImmersiveMode, RowKind::Segmented,
                              "Immersive Mode",
                              "Draws the game world around you: turn your head to look around it.",
                              Stored::Bool, Keys::kImmersiveModeDefault ? 1.0 : 0.0);
        row.section = MenuSection::Immersive;
        row.options = {{"Off", 0.0, {}}, {"On", 1.0, {}}};
        rows.push_back(std::move(row));
    }
}

bool IsThreeDTuning(SettingId id) {
    switch (id) {
    case SettingId::ThreeDConversion:
    case SettingId::Convergence:
    case SettingId::HudDepth:
    case SettingId::DominantEye:
    case SettingId::ThreeDFov:
    case SettingId::WindowParallax:
        return true;
    default:
        return false;
    }
}

int ThreeDKind(const SettingState& state) {
    if (state.Get(SettingId::ThreeDDepth) <= 0.0) {
        return Keys::kThreeDOff;
    }
    const ThreeDCaps& caps = state.three_d;
    if (caps.known && caps.geometry != caps.zbuffer) {
        return caps.geometry ? Keys::kThreeDGeometry : Keys::kThreeDZBuffer;
    }
    if (caps.known && !caps.geometry) {
        return Keys::kThreeDOff; // a core with no 3D
    }
    return static_cast<int>(state.Get(SettingId::ThreeDConversion));
}

bool ThreeDShown(const SettingRow& row, const SettingState& state) {
    if (row.id != SettingId::ThreeDConversion || !state.three_d.known) {
        return true;
    }
    return state.three_d.geometry && state.three_d.zbuffer;
}

Lock ThreeDLock(const SettingRow& row, const SettingState& state) {
    if (row.id == SettingId::ImmersiveMode) {
        return state.three_d.known && !state.three_d.immersive_ok ? Lock::NoImmersive
                                                                  : Lock::None;
    }
    if (!IsThreeDTuning(row.id)) {
        return Lock::None;
    }
    if (state.Get(SettingId::ThreeDDepth) <= 0.0) {
        return Lock::No3D;
    }
    if (row.id == SettingId::ThreeDConversion) {
        return Lock::None;
    }
    const ThreeDCaps& caps = state.three_d;
    const int kind = ThreeDKind(state);
    if (kind == Keys::kThreeDOff) {
        return Lock::Not3DMode;
    }
    if (kind == Keys::kThreeDZBuffer) {
        // The host makes the eyes: everything but the 3D world's field of view, which only the
        // core's own drawing can change.
        return row.id == SettingId::ThreeDFov ? Lock::Not3DMode : Lock::None;
    }
    // Geometry 3D: the core draws the eyes, a row works where the core has its option.
    bool ok = true;
    switch (row.id) {
    case SettingId::Convergence:
        ok = caps.geometry_convergence;
        break;
    case SettingId::HudDepth:
        ok = caps.geometry_hud_depth;
        break;
    case SettingId::DominantEye:
        ok = caps.geometry_dominant_eye;
        break;
    case SettingId::ThreeDFov:
        ok = caps.geometry_fov;
        break;
    case SettingId::WindowParallax:
        ok = false; // no core takes the head's move yet
        break;
    default:
        break;
    }
    return ok ? Lock::None : Lock::Not3DMode;
}

std::string ExplainThreeDLock(Lock lock) {
    switch (lock) {
    case Lock::No3D:
        return "Turn up 3D Depth to change it.";
    case Lock::Not3DMode:
        return "This game's 3D can't change this.";
    default:
        break;
    }
    return {};
}

void ThreeDOptions(const SettingRow& row, const SettingState& state,
                   std::vector<SettingOption>* options) {
    if (row.id != SettingId::ThreeDConversion || !state.three_d.known) {
        return;
    }
    const ThreeDCaps& caps = state.three_d;
    std::erase_if(*options, [&](const SettingOption& o) {
        if (o.value == Keys::kThreeDOff) {
            return false;
        }
        // A 2D game: no 3D to convert (its layers have the Diorama's rows below instead).
        if (!caps.has_3d) {
            return true;
        }
        return (o.value == Keys::kThreeDZBuffer && !caps.zbuffer) ||
               (o.value == Keys::kThreeDGeometry && !caps.geometry);
    });
}

} // namespace PSXR::VR::UI
