// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include <functional>
#include <string>
#include <vector>

// PSXR: what every connected gamepad holds, for a frontend that gives them to the game itself (in
// VR the shell does: pcsx2-qt/PSXR). SDL's gamepads only.
namespace InputManager
{
	struct PadState
	{
		std::string device; ///< "SDL-0"
		u32 instance = 0; ///< another one each time a gamepad connects
		std::string name;
		u16 vendor = 0;
		u16 product = 0;
		int type = 0; ///< SDL_GamepadType
		bool nintendo = false; ///< A is on the right
		bool steam_virtual = false; ///< Steam's virtual gamepad
		bool plays = false; ///< it is controller 1 without bindings (InputManager::SetAutoPads)
		u32 buttons = 0; ///< 1 << SDL_GamepadButton: down now
		u32 pressed = 0; ///< went down since the last poll
		float axes[6] = {}; ///< SDL_GamepadAxis: -1 to 1 (down is +1), the triggers 0 to 1
	};

	/// Called after every poll of the sources, on the thread that polls them. Null: off.
	void SetPadStatesCallback(std::function<void(std::vector<PadState>)> callback);

	/// While it says true, a gamepad's bindings all read as let go (a menu over the game has the
	/// gamepads). Asked for each press on the thread that polls. Null: never.
	void SetPadsTaken(std::function<bool()> taken);

	/// Which of the gamepads that play without bindings rumble, by device ("SDL-0"); asked on every
	/// poll. Null: all of them.
	void SetPadRumbles(std::function<bool(const std::string& device)> rumbles);
} // namespace InputManager
