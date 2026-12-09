// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/audio/audio_output.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "vr/audio/audio_mixer.h"
#include "vr/log.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

#if defined(__ANDROID__)
#include <aaudio/AAudio.h>
#elif defined(PSXR_AUDIO_SDL3)
#include <SDL3/SDL.h>
#endif

namespace PSXR::VR::Audio {

Output::Output(unsigned device_rate) : mixer{std::make_unique<Mixer>(device_rate)} {}

Output::~Output() {
    BindSettings(nullptr);
}

void Output::SetSourceRate(double hz) {
    mixer->SetSourceRate(hz);
}
void Output::Push(const int16_t* stereo, size_t frames) {
    mixer->Push(stereo, frames);
}
void Output::SetPaused(bool paused) {
    mixer->SetPaused(paused);
}
void Output::SetFastForward(bool on) {
    mixer->SetFastForward(on);
}
void Output::SetFastForwardMode(FastForwardMode mode) {
    mixer->SetFastForwardMode(mode);
}
void Output::SetVolume(float volume) {
    mixer->SetVolume(volume);
}
void Output::SetMuted(bool muted) {
    mixer->SetMuted(muted);
}
void Output::Reset() {
    mixer->Reset();
}
Stats Output::GetStats() const {
    return mixer->GetStats();
}
void Output::Render(float* out, size_t frames) {
    mixer->Pull(out, frames);
}

void Output::BindSettings(SettingsStore* store) {
    if (settings && settings_id) {
        settings->Unsubscribe(settings_id);
    }
    settings = store;
    settings_id = 0;
    if (!store) {
        return;
    }
    const auto apply = [this](SettingsStore& s) {
        mixer->SetVolume(static_cast<float>(
            std::clamp<int64_t>(s.GetInt(Keys::kAudioVolume, Keys::kAudioVolumeDefault), 0, 100) / 100.0));
        mixer->SetMuted(s.GetBool(Keys::kAudioMute, Keys::kAudioMuteDefault));
        mixer->SetFastForwardMode(FastForwardModeFromName(
            s.GetString(Keys::kFastForwardAudio, Keys::kFastForwardAudioDefault)));
    };
    apply(*store);
    settings_id = store->Subscribe("", [this, apply](const std::string& key, const SettingValue&) {
        if (key == Keys::kAudioVolume || key == Keys::kAudioMute || key == Keys::kFastForwardAudio) {
            apply(*settings);
        }
    });
}

namespace {

#if defined(__ANDROID__)

/// AAudio, low latency, float stereo at 48 kHz (AAudio converts to the device's own rate).
class AAudioOutput final : public Output {
public:
    static constexpr int kRate = 48000;
    AAudioOutput() : Output(kRate) {}
    ~AAudioOutput() override {
        if (stream) {
            AAudioStream_requestStop(stream);
            AAudioStream_close(stream);
        }
    }

    bool Start() {
        AAudioStreamBuilder* b = nullptr;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) {
            return false;
        }
        AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setChannelCount(b, 2);
        AAudioStreamBuilder_setSampleRate(b, kRate);
        AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setDataCallback(b, &AAudioOutput::Data, this);
        AAudioStreamBuilder_setErrorCallback(b, &AAudioOutput::Error, this);
        const aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream);
        AAudioStreamBuilder_delete(b);
        if (r != AAUDIO_OK) {
            VR_LOG_ERROR("audio: AAudio open: %s", AAudio_convertResultToText(r));
            stream = nullptr;
            return false;
        }
        if (AAudioStream_requestStart(stream) != AAUDIO_OK) {
            VR_LOG_ERROR("audio: AAudio start failed");
            return false;
        }
        VR_LOG_INFO("audio: AAudio %d Hz, %d frames a burst", AAudioStream_getSampleRate(stream),
                    AAudioStream_getFramesPerBurst(stream));
        return true;
    }

private:
    static aaudio_data_callback_result_t Data(AAudioStream*, void* user, void* data, int32_t frames) {
        static_cast<AAudioOutput*>(user)->Render(static_cast<float*>(data), static_cast<size_t>(frames));
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    static void Error(AAudioStream*, void*, aaudio_result_t error) {
        VR_LOG_ERROR("audio: AAudio stream error: %s", AAudio_convertResultToText(error));
    }

    AAudioStream* stream = nullptr;
};

#elif defined(PSXR_AUDIO_SDL3)

/// SDL3's default playback device, float stereo at the device's own rate; SDL asks for data from
/// its own thread (the get callback).
class SdlOutput final : public Output {
public:
    explicit SdlOutput(unsigned rate) : Output(rate) {}
    ~SdlOutput() override {
        if (stream) {
            SDL_DestroyAudioStream(stream);
        }
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }

