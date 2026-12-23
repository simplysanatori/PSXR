// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the files of the player's logins, in the data folder, mode 0600, as Boto VR writes
// its own: SteamGridDB.key (the key, what is around it left out) and RomM.key (the server's
// address, the token and this install's name for the server, a line each). Never in the settings,
// never logged.

#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace PSXR::VR::Online {

inline constexpr const char* kSteamGridDbFile = "SteamGridDB.key";
inline constexpr const char* kRomMFile = "RomM.key";

/// The data folder; the key is read again. Before anything else here.
void SetDataDir(const std::string& dir);
std::string DataDir(); ///< with its last '/'

/// "" when there is none. A file others could read is made 0600.
std::string ReadKeyFile(const char* name);
/// Created 0600 beside it, then renamed over it. Empty: the file goes.
bool WriteKeyFile(const char* name, std::string_view text);

std::string SteamGridDbKey();
bool SetSteamGridDbKey(std::string_view key);
/// Run after each SetSteamGridDbKey, on its thread.
void OnSteamGridDbKey(std::function<void()> changed);

std::string_view Trimmed(std::string_view text);

} // namespace PSXR::VR::Online
