// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR: split from libretro_core.cpp. What a core leaves in the process, for the log and to put back: signal
// handlers, threads, and whether its library is still mapped.
//
// Windows has no table of handlers to read or put back: a core adds a vectored exception handler to a list and
// only its own handle takes it out, so both cores remove theirs in retro_deinit. There Take, Restore and
// DiffSignals do nothing.

#pragma once

#include "libretro_frontend.h"

#include <string>
#include <vector>

#ifdef _WIN32
#include "vr/platform.h"

#include <tlhelp32.h>
#else
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <iterator>
#endif

namespace PSXR::Libretro {

#ifdef _WIN32

struct SignalSnapshot
{
  void Take() {}
  void Restore() const {}
};

inline void DiffSignals(const char*, const SignalSnapshot&, const SignalSnapshot&) {}

// The process's threads by their descriptions ("" for one without).
inline std::vector<std::string> ThreadNames()
{
  std::vector<std::string> names;
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE)
    return names;
  THREADENTRY32 entry = {};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
  {
    if (entry.th32OwnerProcessID != GetCurrentProcessId())
      continue;
    std::string name;
    if (const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID))
    {
      PWSTR text = nullptr;
      if (SUCCEEDED(GetThreadDescription(thread, &text)) && text)
      {
        for (const wchar_t* c = text; *c; c++)
          name += *c < 0x80 ? static_cast<char>(*c) : '?';
        LocalFree(text);
      }
      CloseHandle(thread);
    }
    names.push_back(name);
  }
  CloseHandle(snapshot);
  return names;
}

// A library by its file name, whatever folder it came from.
inline bool Mapped(const std::string& path)
{
  const size_t slash = path.find_last_of(VR::Platform::kSlashes);
  const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  return GetModuleHandleA(name.c_str()) != nullptr;
}

#else

inline constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGSYS, SIGFPE, SIGABRT, SIGTRAP};

struct SignalSnapshot
{
  struct sigaction sa[sizeof(kSignals) / sizeof(kSignals[0])];
  void Take()
  {
    for (size_t i = 0; i < std::size(kSignals); i++)
      sigaction(kSignals[i], nullptr, &sa[i]);
  }
  void Restore() const
  {
    for (size_t i = 0; i < std::size(kSignals); i++)
      sigaction(kSignals[i], &sa[i], nullptr);
  }
};

inline void* HandlerAddress(const struct sigaction& sa)
{
  return (sa.sa_flags & SA_SIGINFO) ? reinterpret_cast<void*>(sa.sa_sigaction) : reinterpret_cast<void*>(sa.sa_handler);
}

inline std::string DescribeHandler(const struct sigaction& sa)
{
  void* addr = HandlerAddress(sa);
  if (addr == reinterpret_cast<void*>(SIG_DFL))
    return "SIG_DFL";
  if (addr == reinterpret_cast<void*>(SIG_IGN))
    return "SIG_IGN";
  Dl_info info = {};
  char buf[512];
  if (dladdr(addr, &info) && info.dli_fname)
  {
    const char* base = std::strrchr(info.dli_fname, '/');
    std::snprintf(buf, sizeof(buf), "%s:%s", base ? base + 1 : info.dli_fname,
                  info.dli_sname ? info.dli_sname : "?");
  }
  else
  {
    std::snprintf(buf, sizeof(buf), "%p (not in any loaded object)", addr);
  }
  return buf;
}

inline void DiffSignals(const char* when, const SignalSnapshot& before, const SignalSnapshot& after)
{
  for (size_t i = 0; i < std::size(kSignals); i++)
  {
    if (HandlerAddress(before.sa[i]) != HandlerAddress(after.sa[i]))
      Log("%s: %s %s -> %s", when, strsignal(kSignals[i]), DescribeHandler(before.sa[i]).c_str(),
          DescribeHandler(after.sa[i]).c_str());
  }
}

inline std::vector<std::string> ThreadNames()
{
  std::vector<std::string> names;
  if (DIR* d = opendir("/proc/self/task"))
  {
    while (dirent* e = readdir(d))
    {
      if (e->d_name[0] == '.')
        continue;
      std::ifstream f(std::string("/proc/self/task/") + e->d_name + "/comm");
      std::string name;
      std::getline(f, name);
      names.push_back(name);
    }
    closedir(d);
  }
  return names;
}

inline bool Mapped(const std::string& path)
{
  char real[PATH_MAX];
  const std::string want = realpath(path.c_str(), real) ? real : path;
  std::ifstream maps("/proc/self/maps");
  std::string line;
  while (std::getline(maps, line))
  {
    if (line.find(want) != std::string::npos)
      return true;
  }
  return false;
}

#endif

} // namespace PSXR::Libretro
