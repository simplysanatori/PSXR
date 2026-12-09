// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR audio: what Output does between the core and the device, with no device (tested on its own).
// The core's frames go into a queue at the core's rate; the device's thread reads them out at the
// device's rate through a cubic resampler whose step follows the queue: a little faster when it
// grows past the target, a little slower when it shrinks (at most 0.5%, not heard), so the queue
// stays near `target_ms` with no drift between the core's clock and the device's.
// Fast forward: Sped Up lets the step grow with the queue (up to 16x); Normal Pitch time-stretches
// the core's sound by the game's speed (SoundTouch) before it is queued; Muted drops it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

#include "vr/audio/audio_output.h"

namespace soundtouch {
class SoundTouch;
}

namespace PSXR::VR::Audio {

class Mixer {
public:
    /// `target_ms`: what is kept queued (about three of the game's frames at 60 Hz).
    explicit Mixer(unsigned device_rate, double target_ms = 45.0);
    ~Mixer();

    void SetSourceRate(double hz);
    void Push(const int16_t* stereo, size_t frames);
    /// The device's thread.
    void Pull(float* out, size_t frames);

    void SetPaused(bool paused);
    void SetFastForward(bool on);
    void SetFastForwardMode(FastForwardMode mode);
    void SetVolume(float volume);
    void SetMuted(bool muted);
    void Reset();

    Stats GetStats() const;
    /// The resampler's step against the plain rate ratio (1: on target), for tests.
    double LastAdjust() const;
    /// Normal Pitch's tempo (the game's speed as measured), for tests.
    double LastTempo() const;

private:
    void Queue(const float* stereo, size_t frames); // under the lock
    void DropTo(size_t frames);                     // under the lock: keeps the newest

    mutable std::mutex mutex;
    const unsigned device_rate;
    const double target_ms;
    double source_rate = 48000.0;
    std::deque<float> queue; // interleaved stereo at the source rate
    double pos = 0.0;        // read position in the queue's first frame (fraction)
    bool primed = false;     // the queue reached the target once since the last start or reset
    bool paused = false;
    bool fast_forward = false;
    FastForwardMode ff_mode = FastForwardMode::NormalPitch;
    float volume = 1.0f;
    bool muted = false;
    double adjust = 1.0;
    Stats stats;

    // Normal Pitch.
    std::unique_ptr<soundtouch::SoundTouch> stretch;
    double tempo = 1.0; // follows the queue: grows while it grows, so it settles at the game speed
    std::vector<float> convert;
};

} // namespace PSXR::VR::Audio
