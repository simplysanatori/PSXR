// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// The one place that says which parts of the in-game menu a console has. A 3DS game has them all
// but the DS, GBA and Game Boy rows; another console has a row only if the table lists it and the
// console can do what it names, so a new 3DS row stays out of the other consoles' menus until it is
// added here.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/alt_core_types.h"

namespace FrameXr::Menu {

enum class Id : int;
enum class Tab : int;

using CoreCaps = Common::AltCore::Capabilities;

// What no DS, GBA or Game Boy core does yet.
inline constexpr bool kAltAutosave = true; ///< true shows Autosave for these cores

constexpr bool Is3ds(const CoreCaps& core) {
    return core.kind == Common::AltCore::CoreKind::N3DS;
}

/// The driver option a row is; none for any other row.
std::optional<Common::AltCore::DriverOption> OptionOf(Id id);

/// Whether the running game's console has this row of the Position, Settings and Controls tabs
/// (also Swap Screens, Switch to Flat and Load State's Autosave card).
bool RowApplies(Id id, const CoreCaps& core);
bool TabApplies(Tab tab, const CoreCaps& core); ///< Games: see TabShown (tab_menu.h)

/// Another emulator that shares this menu says which rows and tabs its
/// games have: RowApplies and TabApplies ask it first. Null: the rules above (Azahar's).
struct HostRules {
    bool (*row)(Id id, const CoreCaps& core) = nullptr;
    bool (*tab)(Tab tab, const CoreCaps& core) = nullptr;
    /// A lock of the host's own (a Lock at kHostLock or above, its value the host's): its
    /// tooltip.
    std::string (*lock_text)(uint8_t lock) = nullptr;
    /// A row's tooltip for the host's console ("" or null: Azahar's).
    std::string (*explain)(Id id, const CoreCaps& core) = nullptr;
    /// A choice's tooltip for the host's console ("" or null: Azahar's).
    std::string (*explain_option)(Id id, int index, const CoreCaps& core) = nullptr;
    /// Immersive Mode's choices for the host's console (empty or null: Azahar's).
    std::vector<std::string> (*immersive_choices)(const CoreCaps& core) = nullptr;
    /// The shaders the Shader row offers for the host's console, as Shader values (empty or
    /// null: Azahar's ShadersFor).
    std::vector<int> (*shaders)(const CoreCaps& core) = nullptr;
    /// The host locks Dynamic Resolution itself (its floor is not 1x, so the menu adds no
    /// AtLowest of its own).
    bool own_dynamic_resolution_lock = false;
    /// The name of a button of the host's own for the running game, first in the Console section
    /// (Id::HostConsoleButton; "" or null: none).
    std::string (*console_button)() = nullptr;
    /// The first Immersive Mode value that is a Full mode for the host's console: the Settings
    /// rows of the Full modes lock (FullOnly) below it. Azahar's: 2 (Full, and Full's own kinds).
    int full_mode_from = 2;
    /// Texture Filter's choices for the host's console, the row's index their order (empty or
    /// null: Azahar's filters).
    std::vector<std::string> (*texture_filters)(const CoreCaps& core) = nullptr;
    /// Aspect Ratio's choices (Id::ScreenShape), the row's index their order (empty or null:
    /// Azahar's, the 3DS's shape first).
    std::vector<std::string> (*screen_shapes)(const CoreCaps& core) = nullptr;
    /// Edge Fill's choices (Id::DepthEdges), the row's index their order (empty or null: Azahar's,
    /// as depth_edges).
    std::vector<std::string> (*edge_fills)(const CoreCaps& core) = nullptr;
    /// The host draws Shader Custom inside the Diorama's layers too: Shader in Diorama shows
    /// under it.
    bool custom_shader_in_layers = false;
    /// For a host that keeps the Graphics section short: the row this one is behind, one of
    /// Id::More3dSettings, PictureSettings and PerformanceSettings, each a page of the rows behind it.
    /// Id::None: in the section's own list. Null: no pages.
    Id (*behind)(Id id, const CoreCaps& core) = nullptr;
};
void SetHostRules(const HostRules& rules);
/// The host's rules leave out an item drawn for every console (a Main tab tile, the Controls
/// tab's own items, the Games tab's buttons). False without host rules.
bool HostLeavesOut(Id id, const CoreCaps& core);
/// The host's rules show an item Azahar draws for some cores only (Install Cheat File) for
/// this one. False without host rules.
bool HostShows(Id id, const CoreCaps& core);
/// Locks from here up are the host's own (HostRules::lock_text says why).
inline constexpr uint8_t kHostLock = 0x80;
/// The host's texts and choices (empty without them: Azahar's own are used).
std::string HostLockText(uint8_t lock);
std::string HostExplain(Id id, const CoreCaps& core);
std::string HostExplainOption(Id id, int index, const CoreCaps& core);
std::vector<std::string> HostImmersiveChoices(const CoreCaps& core);
std::vector<int> HostShaders(const CoreCaps& core);
bool HostLocksDynamicResolution();
std::string HostConsoleButton();
int HostFullModeFrom();
std::vector<std::string> HostTextureFilters(const CoreCaps& core);
std::vector<std::string> HostScreenShapes(const CoreCaps& core);
std::vector<std::string> HostEdgeFills(const CoreCaps& core);
bool HostDrawsCustomInLayers();
bool HostHasPages();
Id HostBehind(Id id, const CoreCaps& core); ///< Id::None without pages

} // namespace FrameXr::Menu
