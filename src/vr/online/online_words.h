// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: the words of the Online tab, for the VR menu and the Qt page alike (Boto VR's,
// VrMenu.cpp and Online.cpp 9c1a1418ce; PSXR's own are marked "draft").

#pragma once

#include <cstdio>
#include <string>

#include "vr/online/romm_session.h"

namespace PSXR::VR::Online::Words {

inline constexpr const char* kOnline = "Online";
inline constexpr const char* kGameCovers = "Game Covers";
inline constexpr const char* kCoverKey = "SteamGridDB Key";
inline constexpr const char* kCoverKeyTip =
    "Finds covers on SteamGridDB with your own key, from its API page.";
inline constexpr const char* kRomM = "RomM";
inline constexpr const char* kServer = "Server";
inline constexpr const char* kServerTip = "Your own RomM server, for downloading your games.";
inline constexpr const char* kServerAddress = "RomM Server Address";
inline constexpr const char* kGames = "Games";
inline constexpr const char* kNoServerTip = "Add a server first.";
inline constexpr const char* kGamesTip = "Your server's PS1, PS2 and PSP games."; // draft (Boto's: GameCube and Wii)
inline constexpr const char* kAdd = "Add";
inline constexpr const char* kRemove = "Remove";
inline constexpr const char* kBrowse = "Browse";
inline constexpr const char* kSignInTitle = "Sign In to RomM";
inline constexpr const char* kSignIn = "Sign In";
inline constexpr const char* kSignOut = "Sign Out";
inline constexpr const char* kCancel = "Cancel";
inline constexpr const char* kDone = "Done";
inline constexpr const char* kAddress = "Address";
inline constexpr const char* kCode = "Code";
inline constexpr const char* kConnecting = "Connecting";
inline constexpr const char* kSearch = "Search";
inline constexpr const char* kSearchRomM = "Search RomM";
inline constexpr const char* kClearSearch = "Clear Search";

inline std::string SearchedFor(const std::string& text) {
    return "Searched for \"" + text + "\".";
}

/// In place of the games.
inline std::string NoGames(const RomM::View& v) {
    return v.loading ? "Loading" : !v.failure.empty() ? v.failure : "No Games Found";
}

inline std::string PageText(const RomM::View& v) {
    return std::to_string(v.page + 1) + " / " + std::to_string(v.Pages());
}

inline std::string SizeText(uint64_t bytes) {
    if (bytes == 0) {
        return {};
    }
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char text[32];
    std::snprintf(text, sizeof(text), mb >= 1024.0 ? "%.1f GB" : "%.0f MB", mb >= 1024.0 ? mb / 1024.0 : mb);
    return text;
}

/// A game's row.
struct GameLine {
    enum class What { Download, Stop, Present, No } what = What::Download;
    std::string value;
    std::string tip;
    bool enabled = true;
};

inline GameLine LineFor(const RomM::View& v, int i) {
    const RomM::Game& game = v.games[static_cast<std::size_t>(i)];
    if (v.is_downloading && v.downloading == i) {
        return {GameLine::What::Stop,
                std::string(v.unpacking ? "Unpacking" : "Downloading") + " \xC2\xB7 " + // Unpacking: draft
                    std::to_string(v.percent) + "%",
                "Stops the download."};
    }
    if (game.state == RomM::Game::State::Present) {
        return {GameLine::What::Present, "In Games", {}, false};
    }
    if (game.state == RomM::Game::State::Unplayable) {
        return {GameLine::What::No, SizeText(game.size), "Not a disc image that PSXR opens.", false};
    }
    if (v.is_downloading) {
        return {GameLine::What::Download, SizeText(game.size), "Another game is downloading.", false};
    }
    return {GameLine::What::Download, SizeText(game.size), {}};
}

} // namespace PSXR::VR::Online::Words
