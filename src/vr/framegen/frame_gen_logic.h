// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// Pure pacing, status, and DLL path discovery for Lossless Scaling Frame Generation (LSFG).
// PSXR frame gen: Azahar VR's src/frame_xr/vis/frame_gen_logic.h (fix/super-res-stabilise
// 3bb6fc016), PSXR's namespace, PSXR_LSFG_DLL for AZAHARFRAME_LSFG_DLL; the rest as Azahar's.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace PSXR::VR::FrameGen {

enum class FrameGenState : uint8_t {
    Off = 0,
    Active = 1,
    MissingDll = 2,
    UnsupportedGpu = 3,
    Error = 4,
};

/// Live LSFG runtime state for the VR Graphics menu badge.
inline std::atomic<uint8_t> g_frame_gen_state{static_cast<uint8_t>(FrameGenState::Off)};

struct FrameGenLiveStats {
    uint32_t generated_fps = 0; ///< Unique LSFG-generated frames shown per second
    uint32_t total_fps = 0;     ///< Real + generated unique frames shown per second
};

inline std::atomic<uint64_t> g_frame_gen_fps_packed{0};

inline void SetFrameGenLiveStats(uint32_t generated_fps, uint32_t total_fps) {
    const uint64_t packed =
        (static_cast<uint64_t>(generated_fps) << 32) | static_cast<uint64_t>(total_fps);
    g_frame_gen_fps_packed.store(packed, std::memory_order_relaxed);
}

inline FrameGenLiveStats GetFrameGenLiveStats() {
    const uint64_t packed = g_frame_gen_fps_packed.load(std::memory_order_relaxed);
    return {static_cast<uint32_t>(packed >> 32), static_cast<uint32_t>(packed & 0xFFFFFFFFu)};
}

/// Counts unique real and generated frames presented over 1-second windows for the Stats HUD.
struct FrameGenRateCounter {
    int64_t window_start_ns = 0;
    uint64_t last_frame_id = 0;
    int last_slot = -1;
    uint32_t win_gen = 0;
    uint32_t win_total = 0;
    FrameGenLiveStats published{};

    void Reset() {
        window_start_ns = 0;
        last_frame_id = 0;
        last_slot = -1;
        win_gen = 0;
        win_total = 0;
        published = {};
    }

    /// Call once per XR refresh for eye 0 with the active frame counter, chosen slot, and whether
    /// that slot is a generated intermediate frame (`slot < cur_ngen && ready`).
    /// Returns true when a new 1-second window was published.
    bool NotePresented(int64_t now_ns, uint64_t frame_id, int slot, bool is_generated) {
        if (window_start_ns == 0) {
            window_start_ns = now_ns;
        }
        if (frame_id != last_frame_id || slot != last_slot) {
            last_frame_id = frame_id;
            last_slot = slot;
            win_total++;
            if (is_generated) {
                win_gen++;
            }
        }
        const int64_t dt_ns = now_ns - window_start_ns;
        if (dt_ns >= 1'000'000'000LL) {
            const double sec = static_cast<double>(dt_ns) * 1.0e-9;
            published.generated_fps = static_cast<uint32_t>(std::lround(win_gen / sec));
            published.total_fps = static_cast<uint32_t>(std::lround(win_total / sec));
            window_start_ns = now_ns;
            win_gen = 0;
            win_total = 0;
            return true;
        }
        return false;
    }
};

inline FrameGenState GetFrameGenState() {
    return static_cast<FrameGenState>(g_frame_gen_state.load(std::memory_order_relaxed));
}

inline void SetFrameGenState(FrameGenState s) {
    g_frame_gen_state.store(static_cast<uint8_t>(s), std::memory_order_relaxed);
}

/// AzaharVR: Import Lossless.dll asked for a new look for the DLL (FrameGen takes it on the XR
/// thread: the next probe at once, not after its 2 s wait).
inline std::atomic<bool> g_frame_gen_recheck{false};

/// Looks for Lossless.dll again: a state that keeps the screens' own path (no DLL, or an error)
/// goes back to Off, so Frame Generation's path runs and probes at once.
inline void RequestFrameGenRecheck() {
    g_frame_gen_recheck.store(true, std::memory_order_relaxed);
    const FrameGenState s = GetFrameGenState();
    if (s == FrameGenState::MissingDll || s == FrameGenState::Error) {
        SetFrameGenState(FrameGenState::Off);
    }
}

/// Where Import Lossless.dll puts the file: the first place CandidateLosslessDllPaths looks after
/// PSXR_LSFG_DLL.
inline std::string ImportedLosslessDllPath(const std::string& user_dir) {
    if (user_dir.empty()) {
        return {};
    }
    return user_dir.back() == '/' ? user_dir + "lsfg/Lossless.dll" : user_dir + "/lsfg/Lossless.dll";
}

