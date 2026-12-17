// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-FileCopyrightText: 2026 PSXR contributors

// PSXR: PSXR's own common/console_group.h for the shared VR menu (src/vr_shared), after Azahar
// VR's (c00087c07): which console's copy of a graphics setting a game uses.

#pragma once

namespace Settings {

enum class ConsoleGroup {
    PS1,
    PS2,
    PSP,
};

/// Whether a console's games go without Texture Filter `filter`. PSXR's own lists: HostRules::texture_filters.
constexpr bool LacksTextureFilter(ConsoleGroup, unsigned) {
    return false;
}

} // namespace Settings
