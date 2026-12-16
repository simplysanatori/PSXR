// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Headset CPU/GPU thermal sensor reader & gauge helpers (inspired by Moonlight XR's xr_heat.c).
// Scans /sys/class/thermal/thermal_zone* once and reads hottest CPU & GPU zones in °C. Pure
// parsing/gauge math is unit-tested.

#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace FrameXr::Vis {

enum class ThermalZoneKind { Other = 0, Cpu = 1, Gpu = 2 };

struct ThermalReading {
    bool have_cpu = false;
    bool have_gpu = false;
    float cpu_c = 0.0f;
    float gpu_c = 0.0f;
};

/// Classifies a Linux thermal_zone/type string into CPU, GPU, or Other (matches Qualcomm/Snapdragon
/// Steam Frame & Quest zones like "cpu-0-0", "gpuss-0", as well as desktop x86_pkg_temp / k10temp).
inline ThermalZoneKind ClassifyThermalZone(std::string_view type) {
    if (type.empty()) {
        return ThermalZoneKind::Other;
    }
    if (type.rfind("cpu", 0) == 0 || type == "x86_pkg_temp" || type == "k10temp" ||
        type == "coretemp") {
        return ThermalZoneKind::Cpu;
    }
    if (type.rfind("gpu", 0) == 0 || type == "amdgpu") {
        return ThermalZoneKind::Gpu;
    }
    return ThermalZoneKind::Other;
}

/// Parses a sysfs thermal millidegree integer (e.g. "54300\n" -> 54.3 °C), rejecting bogus/stuck
/// readings outside [5 °C, 130 °C].
inline bool ParseThermalMilliC(std::string_view text, float& out_c) {
    std::size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) {
        ++i;
    }
    if (i >= text.size()) {
        return false;
    }
    char buf[32]{};
    const std::size_t n = std::min(text.size() - i, sizeof(buf) - 1);
    std::memcpy(buf, text.data() + i, n);
    char* end = nullptr;
    const long v = std::strtol(buf, &end, 10);
    if (end == buf) {
        return false;
    }
    while (*end != '\0' && std::isspace(static_cast<unsigned char>(*end))) {
        ++end;
    }
    if (*end != '\0' || v < 5'000 || v > 130'000) {
        return false;
    }
    out_c = static_cast<float>(v) / 1000.0f;
    return true;
}

/// Maps a metric value to a gauge tone: 0 = cool/normal, 1 = warm/amber, 2 = hot/red.
constexpr int GaugeTone(float value, float warn, float hot) {
    if (value >= hot) {
        return 2;
    }
    if (value >= warn) {
        return 1;
    }
    return 0;
}

/// Maps a metric value to a normalized 0..1 gauge bar fill.
constexpr float GaugeFill(float value, float lo, float hi) {
    if (!(hi > lo)) {
        return 0.0f;
    }
    return std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f);
}

struct BottleneckInput {
    float cpu_pct = -1.0f;
    float gpu_pct = -1.0f;
    ThermalReading thermal{};
    double emulation_speed = 0.0; ///< 1.0 = 100% full speed
    double game_fps = 0.0;
    uint32_t slow_frames = 0;
    uint32_t late_frames = 0;
};

struct BottleneckVerdict {
    const char* label = "None";
    int tone = 0; ///< 0 normal, 1 amber, 2 red
};

