// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Enabled Textures: several texture packs of one game on at once, in the player's order. The list and its
// rules are Azahar VR's (src/vr_shared/core/custom_tex/layers.h). This file is what differs here:
// - the packs and where they are (textures.h): the list is <textures>/.psxr-packs/<GAME>/kStateFile, and
//   <textures>/<GAME> is the link to the top pack;
// - how a pack is read (pack_parts.h: replacements/, or PPSSPP's textures.ini);
// - the cores read a plain list of all packs (PsxrTextureParts.h Packs) made from it, there only while two or
//   more packs are on. One pack on is read as it always was.
// Not on Android: a pack in use is moved into place there, so one is on at a time.

#pragma once

#include <string>
#include <vector>

#include "core/custom_tex/layers.h"
#include "vr/mods/textures.h"

namespace PSXR::VR::Mods::PackLayers {

namespace L = CustomTex::Layers;

/// The packs' names (their catalogue entries').
void SetCatalog(const Tex::Catalog& catalog);
/// Packs changed on disk: their files are looked at again.
void Forget();

/// Tex::ListPacks with `active` on every pack that is on.
std::vector<Tex::Pack> ListPacks(const Tex::Place& place, const Tex::Catalog& catalog);
/// The game's packs and list. Reads every pack's files once (blocking).
L::Game Load(const Tex::Place& place);
/// Saves the list and the parts changed in it, points the link at the top pack and writes the core's list.
Tex::Result Save(const Tex::Place& place, L::Game& game);
/// One pack off (the crash guard, Delete); the others stay as they are.
Tex::Result TurnOff(const Tex::Place& place, const std::string& pack);
/// The core's list as the game's list and the packs' parts want it: made, changed or removed.
void SyncCore(const Tex::Place& place, const L::Game& game);

} // namespace PSXR::VR::Mods::PackLayers
