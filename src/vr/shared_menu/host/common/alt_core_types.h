// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// SPDX-FileCopyrightText: 2026 PSXR contributors

// PSXR: PSXR's own common/alt_core_types.h for the shared VR menu (src/vr_shared). Azahar VR's
// (c00087c07) names the consoles a game runs on and what each can do; the shared menu reads the
// same names from here. Azahar's kinds stay (the shared files name them) but no PSXR game is one
// of them: PSXR's are PS1, PS2 and PSP. Only what src/vr_shared uses is here.

#pragma once

#include <array>
#include <cstdint>
#include "common/console_group.h"

namespace Common::AltCore {

enum class CoreKind : uint8_t {
    N3DS = 0, // Azahar's: never a PSXR game
    GBA = 1,
    GB = 2,
    NDS = 3,
    DSi = 4,
    PS1 = 16, // PSXR's
    PS2 = 17,
    PSP = 18,
};

struct ScreenMetrics {
    float top_aspect = 4.0f / 3.0f;
    float bottom_aspect = 4.0f / 3.0f;
    bool has_bottom = false; ///< a second screen: none on a PlayStation
    bool equal_screens = false;
    bool top_stereo = false;
    uint32_t touch_width = 0;
    uint32_t touch_height = 0;
    int rotation_deg = 0;
    bool operator==(const ScreenMetrics&) const = default;
};

/// Azahar's second-screen drivers: none in PSXR.
enum class DriverName : uint8_t { None, PokeDaisy, GbaDs };

/// Azahar's driver options (the shared menu counts them): none in PSXR.
enum class DriverOption : uint32_t {
    RotatePages,
    TurnPage,
    MapRefresh,
    AutoRun,
    RunIndoors,
    WildEncounters,
    ReusableTms,
    InstantText,
    TradeEvolutions,
    Hud,
    DarkMode,
    BattleInfo,
    BattleHints,
    OneTapMoves,
    BattleGen5,
    QuickGrid,
    Count,
};

constexpr uint32_t DriverOptionBit(DriverOption option) {
    return 1u << static_cast<uint32_t>(option);
}
constexpr bool OptionEditsGame(DriverOption option) {
    return option >= DriverOption::AutoRun && option <= DriverOption::TradeEvolutions;
}

/// What the running game's console has. The fields are Azahar's; PSXR's adapter
/// (vr/shared_menu/menu_adapter.cpp) fills them for the running core, and its row table, not
/// these fields, says which rows show (core_rows.h SetHostRules).
struct Capabilities {
    CoreKind kind = CoreKind::PS2;
    bool has_stereo_3d = false; ///< 3D Conversion: the running core can draw the game in 3D
    bool has_immersive_modes = false;
    bool has_touch = false;
    bool has_gyro = false;
    bool has_mods = false;
    bool has_texture_packs = false;
    bool has_3ds_cheats = false;
    bool has_alt_cheats = false;
    bool has_flat_mode = true;
    bool has_bfi = false;
    bool has_internal_resolution = true;
    bool has_texture_filter = false;
    bool has_dynamic_resolution = false;
    bool has_render_margin = false;
    bool has_solar_sensor = false;
    bool has_mic_blow = false;
    bool has_lid_close = false;
    bool has_dsi_mode = false;
    bool has_screen_rotation = false;
    bool has_save_import = false;
    bool has_gba_slot = false;
    uint32_t second_screen_choices = 0;
    bool can_edit_game = false;
    bool has_quick_menu = false;
    bool layer_depth = false; ///< the Diorama's rows: the core gives its layers
    bool depth_per_screen = false;
    bool has_pages = false;
    bool is_gbc_color = false;
    DriverName driver = DriverName::None;
    uint32_t driver_options = 0;
    uint32_t driver_options_on = 0;
    ScreenMetrics screens{};
    /// PSXR's own: the rows (bit Menu::Id) and tabs (bit Menu::Tab) the running game shows, as
    /// PSXR's row table (vr/shared_menu/menu_rows.h) sets them; its host rules read them.
    std::array<uint64_t, 16> host_rows{};
    uint32_t host_tabs = 0;
    bool operator==(const Capabilities&) const = default;

    static constexpr Capabilities ForPS1() {
        Capabilities c{};
        c.kind = CoreKind::PS1;
        return c;
    }
    static constexpr Capabilities ForPS2() {
        Capabilities c{};
        c.kind = CoreKind::PS2;
        return c;
    }
    static constexpr Capabilities ForPSP() {
        Capabilities c{};
        c.kind = CoreKind::PSP;
        c.screens.top_aspect = 480.0f / 272.0f;
        return c;
    }
};

/// A screen in the console's own pixels: the steps of Internal Resolution are its multiples.
struct ScreenPixels {
    int width = 0;
    int height = 0;
};

constexpr ScreenPixels OwnPixels(CoreKind kind) {
    switch (kind) {
    case CoreKind::PS1:
        return {320, 240};
    case CoreKind::PSP:
        return {480, 272};
    case CoreKind::PS2:
        return {640, 448};
    default:
        return {640, 448};
    }
}

constexpr bool IsDs(CoreKind kind) {
    return kind == CoreKind::NDS || kind == CoreKind::DSi;
}

/// The group of settings a console's games read and write.
constexpr Settings::ConsoleGroup GroupOf(CoreKind kind) {
    switch (kind) {
    case CoreKind::PS1:
        return Settings::ConsoleGroup::PS1;
    case CoreKind::PSP:
        return Settings::ConsoleGroup::PSP;
    default:
        return Settings::ConsoleGroup::PS2;
    }
}

constexpr uint32_t SecondScreenBit(uint32_t choice) {
    return 1u << choice;
}

// Labels of Azahar's own buttons (never on a PlayStation): kept for the shared files.
inline constexpr const char* kAutoFireALabel = "Auto Fire A";
inline constexpr const char* kAutoFireBLabel = "Auto Fire B";
inline constexpr const char* kQuickMenuLabel = "Quick Menu";

} // namespace Common::AltCore