/// What Import Lossless.dll did (the default, a failure: a job that threw reads as one).
enum class LosslessImport : uint8_t {
    NotRead,     ///< the file could not be read
    NotLossless, ///< not a PE file, or it lacks the LSFG shaders
    NotCopied,   ///< the copy into the user folder failed
    Imported,
};

/// AzaharVR: checks `from` is Lossless Scaling's Lossless.dll (its LSFG shaders are there) and
/// copies it to ImportedLosslessDllPath(user_dir) (a temporary file, then a rename). Then
/// RequestFrameGenRecheck. Blocking file work: off the GUI and XR threads (lsfg_import.cpp).
LosslessImport ImportLosslessDll(const std::string& from, const std::string& user_dir);
/// The toast for it (drafts).
const char* LosslessImportToast(LosslessImport result);

/// vr_frame_gen modes: 0 Off, 1 2x, 2 3x, 3 Target 60 FPS, 4 Target 90 FPS, 5 Target 120 FPS.
inline constexpr uint32_t kFrameGenMaxMode = 5;
inline constexpr int kFrameGenMaxGenerations = 3; // up to 4x total (30 -> 120 FPS)

constexpr bool FrameGenEnabled(uint32_t mode) {
    return mode >= 1 && mode <= kFrameGenMaxMode;
}

/// Fixed multiplier for modes 1 (2x) and 2 (3x); returns 1 for Off or Target-FPS modes.
constexpr int FrameGenFixedMultiplier(uint32_t mode) {
    return mode == 1 ? 2 : (mode == 2 ? 3 : 1);
}

/// Target output FPS for modes 3 (60), 4 (90), 5 (120); returns 0 for Off or fixed multipliers.
constexpr int FrameGenTargetFps(uint32_t mode) {
    switch (mode) {
    case 3:
        return 60;
    case 4:
        return 90;
    case 5:
        return 120;
    default:
        return 0;
    }
}

/// Maps setting vr_frame_gen_flow (25..100 %) to LSFG optical-flow scale [0.25, 1.0].
constexpr float FrameGenFlowScale(uint32_t pct) {
    return static_cast<float>(std::clamp(pct, 25u, 100u)) / 100.0f;
}

/// Pure VR-refresh pacer for LSFG: supports fixed multipliers (2x, 3x) and adaptive Target FPS
/// (60, 90, 120 FPS, including fractional ratios like 60->90 via credit accumulation and 4x for
/// 30->120). Slots 0 .. cur_ngen-1 are generated frames between N-1 and N; slot cur_ngen is real N.
struct FrameGenPacer {
    static constexpr int64_t kMinIntervalNs = 10'000'000;  // 100 FPS
    static constexpr int64_t kMaxIntervalNs = 100'000'000; // 10 FPS
    static constexpr int64_t kDefaultIntervalNs = 33'333'333;

    int64_t arrival_ns = 0;
    int64_t interval_ns = kDefaultIntervalNs;
    float output_credit = 0.0f;
    int cur_ngen = 0;
    int last_slot = 0;
    uint32_t last_mode = 0;

    void Reset() {
        arrival_ns = 0;
        interval_ns = kDefaultIntervalNs;
        output_credit = 0.0f;
        cur_ngen = 0;
        last_slot = 0;
        last_mode = 0;
    }

