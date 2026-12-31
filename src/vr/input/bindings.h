// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: the bindings model after Boto VR's PadEdit tables (Source/Core/VideoCommon/VR/FrameUI/
// PadEdit.*, f0bafa0d4d): a list of the headset's buttons on each of the game's controls.

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "vr/input/pad_filter.h"

namespace PSXR::VR
{
class SettingsStore;
}

// What presses each of the game's controls, for every game or for one, kept in the settings store.
// The defaults are docs/CONTROLS.md's tables; Edit Controls changes them. PadFilter reads them.
// Face Buttons (Alternate) and Shoulders (L2 and R2) are the mapper's: the table stays the same.
// The sticks are not in it (Left Stick has its own row), and the shortcuts behind the modifier are
// not either: they stay the same whatever the table says.
namespace PSXR::VR::Input
{
// One drawing (and one table) for PS1, PS2 and PS3, one for the PSP.
enum class PadFamily
{
  DualShock,
  Psp,
};

PadFamily FamilyOf(Console console);
bool HasTarget(PadFamily family, PadTarget target);
// The targets of a pad, in the table's order.
const std::vector<PadTarget>& GetTargets(PadFamily family);
// The console's name for it: "Cross", "L" (the PSP's L1), "D-Pad Up".
const char* GetTargetName(PadFamily family, PadTarget target);
// The libretro joypad button (RETRO_DEVICE_ID_JOYPAD_*).
unsigned GetJoypadId(PadTarget target);

// Its name on this headset ("A", "Left Bumper", "Right Stick click", "View"). Names are what the
// store keeps.
std::string GetSourceName(Profile profile, Source source);
std::optional<Source> FindSource(Profile profile, const std::string& name);
// The buttons that can be given to a control while Edit Controls listens. Not the grips (they
// move the screen on the Frame, change tabs on Quest) and not the modifier (View on the Frame,
// Menu on Quest), which keep their own jobs.
const std::vector<Source>& GetListenable(Profile profile);

// docs/CONTROLS.md. Quest's Select is Menu then A (a shortcut, not in the table) and its D-Pad a
// stick (the left one in D-Pad mode; on the PSP the right one): none of theirs is a button.
Bindings DefaultBindings(Profile profile, PadFamily family);

// "B or A", with what the shortcuts add (Quest: Select is also Menu then A); "None".
std::string DescribeBinding(Profile profile, PadFamily family, PadTarget target,
                            const std::vector<Source>& sources);

// As text: "cross=A;circle=B|Right Trigger;...". Every target of the pad is written, one without a
// button as "l2=". Read: a target missing from the text keeps its default; an unknown name is
// dropped. A button on several targets stays on all of them.
std::string FormatBindings(Profile profile, PadFamily family, const Bindings& bindings);
Bindings ParseBindings(Profile profile, PadFamily family, const std::string& text);

// ---- The store ----

// "VR/controls_frame_dualshock". A game's own table is under its per-game key (menu_settings.h's
// PerGameKey: "Game/<game>/<key>").
std::string GetBindingsKey(Profile profile, PadFamily family);
std::string GetGameBindingsKey(Profile profile, PadFamily family, const std::string& game);

struct StoredBindings
{
  Bindings bindings;
  bool own = false;  // the game's own table
};

// The game's own table if it has one (`game` empty: none), else the global one, else the default.
StoredBindings ReadBindings(const SettingsStore& store, Profile profile, PadFamily family,
                            const std::string& game);
// The global table (`own` false), or the game's own (`game` not empty).
void WriteBindings(SettingsStore& store, Profile profile, PadFamily family, const Bindings& bindings,
                   bool own, const std::string& game);
// Reset to Default: the global table goes back to CONTROLS.md's; the game's own one goes.
void ResetBindings(SettingsStore& store, Profile profile, PadFamily family, bool own,
                   const std::string& game);
// Per-Game: the game gets its own table, a copy of the global one, for every pad, headset and
// gamepad with one.
// Global: the game's own tables go.
void SetOwnBindings(SettingsStore& store, bool own, const std::string& game);
bool HasOwnBindings(const SettingsStore& store, const std::string& game);
}  // namespace PSXR::VR::Input
