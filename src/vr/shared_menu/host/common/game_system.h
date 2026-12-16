// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-FileCopyrightText: 2026 PSXR contributors

// PSXR: PSXR's own common/game_system.h for the shared VR menu (src/vr_shared), after Azahar
// VR's (c00087c07): a game's system in the Games tab and its filter chips. Azahar's systems stay
// (the shared files name them) but no PSXR game is one of them.

#pragma once

namespace Common {

enum class GameSystem { N3DS, DS, GBA, GB, GBC, PS1, PS2, PSP };

/// The Games tab's filter chips, in their order.
enum class SystemFilter { All = 0, PS1, PS2, PSP };
inline constexpr int kSystemFilters = 4;

constexpr bool FilterMatches(SystemFilter filter, GameSystem system) {
    switch (filter) {
    case SystemFilter::PS1:
        return system == GameSystem::PS1;
    case SystemFilter::PS2:
        return system == GameSystem::PS2;
    case SystemFilter::PSP:
        return system == GameSystem::PSP;
    default:
        return true;
    }
}

/// A chip's name.
constexpr const char* FilterName(SystemFilter filter) {
    switch (filter) {
    case SystemFilter::PS1:
        return "PS1";
    case SystemFilter::PS2:
        return "PS2";
    case SystemFilter::PSP:
        return "PSP";
    default:
        return "All";
    }
}

/// A game's system as a tile names it.
constexpr const char* GameSystemName(GameSystem system) {
    switch (system) {
    case GameSystem::PS1:
        return "PS1";
    case GameSystem::PSP:
        return "PSP";
    default:
        return "PS2";
    }
}

} // namespace Common