    /// Call once when a new game frame arrives; returns how many intermediate frames [0..3] to
    /// generate between N-1 and N for this game frame. When `display_hz` >= 40 Hz is known, both
    /// fixed multipliers (2x/3x) and Target FPS modes cap total output rate to `display_hz` via
    /// fractional credit accumulation (e.g. 60 FPS x2 on 90 Hz generates 60+30 = 90 FPS, and
    /// 40 FPS x2 on 60 Hz generates 40+20 = 60 FPS, matching GameNative PR #2484).
    int OnGameFrame(int64_t now_ns, uint32_t mode, float display_hz = 0.0f) {
        if (mode != last_mode) {
            output_credit = 0.0f;
            last_mode = mode;
        }
        if (arrival_ns > 0 && now_ns > arrival_ns) {
            const int64_t dt = now_ns - arrival_ns;
            if (dt >= kMinIntervalNs && dt <= kMaxIntervalNs) {
                interval_ns = (interval_ns * 3 + dt) / 4;
            }
        }
        arrival_ns = now_ns;
        last_slot = 0;

        if (!FrameGenEnabled(mode)) {
            cur_ngen = 0;
            output_credit = 0.0f;
            return 0;
        }
        const float dt_sec = static_cast<float>(interval_ns) * 1.0e-9f;
        const float source_fps = dt_sec > 0.0f ? (1.0f / dt_sec) : 30.0f;
        const int target_fps = FrameGenTargetFps(mode);
        float desired_outputs = 1.0f;
        if (target_fps <= 0) {
            const float mult = static_cast<float>(FrameGenFixedMultiplier(mode));
            if (display_hz >= 40.0f) {
                const float capped_fps = std::min(source_fps * mult, display_hz);
                desired_outputs = dt_sec * capped_fps;
            } else {
                output_credit = 0.0f;
                cur_ngen =
                    std::clamp(FrameGenFixedMultiplier(mode) - 1, 0, kFrameGenMaxGenerations);
                return cur_ngen;
            }
        } else {
            const float effective_target =
                display_hz >= 40.0f ? std::min(static_cast<float>(target_fps), display_hz)
                                    : static_cast<float>(target_fps);
            desired_outputs = dt_sec * effective_target;
        }
        // Adaptive / panel-capped fractional credit accumulation:
        // e.g. 30->120 yields 3 gens (4x), 60->120 yields 1 gen (2x), 60->90 and 40->60 alternate
        // 1 and 0, and 60->60 cleanly yields 0 (automatic bypass).
        if (desired_outputs <= 1.02f) {
            output_credit = 0.0f;
            cur_ngen = 0;
            return 0;
        }
        output_credit += desired_outputs;
        const int outputs = std::max(1, static_cast<int>(std::floor(output_credit + 1.0e-4f)));
        cur_ngen = std::min(outputs - 1, kFrameGenMaxGenerations);
        output_credit -= static_cast<float>(cur_ngen + 1);
        if (output_credit < 0.0f) {
            output_credit = 0.0f;
        } else if (cur_ngen == kFrameGenMaxGenerations && output_credit >= 1.0f) {
            output_credit = std::fmod(output_credit, 1.0f);
        }
        return cur_ngen;
    }

    /// Returns slot index in [0, cur_ngen]. Slots `0..cur_ngen-1` are generated frames;
    /// slot `cur_ngen` is the real game frame. Falls back to `cur_ngen` when warming up or paused.
    int PickSlot(int64_t now_ns, bool ready) {
        if (cur_ngen <= 0 || !ready || arrival_ns <= 0) {
            return std::max(0, cur_ngen);
        }
        const int total = cur_ngen + 1;
        const int64_t elapsed = std::max<int64_t>(0, now_ns - arrival_ns);
        if (elapsed >= interval_ns * 3) {
            last_slot = cur_ngen;
            return last_slot;
        }
        const int raw = static_cast<int>((elapsed * total) / std::max<int64_t>(1, interval_ns));
        const int slot = std::clamp(raw, last_slot, cur_ngen);
        last_slot = slot;
        return slot;
    }
};

/// Ordered candidate paths where the user's own Lossless.dll may live (never bundled).
inline std::vector<std::string> CandidateLosslessDllPaths(const std::string& user_dir,
                                                          const std::string& home_dir,
                                                          const std::string& env_override,
                                                          bool is_android) {
    std::vector<std::string> out;
    if (!env_override.empty()) {
        out.push_back(env_override);
    }
    auto join = [](const std::string& base, const char* rel) {
        if (base.empty()) {
            return std::string{};
        }
        return base.back() == '/' ? base + rel : base + "/" + rel;
    };
    if (!user_dir.empty()) {
        out.push_back(join(user_dir, "lsfg/Lossless.dll"));
        out.push_back(join(user_dir, "Lossless.dll"));
    }
    if (is_android) {
        out.emplace_back("/sdcard/Documents/Drivers/Lossless.dll");
        out.emplace_back("/sdcard/Documents/drivers/Lossless.dll");
        out.emplace_back("/sdcard/Documents/Emulation/bios/Lossless.dll");
        out.emplace_back("/sdcard/Download/Lossless.dll");
    } else if (!home_dir.empty()) {
        out.push_back(
            join(home_dir, ".local/share/Steam/steamapps/common/Lossless Scaling/Lossless.dll"));
        out.push_back(join(home_dir, ".steam/steam/steamapps/common/Lossless Scaling/Lossless.dll"));
        out.push_back(join(home_dir, ".var/app/com.valvesoftware.Steam/.local/share/Steam/"
                                     "steamapps/common/Lossless Scaling/Lossless.dll"));
        out.push_back(join(home_dir, "Documents/Drivers/Lossless.dll"));
        out.push_back(join(home_dir, "Documents/drivers/Lossless.dll"));
        out.push_back(join(home_dir, "Documents/Lossless.dll"));
    }
#ifdef _WIN32
    // AzaharVR: Steam's default library on Windows (HOME is usually unset there).
    out.emplace_back("C:/Program Files (x86)/Steam/steamapps/common/Lossless Scaling/Lossless.dll");
#endif
    return out;
}

} // namespace PSXR::VR::FrameGen
