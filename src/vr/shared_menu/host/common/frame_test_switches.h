// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own common/frame_test_switches.h for the shared files that read a test switch
// (common/cpu_affinity.cpp: AZAHARFRAME_CPU_AFFINITY=keep|all). Azahar's also reads a live file
// of switches; PSXR has none, so a switch is the environment variable of that name.

#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace Common::FrameTestSwitches {

inline std::optional<std::string> Value(std::string_view name) {
    const char* v = std::getenv(std::string(name).c_str());
    return v ? std::optional<std::string>(v) : std::nullopt;
}

} // namespace Common::FrameTestSwitches
