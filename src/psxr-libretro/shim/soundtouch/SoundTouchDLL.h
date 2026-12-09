// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// No-op SoundTouch C API for the libretro core: stretching is always off there.

#pragma once

#include <cstddef>

static inline void* soundtouch_createInstance()
{
  return nullptr;
}
static inline void soundtouch_destroyInstance(void*)
{
}
static inline void soundtouch_setRate(void*, float)
{
}
static inline void soundtouch_setTempo(void*, float)
{
}
static inline void soundtouch_setChannels(void*, unsigned int)
{
}
static inline void soundtouch_setSampleRate(void*, unsigned int)
{
}
static inline int soundtouch_setSetting(void*, int, int)
{
  return 0;
}
static inline void soundtouch_clear(void*)
{
}
static inline void soundtouch_putSamples(void*, const float*, unsigned int)
{
}
static inline unsigned int soundtouch_receiveSamples(void*, float*, unsigned int)
{
  return 0;
}
