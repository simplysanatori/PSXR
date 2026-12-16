// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// AzaharVR cpuwide: since the Steam Frame's SteamOS 0.5.11 (build 20261201) every app Steam starts
// inherits CPUAffinity=0-4 from /etc/systemd/user.conf: the two small cores and three of the six
// fast ones, without the prime core. It is only an inherited mask (no cpuset), so the program
// widens it to every online CPU at start, before any thread is made (they inherit it). The
// setting "Use All CPU Cores" (vr_use_all_cpu_cores) then applies the choice to every thread.
// The test switch AZAHARFRAME_CPU_AFFINITY overrides the setting: keep never widens, all always
// does. Linux only, not Android (elsewhere these do nothing and Narrowed() is false).

#pragma once

#include <string>

namespace Common::CpuAffinity {

/// In main, before any thread: record the mask the session gave, then widen the process's CPU
/// set to every online CPU (not with AZAHARFRAME_CPU_AFFINITY=keep). May be called again: it
/// records the current mask anew.
void WidenAtStart();

/// What WidenAtStart did, for the log once logging runs (empty when nothing was done).
const std::string& StartNote();

/// The session started with fewer CPUs than are online (only then does the setting matter).
bool Narrowed();

/// Sets the CPU set of every thread of the process: every online CPU (all) or the mask recorded at
/// start. New threads inherit it from their creator. AZAHARFRAME_CPU_AFFINITY=keep|all overrides
/// `all`. Does nothing unless Narrowed(). Logs once per change.
void Apply(bool all);

} // namespace Common::CpuAffinity
