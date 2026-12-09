// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the Mods tab drawn, ported from Azahar VR (origin/steam-frame 5b2071420)
// TabMenu::DrawMods (mods_tab.cpp), DrawCheats (cheats_tab.cpp), DrawModsList, DrawOfferList,
// DrawTextures, DrawPackDownloads, DrawModsDialog and the snackbar (mods_segments.cpp).
//
// One pass both lays out and draws, as Azahar's TabMenu does: with `draw` off nothing is painted
// and only the hits come back (what the beam and the D-Pad can reach). The hits become the VR
// menu's widgets (mods_menu.cpp), so the menu's own pointer, pad focus and tooltips work them.

#pragma once

#include <string>
#include <vector>

#include "vr/menu/list_scroll.h"
#include "vr/menu/md3.h"
#include "vr/mods/mods_view.h"

namespace PSXR::VR::Mods {

/// What a hit does (Azahar's Menu::Id, the Mods tab's).
enum class Id : uint8_t {
    None,
    ModsSegment, ///< index: ModsSegment
    DownloadCheats,
    Cheat, ///< index: CheatsModel::cheats
    CheatsOtherVersion,
    CheatGroup, ///< index: CheatCategories (RC3)
    InstallMods,
    ModsBack,
    Mod,       ///< index: ModsListModel::loaded
    ModRemove, ///< index: loaded
    ModInstall, ///< index: available
    ModNote,    ///< index: available (its notes as the tooltip)
    CustomTextures,
    TexturePreload,
    TexturePack, ///< index: packs
    PackDelete,  ///< index: packs
    DownloadPacks,
    TexturesBack,
    PackDownload, ///< index: downloads
    PackCancel,   ///< index: downloads
    PackNote,     ///< index: downloads
    RestartGame,
    UpdateNote,
    DialogConfirm,
    DialogCancel,
    Scrim, ///< under a dialog: takes the beam, does nothing
    Scrollbar,
};

struct Target {
    Id id = Id::None;
    int index = -1;
    bool operator==(const Target&) const = default;
};

/// A target's place in one int (the menu's widget index), and back.
inline int Encode(Target t) {
    return (static_cast<int>(t.id) << 20) | ((t.index + 1) & 0xFFFFF);
}
inline Target Decode(int v) {
    return {static_cast<Id>(v >> 20), (v & 0xFFFFF) - 1};
}

struct Hit {
    FrameXr::Menu::Rect r;
    Target t;
    std::string tooltip;
    bool disabled = false; ///< shown greyed: only its tooltip (none of the ported rows yet)
};

struct Layout {
    std::vector<Hit> hits;
    float max_scroll = 0.0f;
    float scroll_step = 48.0f;
    FrameXr::Menu::Scrolling::Bar bar{};
    bool dialog = false; ///< a question is up: only its buttons
};

/// What the beam or the D-Pad is on, from the menu's state.
struct Pointing {
    Target hover;
    Target pressed;
};

/// Lays out the tab in `pane` (the menu's pane, right of the rail), and draws it with `draw`.
/// `kit` must have begun a canvas when drawing.
Layout Paint(FrameXr::Menu::Kit& kit, const ModsView& v, const Pointing& p,
             const FrameXr::Menu::Rect& pane, bool draw);

/// The labels of Azahar's LabelFor for the Mods tab's ids.
std::string LabelFor(Id id);

/// The segmented button's labels (Azahar's kModsSegments).
const std::vector<std::string>& SegmentLabels();

/// The segment shown: Textures only where the console has a texture folder the catalogue fills.
ModsSegment ShownSegment(const ModsModel& m, ModsSegment chosen);

} // namespace PSXR::VR::Mods
