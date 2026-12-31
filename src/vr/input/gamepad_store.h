// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "vr/input/bindings.h"
#include "vr/input/gamepads.h"

// What each kind of gamepad presses, kept beside the headset's tables (bindings.h): one table for
// PS1, PS2 and PS3 and one for the PSP, for every game or for one, and Open Menu's button, the same
// for both. A kind is its USB vendor and product, so a second DualSense has the first one's.
//   VR/controls_pad_054c0ce6_dualshock = "cross=A;circle=B;..."   (Profile::Gamepad's names)
//   VR/controls_pad_054c0ce6_open_menu = "Guide"
//   VR/controls_pad_054c0ce6_use = false
//   VR/controls_pads = "054c0ce6|045e0b12"   the kinds that have any of these
namespace PSXR::VR::Input
{
// "054c0ce6"; one without numbers goes by its name.
std::string GamepadKey(const GamepadState& pad);

// Its chip on Edit Controls: "DualSense", "Switch Pro"; another one's own name.
std::string GetGamepadName(const GamepadState& pad);

// The targets a gamepad's page has: the console's, and Open Menu.
std::vector<PadTarget> GetGamepadTargets(PadFamily family);
// A button's name on this gamepad: "Cross", "L1", "Create", "ZR".
std::string GetGamepadSourceName(const GamepadState& pad, Source source);
// "Cross or L1"; "None".
std::string DescribeGamepadBinding(const GamepadState& pad, const std::vector<Source>& sources);

// As ReadBindings, WriteBindings and ResetBindings, for a kind of gamepad.
StoredBindings ReadGamepadBindings(const SettingsStore& store, const std::string& key, PadFamily family,
                                   const std::string& game);
void WriteGamepadBindings(SettingsStore& store, const std::string& key, PadFamily family,
                          const Bindings& bindings, bool own, const std::string& game);
void ResetGamepadBindings(SettingsStore& store, const std::string& key, PadFamily family, bool own,
                          const std::string& game);

// Use This Device, for every game.
bool GetUseGamepad(const SettingsStore& store, const std::string& key);
void SetUseGamepad(SettingsStore& store, const std::string& key, bool use);

// SetOwnBindings' and HasOwnBindings' part for the gamepads.
void SetOwnGamepadBindings(SettingsStore& store, bool own, const std::string& game);
bool HasOwnGamepadBindings(const SettingsStore& store, const std::string& game);
}  // namespace PSXR::VR::Input
