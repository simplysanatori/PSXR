// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR audio: the mixer on a simulated clock. A core pushes its frame's sound every frame at its
// rate (and speed); a device pulls blocks at its rate. No device, no threads.

#include <cmath>
#include <cstdio>
#include <vector>

#include "vr/audio/audio_mixer.h"

namespace {

int g_failed = 0;
int g_checks = 0;
const char* g_name = "";

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond);       \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

using PSXR::VR::Audio::FastForwardMode;
using PSXR::VR::Audio::Mixer;

struct Sim {
    Mixer& mixer;
    double source_rate;
    unsigned device_rate;
    double fps = 60.0;
    double speed = 1.0;       // the core's speed (fast forward: more frames a second)
    double clock_skew = 1.0;  // the core's clock against the device's
    size_t block = 512;
    double t_core = 0.0, t_dev = 0.0, carry = 0.0, phase = 0.0;
    double peak = 0.0;
    bool nan = false;

    void Run(double seconds) {
        const double end = t_dev + seconds;
        std::vector<int16_t> in;
        std::vector<float> out(block * 2);
        while (t_dev < end) {
            if (t_core <= t_dev) {
                carry += source_rate / fps * clock_skew;
                const size_t n = static_cast<size_t>(carry);
                carry -= n;
                in.resize(n * 2);
                for (size_t i = 0; i < n; i++) {
                    const int16_t v = static_cast<int16_t>(8000 * std::sin(phase));
                    phase += 2 * M_PI * 440.0 / source_rate;
                    in[i * 2] = in[i * 2 + 1] = v;
                }
                mixer.Push(in.data(), n);
                t_core += 1.0 / (fps * speed);
            } else {
                mixer.Pull(out.data(), block);
                for (float v : out) {
                    nan |= !std::isfinite(v);
                    peak = std::max(peak, static_cast<double>(std::fabs(v)));
                }
                t_dev += static_cast<double>(block) / device_rate;
            }
        }
    }
};

void Steady() {
    g_name = "steady 44.1k -> 48k";
    Mixer m{48000};
    m.SetSourceRate(44100);
    Sim sim{m, 44100, 48000};
    sim.Run(1.0);
    const auto start = m.GetStats();
    sim.Run(60.0);
    const auto s = m.GetStats();
    CHECK(s.underruns == start.underruns);
    CHECK(s.frames_dropped == 0);
    CHECK(s.queued_ms > 20.0 && s.queued_ms < 90.0);
    CHECK(std::fabs(m.LastAdjust() - 1.0) <= 0.005);
    CHECK(sim.peak > 0.2 && sim.peak < 0.3); // 8000/32768 through the resampler
    CHECK(!sim.nan);
    std::printf("[%s] in %llu out %llu, underruns %llu, queued %.1f ms, adjust %.5f\n", g_name,
                (unsigned long long)s.frames_in, (unsigned long long)s.frames_out,
                (unsigned long long)s.underruns, s.queued_ms, m.LastAdjust());
}

void Drift() {
    for (double skew : {1.003, 0.997}) {
        g_name = skew > 1 ? "core clock 0.3% fast" : "core clock 0.3% slow";
        Mixer m{48000};
        m.SetSourceRate(32000);
        Sim sim{m, 32000, 48000};
        sim.clock_skew = skew;
        sim.Run(1.0);
        const auto start = m.GetStats();
        sim.Run(120.0);
        const auto s = m.GetStats();
        CHECK(s.underruns == start.underruns);
        CHECK(s.frames_dropped == 0);
        CHECK(s.queued_ms > 10.0 && s.queued_ms < 120.0);
        std::printf("[%s] underruns %llu, queued %.1f ms, adjust %.5f\n", g_name,
                    (unsigned long long)(s.underruns - start.underruns), s.queued_ms, m.LastAdjust());
    }
}

void Pause() {
    g_name = "pause";
    Mixer m{48000};
    m.SetSourceRate(48000);
    Sim sim{m, 48000, 48000};
    sim.Run(1.0);
    m.SetPaused(true);
    const auto before = m.GetStats();
    sim.peak = 0;
    sim.Run(2.0);
    const auto s = m.GetStats();
    CHECK(sim.peak == 0.0);
    CHECK(s.underruns == before.underruns);
    m.SetPaused(false);
    sim.Run(2.0);
    CHECK(m.GetStats().underruns == before.underruns);
    CHECK(sim.peak > 0.2);
}

