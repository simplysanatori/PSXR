// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR next-memory: the memory check of a texture preload (Azahar VR's preload stop). The host's
// copy is src/vr/libretro/psxr_libretro_vr.h; the layout must match it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifndef RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK
/* A core preloading its texture pack asks every 8 textures or 64 MiB whether memory runs too low to
 * go on (data: struct retro_psxr_preload_check *): the host sets `stop`. Once the core stopped (and
 * dropped what it preloaded), it calls again with `stopped` set: the host tells the player. NULL
 * data: is the call there? */
#define RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK (0x5070 | RETRO_ENVIRONMENT_PRIVATE)
struct retro_psxr_preload_check
{
  uint32_t loaded; /* textures preloaded so far */
  uint32_t total;  /* of how many */
  uint64_t bytes;  /* what they hold */
  bool stopped;    /* the core stopped the preload (the host only tells the player) */
  bool stop;       /* the host: stop now */
};
#endif
