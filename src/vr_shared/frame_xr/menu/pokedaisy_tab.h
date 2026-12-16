// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 (version 3)
// Refer to the license.txt file included.
//
// Based on PokeDaisy by Lidor Itzhari - https://pokedaisy.com
//
// Mods tab's PokeDaisy segment (Cheats | Mods | Textures | PokeDaisy), shown only while one of
// the 8 supported 3DS Pokémon titles or a DS game PokeDaisy's companion knows is open. The field
// camera's rows are the 3DS games' only, Show in Flat the DS games' only (so far).

#pragma once

namespace FrameXr::Menu {

struct PokeDaisy3dsModel {
    bool shown = false; ///< true while a supported 3DS or DS Pokémon game is running
    bool nds = false;   ///< ... and it's a DS game (common/pokedaisy_companion.h)
    bool operator==(const PokeDaisy3dsModel&) const = default;
};

/// PROPOSED strings (draft until owner wording approval).
inline constexpr const char* kPokeDaisySegment = "PokeDaisy";
inline constexpr const char* kPd3dsCameraRow = "Free Field Camera";
inline constexpr const char* kPd3dsCameraTip =
    "Turn and tilt the field camera with the right stick.";
inline constexpr const char* kPd3dsZoomRow = "Field Camera Zoom";
inline constexpr const char* kPd3dsZoomTip =
    "Pull the field camera back to see more of the map.";
inline constexpr const char* kPd3dsCompanionRow = "Companion";
inline constexpr const char* kPd3dsCompanionTip = "Party, bag and more, read from the game.";
inline constexpr const char* kPd3dsCompanionWhereRow = "Companion Location";
inline constexpr const char* kPd3dsCompanionWhereTip = "Where the Companion shows.";
inline constexpr const char* kPdCompanionFlatRow = "Show in Flat";
inline constexpr const char* kPdCompanionFlatTip =
    "In Flat, shows the Companion over the Secondary Screen.";

} // namespace FrameXr::Menu