void FastForward() {
    {
        g_name = "fast forward muted";
        Mixer m{48000};
        m.SetSourceRate(44100);
        m.SetFastForwardMode(FastForwardMode::Muted);
        Sim sim{m, 44100, 48000};
        sim.Run(1.0);
        m.SetFastForward(true);
        sim.speed = 4.0;
        sim.peak = 0;
        const auto before = m.GetStats();
        sim.Run(5.0);
        CHECK(sim.peak == 0.0);
        CHECK(m.GetStats().underruns == before.underruns);
        CHECK(m.GetStats().frames_dropped > 44100 * 10);
        m.SetFastForward(false);
        sim.speed = 1.0;
        sim.Run(1.0);
        const auto after = m.GetStats();
        sim.Run(5.0);
        CHECK(m.GetStats().underruns == after.underruns);
        CHECK(sim.peak > 0.2);
    }
    {
        g_name = "fast forward sped up";
        Mixer m{48000};
        m.SetSourceRate(44100);
        m.SetFastForwardMode(FastForwardMode::SpedUp);
        Sim sim{m, 44100, 48000};
        sim.Run(1.0);
        m.SetFastForward(true);
        sim.speed = 4.0;
        const auto before = m.GetStats();
        sim.Run(10.0);
        const auto s = m.GetStats();
        CHECK(s.underruns == before.underruns);
        CHECK(m.LastAdjust() > 3.0 && m.LastAdjust() < 6.0);
        CHECK(s.queued_ms < 16 * 45.0 + 50);
        std::printf("[%s] adjust %.2f, queued %.0f ms, dropped %llu\n", g_name, m.LastAdjust(),
                    s.queued_ms, (unsigned long long)s.frames_dropped);
        m.SetFastForward(false);
        sim.speed = 1.0;
        sim.Run(2.0);
        CHECK(m.GetStats().queued_ms < 120.0);
    }
    {
        g_name = "fast forward normal pitch";
        Mixer m{48000};
        m.SetSourceRate(44100);
        m.SetFastForwardMode(FastForwardMode::NormalPitch);
        Sim sim{m, 44100, 48000};
        sim.Run(1.0);
        m.SetFastForward(true);
        sim.speed = 3.0;
        sim.Run(5.0);
        const auto before = m.GetStats();
        sim.Run(10.0);
        const auto s = m.GetStats();
        CHECK(m.LastTempo() > 2.5 && m.LastTempo() < 3.5);
        CHECK(s.underruns - before.underruns <= 2);
        CHECK(s.queued_ms < 4 * 45.0 + 50);
        std::printf("[%s] tempo %.2f, underruns %llu, queued %.0f ms\n", g_name, m.LastTempo(),
                    (unsigned long long)(s.underruns - before.underruns), s.queued_ms);
    }
}

void Volume() {
    g_name = "volume and mute";
    Mixer m{48000};
    m.SetSourceRate(48000);
    Sim sim{m, 48000, 48000};
    sim.Run(1.0);
    sim.peak = 0;
    m.SetVolume(0.5f);
    sim.Run(1.0);
    CHECK(sim.peak > 0.1 && sim.peak < 0.13);
    m.SetMuted(true);
    sim.peak = 0;
    sim.Run(1.0);
    CHECK(sim.peak == 0.0);
}

void Reset() {
    g_name = "reset and rate change";
    Mixer m{48000};
    m.SetSourceRate(44100);
    Sim sim{m, 44100, 48000};
    sim.Run(1.0);
    m.Reset();
    CHECK(m.GetStats().queued_ms == 0.0);
    const auto before = m.GetStats();
    sim.Run(1.0);
    CHECK(m.GetStats().underruns == before.underruns);
    m.SetSourceRate(32000);
    Sim sim2{m, 32000, 48000};
    sim2.t_core = sim2.t_dev = 0;
    sim2.Run(2.0);
    CHECK(m.GetStats().source_rate == 32000.0);
}

} // namespace

int main() {
    Steady();
    Drift();
    Pause();
    FastForward();
    Volume();
    Reset();
    std::printf("audio_mixer: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
