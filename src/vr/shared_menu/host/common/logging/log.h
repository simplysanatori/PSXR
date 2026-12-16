// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own common/logging/log.h for the shared files (src/vr_shared) that log, as
// Azahar's LOG_INFO(Frontend, "{}", ...) does: the line formatted with fmt and written to PSXR's
// log (vr/log.h). The class name (Frontend) is dropped.

#pragma once

#include <fmt/format.h>

#include "vr/log.h"

#define PSXR_SHARED_LOG(level, ...)                                                             \
    ::PSXR::VR::Log::Write(::PSXR::VR::Log::Level::level, "%s",                                \
                           ::fmt::format(__VA_ARGS__).c_str())
#define LOG_DEBUG(log_class, ...) PSXR_SHARED_LOG(Debug, __VA_ARGS__)
#define LOG_INFO(log_class, ...) PSXR_SHARED_LOG(Info, __VA_ARGS__)
#define LOG_WARNING(log_class, ...) PSXR_SHARED_LOG(Warning, __VA_ARGS__)
#define LOG_ERROR(log_class, ...) PSXR_SHARED_LOG(Error, __VA_ARGS__)