    bool Start(const SDL_AudioSpec& spec) {
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SdlOutput::Fill, this);
        if (!stream) {
            VR_LOG_ERROR("audio: SDL_OpenAudioDeviceStream: %s", SDL_GetError());
            return false;
        }
        SDL_ResumeAudioStreamDevice(stream);
        return true;
    }

private:
    static void SDLCALL Fill(void* user, SDL_AudioStream* s, int additional, int) {
        auto* self = static_cast<SdlOutput*>(user);
        size_t frames = additional > 0 ? static_cast<size_t>(additional) / (2 * sizeof(float)) : 0;
        while (frames) {
            const size_t n = std::min<size_t>(frames, 1024);
            self->buffer.resize(n * 2);
            self->Render(self->buffer.data(), n);
            SDL_PutAudioStreamData(s, self->buffer.data(), static_cast<int>(n * 2 * sizeof(float)));
            frames -= n;
        }
    }

    SDL_AudioStream* stream = nullptr;
    std::vector<float> buffer;
};

#endif

/// Tests (PSXR_AUDIO_CLOCK=<Hz>): a device with an exact clock and no sound card, pulling 512-frame
/// blocks on a thread at real time; PSXR_AUDIO_CLOCK_FILE writes what it plays as raw f32 stereo.
class ClockOutput final : public Output {
public:
    ClockOutput(unsigned rate, const char* file) : Output(rate), rate{rate} {
        if (file && *file) {
            out = std::fopen(file, "wb");
        }
        thread = std::thread([this] { Loop(); });
    }
    ~ClockOutput() override {
        quit = true;
        thread.join();
        if (out) {
            std::fclose(out);
        }
    }

private:
    void Loop() {
        constexpr size_t kBlock = 512;
        std::vector<float> buf(kBlock * 2);
        const auto start = std::chrono::steady_clock::now();
        uint64_t played = 0;
        while (!quit) {
            Render(buf.data(), kBlock);
            if (out) {
                std::fwrite(buf.data(), sizeof(float), buf.size(), out);
            }
            played += kBlock;
            std::this_thread::sleep_until(start + std::chrono::duration<double>(double(played) / rate));
        }
    }
    unsigned rate;
    std::FILE* out = nullptr;
    std::atomic<bool> quit{false};
    std::thread thread;
};

} // namespace

std::unique_ptr<Output> Output::Open(std::string* backend) {
    if (const char* clock = std::getenv("PSXR_AUDIO_CLOCK"); clock && std::atoi(clock) > 0) {
        if (backend) {
            *backend = std::string("test clock ") + clock + " Hz";
        }
        return std::make_unique<ClockOutput>(static_cast<unsigned>(std::atoi(clock)),
                                             std::getenv("PSXR_AUDIO_CLOCK_FILE"));
    }
#if defined(__ANDROID__)
    auto out = std::make_unique<AAudioOutput>();
    if (!out->Start()) {
        return nullptr;
    }
    if (backend) {
        *backend = "AAudio";
    }
    return out;
#elif defined(PSXR_AUDIO_SDL3)
    // Small device blocks: the queue in the mixer is the latency that counts.
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        VR_LOG_ERROR("audio: SDL audio: %s", SDL_GetError());
        return nullptr;
    }
    SDL_AudioSpec spec{};
    int sample_frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &sample_frames) || spec.freq <= 0) {
        spec.freq = 48000;
    }
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    auto out = std::make_unique<SdlOutput>(static_cast<unsigned>(spec.freq));
    if (!out->Start(spec)) {
        return nullptr; // ~SdlOutput quits the subsystem
    }
    VR_LOG_INFO("audio: SDL3 %s, %d Hz, %d frames a block", SDL_GetCurrentAudioDriver(), spec.freq,
                sample_frames);
    if (backend) {
        *backend = std::string("SDL3 ") + (SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?");
    }
    return out;
#else
    VR_LOG_INFO("audio: built without an audio backend");
    (void)backend;
    return nullptr;
#endif
}

} // namespace PSXR::VR::Audio
