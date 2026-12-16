// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: Azahar's LOG_* for the shared files that log (frame_xr/dynamic_resolution.cpp),
// formatted with fmt and written by PSXR's log (src/vr/dynamic_res.cpp sets the writer).

#pragma once

#include <string>

#include <fmt/format.h>

namespace PSXR::VR::SharedLog {
/// 0 info, 1 warning, 2 error; nullptr: nothing is written.
inline void (*g_write)(int level, const std::string& text) = nullptr;
inline void Write(int level, const std::string& text) {
    if (g_write) {
        g_write(level, text);
    }
}
} // namespace PSXR::VR::SharedLog

#define LOG_DEBUG(cls, ...) ((void)0)
#define LOG_TRACE(cls, ...) ((void)0)
#define LOG_INFO(cls, ...) ::PSXR::VR::SharedLog::Write(0, ::fmt::format(__VA_ARGS__))
#define LOG_WARNING(cls, ...) ::PSXR::VR::SharedLog::Write(1, ::fmt::format(__VA_ARGS__))
#define LOG_ERROR(cls, ...) ::PSXR::VR::SharedLog::Write(2, ::fmt::format(__VA_ARGS__))
#define LOG_CRITICAL(cls, ...) ::PSXR::VR::SharedLog::Write(2, ::fmt::format(__VA_ARGS__))
