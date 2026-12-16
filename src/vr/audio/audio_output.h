// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR audio: the host's sound. A core hands over interleaved s16 stereo at its own rate (libretro's
// audio_sample_batch); Output resamples it to the device's rate and plays it with about three of
// the game's frames queued. SDL3 on Linux (desktop and the Steam Frame), AAudio on Android.
//
// Usage (any frontend: psxr-vrhost's libretro side, pcsx2-qt's PS1/PSP cores):
//   auto out = Audio::Output::Open();          // null: no device (the host runs silent)
//   out->BindSettings(&store);                 // Volume, Mute, Fast Forward Audio (settings_keys.h)
//   out->SetSourceRate(av.timing.sample_rate); // each game, and on SET_SYSTEM_AV_INFO
//   out->Push(samples, frames);                // the core's thread
//   out->SetPaused(true / false);              // Menu Pauses Game, the core paused
//   out->SetFastForward(true / false);
//   out->Reset();                              // a new game or a state load: drop what's queued
// Every call is thread safe.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace PSXR::VR {
class SettingsStore;
}

namespace PSXR::VR::Audio {

/// Fast Forward Audio (Azahar VR's choices): what fast forward sounds like.
enum class FastForwardMode : int {
    SpedUp = 0,      ///< everything the game makes, played faster and higher pitched
    NormalPitch = 1, ///< time stretched: the pitch stays, the tempo follows the game's speed
    Muted = 2,
    NormalSpeed = 3, ///< PSXR next-rows: Azahar's Normal Speed: played as it comes, the rest dropped
};

FastForwardMode FastForwardModeFromName(const std::string& name);
class Mixer; // audio_mixer.h
const char* FastForwardModeName(FastForwardMode mode);

struct Stats {
    uint64_t frames_in = 0;      ///< stereo frames pushed by the core (at its rate)
    uint64_t frames_out = 0;     ///< frames the device took (at its rate), silence included
    uint64_t frames_dropped = 0; ///< pushed frames never played: muted fast forward, an overfull queue
    uint64_t underruns = 0;      ///< the device asked and the queue had too little, after the start
    double queued_ms = 0.0;      ///< what waits now
    float peak_in = 0.0f;        ///< the loudest pushed sample since the last Reset (0..1)
    unsigned device_rate = 0;
    double source_rate = 0.0;
};

class Output {
public:
    /// The platform's default playback device. Null when there is none (no SDL3 in the build, no
    /// audio device); the caller then runs silent. `backend` names what was opened, for logs.
    static std::unique_ptr<Output> Open(std::string* backend = nullptr);

    virtual ~Output();

    void SetSourceRate(double hz);
    /// Interleaved s16 stereo from the core.
    void Push(const int16_t* stereo, size_t frames);
    void SetPaused(bool paused);
    void SetFastForward(bool on);
    void SetFastForwardMode(FastForwardMode mode);
    /// 0..1.
    void SetVolume(float volume);
    void SetMuted(bool muted);
    /// Drops what's queued; the next sound starts the queue again (no underrun for the gap).
    void Reset();
    /// Follows Volume, Mute and Fast Forward Audio in the store until Output goes (or another
    /// store is bound). Null: unbinds.
    void BindSettings(SettingsStore* store);

    Stats GetStats() const;

protected:
    explicit Output(unsigned device_rate);
    /// The device thread: `frames` of float stereo at the device's rate.
    void Render(float* out, size_t frames);

private:
    std::unique_ptr<Mixer> mixer;
    SettingsStore* settings = nullptr;
    int settings_id = 0;
};

} // namespace PSXR::VR::Audio