/// Classifies the primary performance limiting factor for the VR Stats HUD (inspired by GameNative
/// PR #2315): GPU, CPU, Thermal, combined GPU/CPU + Thermal, FPS Cap, or None.
constexpr BottleneckVerdict ClassifyLimitingFactor(const BottleneckInput& in) {
    const bool thermal_hot = (in.thermal.have_cpu && in.thermal.cpu_c >= 85.0f) ||
                             (in.thermal.have_gpu && in.thermal.gpu_c >= 85.0f);
    const bool gpu_high = in.gpu_pct >= 85.0f;
    const bool gpu_max = in.gpu_pct >= 94.0f;
    const bool cpu_high = in.cpu_pct >= 85.0f;
    const bool cpu_max = in.cpu_pct >= 94.0f;
    const bool emu_slow = in.emulation_speed > 0.05 && in.emulation_speed < 0.94;
    const bool gpu_bound = gpu_high && (!cpu_high || in.gpu_pct >= in.cpu_pct);
    const bool cpu_bound = (cpu_high && !gpu_bound) || (emu_slow && !gpu_high);

    if (gpu_bound && thermal_hot) {
        return {"GPU + Thermal", 2};
    }
    if (cpu_bound && thermal_hot) {
        return {"CPU + Thermal", 2};
    }
    if (thermal_hot) {
        return {"Thermal", 2};
    }
    if (gpu_bound) {
        return {"GPU", gpu_max ? 2 : 1};
    }
    if (cpu_bound) {
        return {"CPU", cpu_max ? 2 : 1};
    }
    if (in.game_fps > 1.0 && in.emulation_speed >= 0.96 && in.slow_frames == 0 &&
        in.late_frames == 0) {
        return {"FPS Cap", 0};
    }
    return {"None", 0};
}

class ThermalSampler {
public:
    static constexpr std::size_t kMaxZones = 48;

    ThermalSampler() {
        Open();
    }
    ~ThermalSampler() {
        Close();
    }
    ThermalSampler(const ThermalSampler&) = delete;
    ThermalSampler& operator=(const ThermalSampler&) = delete;

    ThermalReading Sample() const {
        ThermalReading r{};
#ifndef _WIN32
        char buf[32];
        for (std::size_t i = 0; i < count_; ++i) {
            const ssize_t n = ::pread(fds_[i], buf, sizeof(buf) - 1, 0);
            if (n <= 0) {
                continue;
            }
            buf[n] = '\0';
            float c = 0.0f;
            if (!ParseThermalMilliC(std::string_view{buf, static_cast<std::size_t>(n)}, c)) {
                continue;
            }
            if (kinds_[i] == ThermalZoneKind::Cpu) {
                if (!r.have_cpu || c > r.cpu_c) {
                    r.cpu_c = c;
                }
                r.have_cpu = true;
            } else if (kinds_[i] == ThermalZoneKind::Gpu) {
                if (!r.have_gpu || c > r.gpu_c) {
                    r.gpu_c = c;
                }
                r.have_gpu = true;
            }
        }
#endif
        return r;
    }

private:
    void Open() {
#ifndef _WIN32
        std::error_code ec;
        for (const auto& entry :
             std::filesystem::directory_iterator("/sys/class/thermal", ec)) {
            if (count_ >= kMaxZones) {
                break;
            }
            const std::string name = entry.path().filename().string();
            if (name.rfind("thermal_zone", 0) != 0) {
                continue;
            }
            std::ifstream tf(entry.path() / "type");
            std::string type;
            if (!std::getline(tf, type)) {
                continue;
            }
            while (!type.empty() && (type.back() == '\r' || type.back() == '\n' ||
                                     type.back() == ' ')) {
                type.pop_back();
            }
            const ThermalZoneKind kind = ClassifyThermalZone(type);
            if (kind == ThermalZoneKind::Other) {
                continue;
            }
            const std::string temp_path = (entry.path() / "temp").string();
            const int fd = ::open(temp_path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                continue;
            }
            fds_[count_] = fd;
            kinds_[count_] = kind;
            ++count_;
        }
#endif
    }

    void Close() {
#ifndef _WIN32
        for (std::size_t i = 0; i < count_; ++i) {
            if (fds_[i] >= 0) {
                ::close(fds_[i]);
            }
        }
#endif
        count_ = 0;
    }

    std::size_t count_ = 0;
    std::array<int, kMaxZones> fds_{};
    std::array<ThermalZoneKind, kMaxZones> kinds_{};
};

} // namespace FrameXr::Vis
