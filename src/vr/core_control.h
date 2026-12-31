// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR VR: what the VR menu (and the Qt window) may ask of the running core, whatever it is (a
// libretro core in its own thread, PCSX2 in pcsx2-qt). Every call only asks: the core does it on
// its own thread at its next frame and reports back through the callback (on that thread; post
// it on to your own). Nothing here blocks the caller, so the XR thread may call it. With no core
// running, Request fails at once and `done` runs on the caller's thread.

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "vr/game_second.h"

namespace PSXR::VR {

enum class CoreCommand : uint8_t {
    Pause,
    Resume,
    Reset,
    SaveState, ///< to `path`
    LoadState, ///< from `path`
    Unload,    ///< the game stops; the core's thread ends
    Screenshot, ///< the last picture as PNG to `path`
    Analog,    ///< the DualShock's Analog button, pressed for a few of the core's frames
    ChangeDisc, ///< PSXR qt-cores: the disc `path` (its index in the game's .m3u, "0", "1"...)
    FrameAdvance, ///< PSXR qt-cores: paused, then exactly one frame of the core (paused after it)
    /// PSXR next-controls: an autosave's picture for Load State's card: the last picture, its left
    /// eye in 3D, at most 200 x 120 as PNG to `path` (a core may write a bigger one, later)
    Thumbnail,
};

struct CoreCommandResult {
    CoreCommand command;
    bool ok = false;
    std::string detail; ///< a path, a size, why it failed: for the log and a toast
    /// PSXR next-controls: Thumbnail: the picture holds this many views side by side, the left
    /// eye's first (1: one picture)
    int views = 1;
};

class CoreControl {
public:
    using Done = std::function<void(const CoreCommandResult&)>;
    virtual ~CoreControl() = default;

    /// Queues a command. `path` for SaveState / LoadState only. `done` may be empty.
    virtual void Request(CoreCommand command, const std::string& path = {}, Done done = {}) = 0;

    virtual bool Running() const = 0; ///< a game is loaded and its thread runs
    virtual bool Paused() const = 0;
    /// The console the core runs, for per-console rows ("PS1", "PS2", "PSP").
    virtual const char* Console() const = 0;
    /// Frames the core ran (retro_run calls, or PCSX2's vsyncs).
    virtual uint64_t Frames() const = 0;

    /// Fast Forward: the core runs as fast as it can instead of at its own speed. Any thread;
    /// takes effect at its next frame.
    virtual void SetFastForward(bool on) = 0;
    virtual bool FastForward() const = 0;
    /// PSXR next-rows: Fast Forward Speed, in percent of the game's own (VR/fast_forward_speed:
    /// 150, 200, 300, 400). Any thread; takes effect when Fast Forward is on.
    virtual void SetFastForwardSpeed(int percent) { (void)percent; }
    /// PSXR next-rows: the game's last whole second for the Stats tab (App FPS, Speed, Frame Time,
    /// Peak Frame Time, Slow Frames). Any thread; `valid` false before one.
    virtual GameSecond LastSecond() const { return {}; }
    /// PSXR next-rows: the game holds the DualShock in its mode (PS2: PCSX2's IsAnalogLocked; PS1:
    /// the core's psxr_ps1_pad_mode), so
    /// the Analog button changes nothing. Any thread.
    virtual bool PadModeLocked() const { return false; }
    /// The DualShock's mode: 1 analog, 0 digital, -1 not told (PS2: PCSX2 shows its own message).
    virtual int PadAnalog() const { return -1; }
    /// The game's own controller is a DualShock in digital mode, for the Left Stick row's Auto
    /// (PS2 tells it here only, so no toast comes beside PCSX2's message). Any thread.
    virtual bool PadDigital() const { return PadAnalog() == 0; }
};

} // namespace PSXR::VR
