// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: the two Azahar settings frame_xr/dynamic_resolution.cpp reads, filled by PSXR
// (src/vr/dynamic_res.cpp) from its own store each second: Dynamic Resolution on or off
// (VR/dynamic_resolution) and the console's Internal Resolution setting (the floor).

#pragma once

#include <atomic>
#include <cstdint>

namespace Settings {

template <typename T>
class HostValue {
public:
    T GetValue() const {
        return value.load(std::memory_order_relaxed);
    }
    void SetValue(T v) {
        value.store(v, std::memory_order_relaxed);
    }

private:
    std::atomic<T> value{};
};

struct Values {
    HostValue<bool> vr_dynamic_resolution;
};
inline Values values;

struct Graphics {
    HostValue<std::uint32_t> resolution_factor;
};
inline Graphics running_graphics;
inline Graphics& RunningGraphics() {
    return running_graphics;
}

} // namespace Settings
