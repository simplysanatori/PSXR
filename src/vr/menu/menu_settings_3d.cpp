// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR host3d: see menu_settings_3d.h. Names and tooltips: notes/3D-NAMES.md's approved table
// (Azahar VR's, src/frame_xr/menu/tab_menu.cpp; HUD Depth's and Window Parallax's as the table
// has them). The lock reasons are drafts.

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
    rows.push_back(Slider(ThreeDDepth, Keys::kThreeDDepth, "3D Depth", "How strong the 3D is.",
                          Keys::kThreeDDepthDefault, 0, 100, 5, "%"));
    rows.push_back(Slider(Convergence, Keys::kConvergence, "Convergence",
                          "Moves the whole 3D picture closer or farther.",
                          Keys::kConvergenceDefault, -100, 100, 10, ""));
    rows.push_back(Slider(HudDepth, Keys::kHudDepth, "HUD Depth",
                          "How far in front of or behind the screen the HUD sits.",
                          Keys::kHudDepthDefault, -50, 50, 10, ""));
    {
        SettingRow row = Base(DominantEye, Keys::kDominantEye, RowKind::Segmented, "Dominant Eye",
                              "Which eye sees the picture unshifted.", Stored::Int,
                              Keys::kDominantBoth);
        row.options = {{"Both Eyes", Keys::kDominantBoth, "Both eyes shift a little."},
                       {"Left", Keys::kDominantLeft, {}},
                       {"Right", Keys::kDominantRight, {}}};
        rows.push_back(std::move(row));
    }
    rows.push_back(Slider(ThreeDFov, Keys::kThreeDFov, "3D Field of View",
                          "Shows more of the 3D world. 2D and the HUD stay the same.",
                          Keys::kThreeDFovDefault, 100, 160, 10, ""));
    rows.push_back(Base(WindowParallax, Keys::kWindowParallax, RowKind::Switch, "Window Parallax",
                        "Moving your head sideways slides near things against far ones, like "
                        "looking through a window.",
                        Stored::Bool, Keys::kWindowParallaxDefault ? 1.0 : 0.0));
}

bool IsThreeDTuning(SettingId id) {
    switch (id) {
    case SettingId::ThreeDDepth:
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

Lock ThreeDLock(const SettingRow& row, const SettingState& state) {
    if (!IsThreeDTuning(row.id)) {
        return Lock::None;
    }
    const int mode = static_cast<int>(state.Get(SettingId::ThreeDConversion));
    if (mode == Keys::kThreeDOff) {
        return Lock::No3D;
    }
    const ThreeDCaps& caps = state.three_d;
    if (mode == Keys::kThreeDZBuffer) {
        // The host makes the eyes: everything but the 3D world's field of view, which only the
        // core's own drawing can change.
        return row.id == SettingId::ThreeDFov ? Lock::Not3DMode : Lock::None;
    }
    // Geometry 3D: the core draws the eyes, a row works where the core has its option.
    bool ok = true;
    switch (row.id) {
    case SettingId::ThreeDDepth:
        ok = caps.geometry_depth;
        break;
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
        return "Turn on 3D Conversion to change this.";
    case Lock::Not3DMode:
        return "Not available with this 3D Conversion choice for this game.";
    default:
        break;
    }
    return {};
}

const SettingRow* ThreeDRowFor(const SettingRow* row, const SettingState& state) {
    if (row->id != SettingId::ThreeDConversion || !state.three_d.known || !state.three_d.has_3d ||
        state.three_d.geometry == state.three_d.zbuffer) {
        return row;
    }
    // Drafts: the label and On are new; the tooltip is 3D Conversion's (approved).
    const auto one = [row](int mode) {
        SettingRow r = *row;
        r.label = "Stereoscopic 3D";
        r.options = {{"Off", Keys::kThreeDOff, {}}, {"On", static_cast<double>(mode), {}}};
        return r;
    };
    static const SettingRow geometry_only = one(Keys::kThreeDGeometry);
    static const SettingRow zbuffer_only = one(Keys::kThreeDZBuffer);
    return state.three_d.geometry ? &geometry_only : &zbuffer_only;
}

void ThreeDOptions(const SettingRow& row, const SettingState& state,
                   std::vector<SettingOption>* options) {
    if (row.id != SettingId::ThreeDConversion || !state.three_d.known || row.options.size() < 3) {
        return; // the one-mode row (ThreeDRowFor) offers what the core has already
    }
    const ThreeDCaps& caps = state.three_d;
    std::erase_if(*options, [&](const SettingOption& o) {
        if (o.value == Keys::kThreeDOff) {
            return false;
        }
        // A 2D game: no 3D to convert (Diorama is offered here once psxr/diorama lands).
        if (!caps.has_3d) {
            return true;
        }
        return (o.value == Keys::kThreeDZBuffer && !caps.zbuffer) ||
               (o.value == Keys::kThreeDGeometry && !caps.geometry);
    });
}

} // namespace PSXR::VR::UI
