// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Stand-in for SoundTouch in the libretro core. The core never time-stretches (the frontend
// paces audio and the null stream has stretching off), so only the setting ids are needed.

#pragma once

#define SETTING_USE_AA_FILTER 0
#define SETTING_AA_FILTER_LENGTH 1
#define SETTING_USE_QUICKSEEK 2
#define SETTING_SEQUENCE_MS 3
#define SETTING_SEEKWINDOW_MS 4
#define SETTING_OVERLAP_MS 5
