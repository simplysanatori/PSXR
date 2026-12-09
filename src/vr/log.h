// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR VR: the module's log. printf-style lines with a level; the program sets where they go
// (stderr by default). Stands in for Azahar's LOG_INFO(Frontend, ...) in the copied code, so
// src/vr needs no logging library of the emulator around it.

#pragma once

#include <cstdarg>

#if defined(__GNUC__) || defined(__clang__)
#define PSXR_VR_PRINTF(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#else
#define PSXR_VR_PRINTF(fmt_index, first_arg)
#endif

namespace PSXR::VR::Log {

enum class Level { Debug, Info, Warning, Error };

/// Where the lines go: one call per line, without the newline. Any thread.
using Sink = void (*)(Level level, const char* line);
void SetSink(Sink sink);

void Write(Level level, const char* format, ...) PSXR_VR_PRINTF(2, 3);
void WriteV(Level level, const char* format, std::va_list args);

} // namespace PSXR::VR::Log

#define VR_LOG_DEBUG(...) ::PSXR::VR::Log::Write(::PSXR::VR::Log::Level::Debug, __VA_ARGS__)
#define VR_LOG_INFO(...) ::PSXR::VR::Log::Write(::PSXR::VR::Log::Level::Info, __VA_ARGS__)
#define VR_LOG_WARNING(...) ::PSXR::VR::Log::Write(::PSXR::VR::Log::Level::Warning, __VA_ARGS__)
#define VR_LOG_ERROR(...) ::PSXR::VR::Log::Write(::PSXR::VR::Log::Level::Error, __VA_ARGS__)
