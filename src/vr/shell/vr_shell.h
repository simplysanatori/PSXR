// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR vr-menu: the session's FrameHooks (frame_hooks.h). Each XR frame: the controllers through
// PadFilter to the game's pad; Menu held opens the VR menu in front of the head; the beam
// (vr/pointer) or the pad works it (MenuController); what it asks for goes to CoreControl. The
// menu is drawn on the CPU only when its MenuState changed. Also the menu sweep for tests.

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "vr/achievements/achievements.h"
#include "vr/core_control.h"
#include "vr/frame_hooks.h"
#include "vr/menu/toast_fit.h"
#include "frame_xr/menu/games_snapshot.h"
#include "vr/settings_store.h"
#include "vr/stereo/three_d_caps.h"

namespace FrameXr::MemWatch {
enum class Action; // frame_xr/mem_watch.h (PSXR next-memory)
}

namespace PSXR::VR {

struct ShellOptions {
    SettingsStore* settings = nullptr;
    float px_per_dp = 1.75f; ///< the menu's texture: Azahar VR's kPxPerDp
    /// Screenshot: <screenshots_dir>/<game key>-<YYYYMMDD-HHMMSS>.png.
    std::string screenshots_dir;
    /// PSXR display: Azahar VR's screen-placement.txt (the screen's place per game) goes here.
    std::string placement_dir;
    /// Play on the Games tab: start this game (its path as the list has it; its console "PS1",
    /// "PS2", "PSP"). Called on the XR thread: post it on. The shell has already asked the running
    /// core to unload.
    std::function<void(const std::string& path, const std::string& console)> play;
    /// PSXR desktop: Switch to Flat (the Main tab's bar, and the VR or Flat chord): the host's
    /// window takes the game. Called on the XR thread: post it on. Empty: the bar is locked.
    std::function<void()> switch_to_flat;
    /// PSXR display: the in-game menu opened or closed (Azahar's SetInGameMenu, for the Qt side's
    /// FrameMirror::SetMenuOpen). Called on the XR thread: post it on. Empty: no Qt window.
    std::function<void(bool open)> menu_open_changed;
    /// PSXR display: the menu's PSXR's Window tile (Azahar's window for the in-game menu,
    /// FrameMirror::SetMenuWindow(true)). Called on the XR thread: post it on.
    std::function<void()> show_window;
    /// PSXR next-picture: Settings, General's About (Azahar's MenuCommand::About): PSXR's Window
    /// as show_window does, with pcsx2-qt's About open in it. Called on the XR thread: post it on.
    std::function<void()> show_about;
    /// Settings, General's More Settings (Azahar's MenuCommand::MoreSettings): the same, with
    /// pcsx2-qt's Settings open in it.
    std::function<void()> show_settings;
    /// PSXR next-files: the Games tab's Add Folder and a tile's Use My Own Image (Azahar's
    /// AddGameFolder and GameCover Own): Qt's folder or image dialog in PSXR's Window. Called on the
    /// XR thread: post it on. Empty: no Qt window (the rows are left out).
    std::function<void()> add_game_folder;
    std::function<void(const std::string& path)> own_image;
};

/// The game the shell works for.
struct ShellGame {
    std::string key;        ///< per-game settings, states and screenshots: the serial, else the file's name
    std::string title;
    std::string states_dir; ///< quick and slot states
    std::string path;       ///< the game's file as the Games list names it (Games::NormalPath)
};

/// The game a file is: its serial from the disc (disc_id.h) as the key, else its file name, with a
/// log line saying which and why.
ShellGame GameFor(const std::string& path, const std::string& states_dir);

/// What the game's pad gets (PadFilter's PadOutput, without the events).
struct ShellPad {
    uint32_t joypad = 0;      ///< 1 << RETRO_DEVICE_ID_JOYPAD_*
    int16_t analog[2][2] = {}; ///< [left, right][x, y]
};

class VrShell final : public FrameHooks {
public:
    explicit VrShell(ShellOptions options);
    ~VrShell() override;

    /// The running core, or null before it goes. Any thread: waits for the frame being worked.
    void SetCore(CoreControl* core, const ShellGame& game);
    /// The pad for the game, any thread.
    ShellPad Pad() const;
    /// PSXR vr-stereo: what PadFilter's stereo event does (vr/stereo/stereo_screen.h Toggle), on
    /// the XR thread while the menu is shut. Any thread; empty: nothing.
    void SetStereoToggle(std::function<void()> toggle);
    /// PSXR host3d: what the running core can do in 3D (vr/stereo/stereo_screen.h Caps), asked
    /// when the menu opens and when Display is set to Immersive. Any thread; empty: no core.
    void SetThreeDCaps(std::function<ThreeDCaps()> caps);
    /// The Games tab's list (Games::GameLibrary), any thread.
    void SetGames(FrameXr::Menu::GamesList games);
    /// PSXR desktop: a toast for a short while ("Immersive Mode: On"); a newer one replaces it.
    /// Azahar VR's places (vr/ui/hud_toast.h): its own toasts ("Quick Saved") in the screen's
    /// corner for 1.5 s, the others ahead for `time` (Short 2 s, Long 5 s). Any thread.
    void ShowToast(const std::string& text, FrameXr::ToastTime time = FrameXr::ToastTime::Short);
    /// PSXR achievements: what the session says (vr/achievements SetNotice), a card with its badge;
    /// they show one after another. Any thread.
    void ShowNotice(const Achievements::Notice& notice);
    /// The game stopped on its own (it could not start, or its core asked to shut down): back to
    /// the Games tab, with `reason` as a toast when there is one. Any thread; after SetCore(null).
    void GameEnded(const std::string& reason);
    /// PSXR desktop: the menu opens at the next frame, on Main with a game and on Games without one
    /// (the menu hotkey). Shut again when it is open. Any thread.
    void ToggleMenu();
    /// PSXR desktop: the menu closes at the next frame (the game went to Flat). Any thread.
    void CloseMenu();
    /// PSXR next-memory: the memory watch's Warn (Azahar's toast, not over the menu) or Pause (its
    /// question over the menu, which opens it and pauses the game). `texture_bytes`: what the
    /// game's custom textures hold; Turn Off Custom Textures is offered when that matters
    /// (mem_watch.h TexturesMatter) and `textures_off` does it (empty: never offered). Any thread.
    void MemoryEvent(FrameXr::MemWatch::Action action, uint64_t used, uint64_t max,
                     uint64_t texture_bytes, std::function<void()> textures_off);

    void OnFrame(const FrameInput& in, FrameOverlay* out) override;

private:
    struct State;
    std::unique_ptr<State> s;
    mutable std::mutex pad_mutex;
    ShellPad pad;
    std::mutex core_mutex; ///< held through OnFrame
    std::function<void()> stereo_toggle; ///< core_mutex
    std::function<ThreeDCaps()> three_d_caps; ///< core_mutex
    // Done callbacks, from the core's thread; `quick`: Quick Save's or Quick Load's.
    struct DoneResult {
        CoreCommandResult result;
        bool quick = false;
        int tag = 0; ///< PSXR next-controls: what a state request was for (vr_shell.cpp StateTag)
        std::string path; ///< PSXR next-controls: the path asked for
    };
    std::mutex done_mutex;
    std::deque<DoneResult> done;
};

} // namespace PSXR::VR
