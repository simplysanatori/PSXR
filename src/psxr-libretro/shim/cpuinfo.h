// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Minimal stand-in for the cpuinfo library in the libretro core. system.cpp only needs the
// SSE4.1 check, the cache line sizes (a warning) and the CPU name (a log line).

#pragma once

#include <cstdint>
#ifdef _MSC_VER
#include <intrin.h>
#endif

struct cpuinfo_cache
{
  uint32_t line_size;
};

struct cpuinfo_package
{
  char name[48];
  uint32_t processor_count;
  uint32_t core_count;
  uint32_t cluster_count;
};

static inline bool cpuinfo_initialize()
{
  return false;
}

#if defined(__x86_64__) || defined(_M_X64)
static inline bool cpuinfo_has_x86_sse4_1()
{
#ifdef _MSC_VER
  int regs[4] = {};
  __cpuid(regs, 1);
  return (regs[2] & (1 << 19)) != 0;
#else
  return __builtin_cpu_supports("sse4.1");
#endif
}
#endif

static inline uint32_t cpuinfo_get_l1i_caches_count()
{
  return 0;
}
static inline uint32_t cpuinfo_get_l1d_caches_count()
{
  return 0;
}
static inline uint32_t cpuinfo_get_l2_caches_count()
{
  return 0;
}
static inline const cpuinfo_cache* cpuinfo_get_l1i_cache(uint32_t)
{
  return nullptr;
}
static inline const cpuinfo_cache* cpuinfo_get_l1d_cache(uint32_t)
{
  return nullptr;
}
static inline const cpuinfo_cache* cpuinfo_get_l2_cache(uint32_t)
{
  return nullptr;
}
static inline const cpuinfo_package* cpuinfo_get_package(uint32_t)
{
  return nullptr;
}
