// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/audio/play_wav.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#include "vr/audio/audio_output.h"
#include "vr/log.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Audio {

namespace {

struct Sound {
    uint32_t rate = 0;
    std::vector<int16_t> stereo;
};

uint32_t Le(const std::vector<char>& f, std::size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = 0; i < bytes; i++) {
        v |= static_cast<uint32_t>(static_cast<unsigned char>(f[at + static_cast<std::size_t>(i)])) << (8 * i);
    }
    return v;
}

Sound Read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> f((std::istreambuf_iterator<char>(in)), {});
    Sound s;
    if (f.size() < 12 || std::memcmp(f.data(), "RIFF", 4) != 0 || std::memcmp(f.data() + 8, "WAVE", 4) != 0) {
        return s;
    }
    uint32_t channels = 0;
    for (std::size_t at = 12; at + 8 <= f.size();) {
        const std::size_t body = at + 8;
        const std::size_t size = std::min<std::size_t>(Le(f, at + 4, 4), f.size() - body);
        if (std::memcmp(f.data() + at, "fmt ", 4) == 0 && size >= 16) {
            channels = Le(f, body + 2, 2);
            s.rate = Le(f, body + 14, 2) == 16 && (channels == 1 || channels == 2) ? Le(f, body + 4, 4) : 0;
        } else if (std::memcmp(f.data() + at, "data", 4) == 0 && s.rate != 0) {
            for (std::size_t i = 0; i + 2 * channels <= size; i += 2 * channels) {
                const auto left = static_cast<int16_t>(Le(f, body + i, 2));
                s.stereo.push_back(left);
                s.stereo.push_back(channels == 2 ? static_cast<int16_t>(Le(f, body + i + 2, 2)) : left);
            }
        }
        at = body + size + (size & 1);
    }
    return s;
}

std::atomic<bool> g_playing{false};

} // namespace

void PlayWav(const std::string& path, SettingsStore* settings) {
    if (g_playing.exchange(true)) {
        return;
    }
    // (Read here: the store may be gone before the sound is over.)
    const bool mute = settings && settings->GetBool(Keys::kAudioMute, Keys::kAudioMuteDefault);
    const auto volume =
        settings ? std::clamp<int64_t>(settings->GetInt(Keys::kAudioVolume, Keys::kAudioVolumeDefault), 0, 100) : 100;
    if (mute || volume == 0) {
        g_playing = false;
        return;
    }
    std::thread([path, volume] {
        const Sound s = Read(path);
        const std::size_t frames = s.stereo.size() / 2;
        std::unique_ptr<Output> out = frames ? Output::Open() : nullptr;
        if (out) {
            VR_LOG_INFO("audio: a sound of %zu frames at %u Hz", frames, s.rate);
            out->SetVolume(static_cast<float>(volume) / 100.0f);
            out->SetSourceRate(s.rate);
            // A little ahead of the device, as a core hands its sound over.
            const std::size_t part = std::max<std::size_t>(s.rate / 100, 1);
            auto due = std::chrono::steady_clock::now() - std::chrono::milliseconds(60);
            for (std::size_t at = 0; at < frames + s.rate / 5; at += part) {
                static const std::vector<int16_t> silence(2 * 4800);
                if (at < frames) {
                    out->Push(s.stereo.data() + 2 * at, std::min(part, frames - at));
                } else {
                    out->Push(silence.data(), std::min<std::size_t>(part, 4800)); // the queue plays out
                }
                due += std::chrono::milliseconds(10);
                std::this_thread::sleep_until(due);
            }
        }
        g_playing = false;
    }).detach();
}

} // namespace PSXR::VR::Audio
