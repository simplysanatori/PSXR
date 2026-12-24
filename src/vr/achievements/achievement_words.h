// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements: the words, for the VR menu, the Qt page and the toasts alike (Boto VR's where
// it has the same row, MenuSettings.cpp MakeOnlineRows; PSXR's own are marked "draft").

#pragma once

#include <string>

#include "vr/achievements/achievements.h"

namespace PSXR::VR::Achievements::Words {

inline constexpr const char* kHeader = "RetroAchievements";
inline constexpr const char* kAccount = "Account";
inline constexpr const char* kAccountTip = "Signs in with your retroachievements.org account.";
inline constexpr const char* kSignIn = "Sign In";
inline constexpr const char* kSignOut = "Sign Out";
inline constexpr const char* kSigningIn = "Signing In";
inline constexpr const char* kUserName = "RetroAchievements Username";
inline constexpr const char* kPassword = "RetroAchievements Password";
inline constexpr const char* kNext = "Next";
inline constexpr const char* kCancel = "Cancel";
inline constexpr const char* kAchievements = "Achievements";
inline constexpr const char* kAchievementsTip = "Earns achievements in games with your RetroAchievements account.";
inline constexpr const char* kHardcore = "Hardcore Mode";
inline constexpr const char* kHardcoreTip = "Turns off loading states, cheats, slow motion and frame advance."; // draft
inline constexpr const char* kPopUps = "Pop-Ups";
inline constexpr const char* kPopUpsTip = "Shows a pop-up when you unlock an achievement.";
inline constexpr const char* kUnlockSound = "Unlock Sound";
inline constexpr const char* kUnlockSoundTip = "Plays when you unlock an achievement.";
inline constexpr const char* kList = "This Game's Achievements"; // draft
inline constexpr const char* kListTip = "The running game's achievements, locked and unlocked."; // draft
inline constexpr const char* kShow = "Show"; // draft
// Qt only: PCSX2's switches, for all three consoles; its words, shorter
inline constexpr const char* kEncore = "Encore Mode"; // draft
inline constexpr const char* kEncoreTip = "Lets you unlock achievements again that you already have."; // draft
inline constexpr const char* kSpectator = "Spectator Mode"; // draft
inline constexpr const char* kSpectatorTip = "Shows unlocks but sends none to RetroAchievements."; // draft
inline constexpr const char* kUnofficial = "Test Unofficial Achievements"; // draft
inline constexpr const char* kUnofficialTip = "Loads the unofficial achievements too. RetroAchievements doesn't keep them."; // draft
// Why a row is locked
inline constexpr const char* kSignInFirst = "Sign in first.";                    // draft
inline constexpr const char* kTurnOnFirst = "Turn on Achievements to change it.";
inline constexpr const char* kPopUpsFirst = "Turn on Pop-Ups to change it.";
inline constexpr const char* kNoGameTip = "Start a game first.";                 // draft
inline constexpr const char* kLockedByHardcore = "Off in Hardcore Mode.";        // draft
inline constexpr const char* kHardcoreNextTip = "Starts when you restart the game."; // draft
inline constexpr const char* kUnsupported = "PSXR can't track this one."; // draft

inline std::string SignedInAs(const View& v) {
    return "Signed in as " + v.user + ".";
}

/// In place of the list.
inline std::string NoList(const View& v) {
    return v.loading ? "Loading" : !v.failure.empty() ? v.failure : "No Achievements for This Game"; // draft
}
inline std::string Count(int unlocked, int total) {
    return std::to_string(unlocked) + " of " + std::to_string(total) + (total == 1 ? " achievement" : " achievements");
}
inline std::string Points(int points) {
    return std::to_string(points) + (points == 1 ? " pt" : " pts");
}
inline std::string Summary(const View& v) {
    return Count(v.unlocked, v.total) + ", " + std::to_string(v.points_unlocked) + " of " + Points(v.points);
}

// Toasts and messages
inline constexpr const char* kUnlocked = "Achievement Unlocked";
inline constexpr const char* kMastered = "Game Mastered";
inline constexpr const char* kCompleted = "Game Completed";
inline constexpr const char* kLeaderboardStarted = "Leaderboard Started";
inline constexpr const char* kLeaderboardFailed = "Leaderboard Failed";
inline constexpr const char* kLeaderboardSubmitted = "Leaderboard Submitted";
inline constexpr const char* kSignedIn = "Signed In to RetroAchievements";
inline constexpr const char* kSignedOut = "Signed Out of RetroAchievements";
inline constexpr const char* kWrongPassword = "Wrong Username or Password";
inline constexpr const char* kCouldNotSignIn = "Could Not Sign In to RetroAchievements";
inline constexpr const char* kSignInAgain = "Sign In to RetroAchievements Again";      // draft
inline constexpr const char* kNoAnswer = "RetroAchievements Does Not Answer";          // draft
inline constexpr const char* kNoFile = "This Game File Can't Be Identified";           // draft
inline constexpr const char* kHardcoreOn = "Hardcore Mode On";                         // draft
inline constexpr const char* kHardcoreOff = "Hardcore Mode Off";                       // draft
inline constexpr const char* kHardcoreNext = "Restart the Game to Start Hardcore Mode"; // draft
inline constexpr const char* kUnlockWaits = "An Unlock Will Be Sent When RetroAchievements Answers"; // draft
inline constexpr const char* kUnlockSent = "The Waiting Unlocks Were Sent";            // draft
/// A row or a shortcut Hardcore Mode refuses ("Load State").
inline constexpr const char* kRefused = "Off in Hardcore Mode"; // draft

} // namespace PSXR::VR::Achievements::Words
