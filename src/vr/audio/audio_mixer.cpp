// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/audio/audio_mixer.h"

#include <algorithm>
#include <cmath>

#include "SoundTouch.h"

namespace PSXR::VR::Audio {

namespace {

constexpr double kMaxDrift = 0.005;   // the step's trim around the plain ratio while on speed
constexpr double kMaxSpedUp = 16.0;   // Sped Up plays at most this fast
constexpr double kOverfull = 4.0;     // queue past this many targets: drop to the target
constexpr double kOverfullFast = 16.0;
constexpr double kOverfullMs = 250.0;

float Hermite(float p0, float p1, float p2, float p3, float t) {
    const float c1 = 0.5f * (p2 - p0);
    const float c2 = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
    const float c3 = 0.5f * (p3 - p0) + 1.5f * (p1 - p2);
    return ((c3 * t + c2) * t + c1) * t + p1;
}

} // namespace

FastForwardMode FastForwardModeFromName(const std::string& name) {
    if (name == "sped_up") {
        return FastForwardMode::SpedUp;
    }
    if (name == "muted") {
        return FastForwardMode::Muted;
    }
    if (name == "normal_speed") {
        return FastForwardMode::NormalSpeed;
    }
    return FastForwardMode::NormalPitch;
}

const char* FastForwardModeName(FastForwardMode mode) {
    switch (mode) {
    case FastForwardMode::SpedUp:
        return "sped_up";
    case FastForwardMode::Muted:
        return "muted";
    case FastForwardMode::NormalSpeed:
        return "normal_speed";
    case FastForwardMode::NormalPitch:
        break;
    }
    return "normal_pitch";
}

Mixer::Mixer(unsigned device_rate_, double target_ms_)
    : device_rate{std::max(1u, device_rate_)}, target_ms{target_ms_} {
    stats.device_rate = device_rate;
    stats.source_rate = source_rate;
}

Mixer::~Mixer() = default;

void Mixer::SetSourceRate(double hz) {
    if (!(hz > 1000.0)) {
        return;
    }
    std::scoped_lock lock{mutex};
    if (hz == source_rate) {
        return;
    }
    source_rate = hz;
    stats.source_rate = hz;
    queue.clear();
    pos = 0.0;
    primed = false;
    stretch.reset();
    tempo = 1.0;
}

void Mixer::Queue(const float* stereo, size_t frames) {
    queue.insert(queue.end(), stereo, stereo + frames * 2);
    const double target = target_ms * source_rate / 1000.0;
    // A core that makes a few frames at once (catching up) is not overfull: at least kOverfullMs.
    const double limit = std::max(kOverfullMs * source_rate / 1000.0,
        target * (fast_forward && ff_mode == FastForwardMode::SpedUp ? kOverfullFast : kOverfull));
    if (queue.size() / 2.0 > limit) {
        DropTo(static_cast<size_t>(target));
    }
}

void Mixer::DropTo(size_t frames) {
    const size_t have = queue.size() / 2;
    if (have <= frames) {
        return;
    }
    const size_t drop = have - frames;
    queue.erase(queue.begin(), queue.begin() + static_cast<std::ptrdiff_t>(drop * 2));
    pos = 0.0;
    stats.frames_dropped += drop;
}

void Mixer::Push(const int16_t* stereo, size_t frames) {
    if (!frames) {
        return;
    }
    std::scoped_lock lock{mutex};
    stats.frames_in += frames;
    if (paused || (fast_forward && ff_mode == FastForwardMode::Muted)) {
        stats.frames_dropped += frames;
        return;
    }
    convert.resize(frames * 2);
    float peak = stats.peak_in;
    for (size_t i = 0; i < frames * 2; i++) {
        convert[i] = stereo[i] * (1.0f / 32768.0f);
        peak = std::max(peak, std::fabs(convert[i]));
    }
    stats.peak_in = peak;
    // Normal Speed (PSXR next-rows) takes this plain path as normal play does: the queue plays at
    // the device's rate and what overflows it is dropped (Queue).
    if (!(fast_forward && ff_mode == FastForwardMode::NormalPitch)) {
        Queue(convert.data(), frames);
        return;
    }
    // Normal Pitch: the tempo follows the queue, so it settles where the stretched sound comes out
    // as fast as the device plays it: at the game's speed.
    if (!stretch) {
        stretch = std::make_unique<soundtouch::SoundTouch>();
        stretch->setSampleRate(static_cast<unsigned>(source_rate));
        stretch->setChannels(2);
        stretch->setSetting(SETTING_SEQUENCE_MS, 30);
        stretch->setSetting(SETTING_SEEKWINDOW_MS, 15);
        stretch->setSetting(SETTING_OVERLAP_MS, 8);
        tempo = 1.0;
    }
    const double target = target_ms * source_rate / 1000.0;
    const double fill = queue.size() / 2.0 + stretch->numSamples();
    tempo = std::clamp(tempo * (1.0 + 0.05 * (fill / target - 1.0)), 1.0, kMaxSpedUp);
    stretch->setTempo(tempo);
    stretch->putSamples(convert.data(), static_cast<unsigned>(frames));
    float out[2 * 512];
    while (unsigned got = stretch->receiveSamples(out, 512)) {
        Queue(out, got);
    }
}

void Mixer::Pull(float* out, size_t frames) {
    std::scoped_lock lock{mutex};
    stats.frames_out += frames;
    std::fill(out, out + frames * 2, 0.0f);
    if (paused || (fast_forward && ff_mode == FastForwardMode::Muted)) {
        return; // silence, and no underrun: nothing is meant to play
    }
    const double target = target_ms * source_rate / 1000.0;
    double have = queue.size() / 2.0 - pos;
    if (!primed) {
        if (have < target) {
            return;
        }
        primed = true;
    }
    const double base = source_rate / device_rate;
    if (fast_forward && ff_mode == FastForwardMode::SpedUp) {
        adjust = 0.9 * adjust + 0.1 * std::clamp(have / target, 1.0, kMaxSpedUp);
    } else {
        adjust = 1.0 + std::clamp(0.01 * (have - target) / target, -kMaxDrift, kMaxDrift);
    }
    const double step = base * adjust;
    const float gain = muted ? 0.0f : volume;
    const size_t count = queue.size() / 2;
    for (size_t i = 0; i < frames; i++) {
        const size_t f = static_cast<size_t>(pos);
        if (f + 1 >= count) {
            stats.underruns++;
            primed = false; // fills to the target again before it plays on
            break;
        }
        const float t = static_cast<float>(pos - f);
        const size_t f0 = f ? f - 1 : f;
        const size_t f3 = std::min(f + 2, count - 1);
        for (int c = 0; c < 2; c++) {
            out[i * 2 + c] = gain * Hermite(queue[f0 * 2 + c], queue[f * 2 + c],
                                            queue[(f + 1) * 2 + c], queue[f3 * 2 + c], t);
        }
        pos += step;
    }
    // Keep one frame behind the read position for the next block's interpolation.
    const size_t done = static_cast<size_t>(pos);
    if (done > 1) {
        const size_t drop = std::min(done - 1, queue.size() / 2);
        queue.erase(queue.begin(), queue.begin() + static_cast<std::ptrdiff_t>(drop * 2));
        pos -= static_cast<double>(drop);
    }
}

void Mixer::SetPaused(bool p) {
    std::scoped_lock lock{mutex};
    if (paused == p) {
        return;
    }
    paused = p;
    // Back from a pause: the game's sound starts again from the target, not from stale frames.
    queue.clear();
    pos = 0.0;
    primed = false;
    if (stretch) {
        stretch->clear();
    }
}

void Mixer::SetFastForward(bool on) {
    std::scoped_lock lock{mutex};
    if (fast_forward == on) {
        return;
    }
    fast_forward = on;
    if (!on) {
        // Back to the game's speed: what fast forward queued is cut to the target.
        DropTo(static_cast<size_t>(target_ms * source_rate / 1000.0));
        if (stretch) {
            stretch->clear();
        }
        tempo = 1.0;
        adjust = 1.0;
    }
    if (ff_mode == FastForwardMode::Muted) {
        primed = false;
    }
}

void Mixer::SetFastForwardMode(FastForwardMode mode) {
    std::scoped_lock lock{mutex};
    ff_mode = mode;
}

void Mixer::SetVolume(float v) {
    std::scoped_lock lock{mutex};
    volume = std::clamp(v, 0.0f, 1.0f);
}

void Mixer::SetMuted(bool m) {
    std::scoped_lock lock{mutex};
    muted = m;
}

void Mixer::Reset() {
    std::scoped_lock lock{mutex};
    stats.peak_in = 0.0f;
    queue.clear();
    pos = 0.0;
    primed = false;
    if (stretch) {
        stretch->clear();
    }
    tempo = 1.0;
}

Stats Mixer::GetStats() const {
    std::scoped_lock lock{mutex};
    Stats s = stats;
    s.queued_ms = std::max(0.0, queue.size() / 2.0 - pos) * 1000.0 / source_rate;
    return s;
}

double Mixer::LastAdjust() const {
    std::scoped_lock lock{mutex};
    return adjust;
}

double Mixer::LastTempo() const {
    std::scoped_lock lock{mutex};
    return tempo;
}

} // namespace PSXR::VR::Audio
