// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR display: Azahar VR's LOG_INFO, LOG_WARNING and LOG_ERROR (common/logging/log.h, fmt
// strings) on PCSX2's console, for the Qt files copied from Azahar (frame_mirror, frame_offscreen,
// frame_flat_dialog). The category is Azahar's and is dropped.

#pragma once

#include "common/Console.h"

#define LOG_INFO(category, ...) Console.WriteLnFmt(__VA_ARGS__)
#define LOG_WARNING(category, ...) Console.WarningFmt(__VA_ARGS__)
#define LOG_ERROR(category, ...) Console.ErrorFmt(__VA_ARGS__)
