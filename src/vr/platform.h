// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/frame_xr/platform.h (fix/super-res-stabilise b10dbbfca);
// PSXR's namespace, PSXR_OPENXR_LOADER, the Steam Frame checks and the vrcmd paths added.

#pragma once

#include <cstdlib>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// PSXR: names of ours that windows.h defines away
#undef near
#undef far
#undef NEAR // these two stand for near and far: empty, for zlib.h and Windows' other headers
#undef FAR
#define NEAR
#define FAR
#undef GetObject
#else
#include <dlfcn.h>
#endif

// AzaharVR: the few things the OpenXR frontend does that differ between Linux (the Steam Frame and
// PC) and Windows, in one place. The Linux side is what the frontend always did; the Windows side
// is plain Win32 and has not been compiled yet (no Windows SDK on the desktop; CI's windows-msvc
// job is its first build).
//
// PSXR: the same split for src/vr. Everything POSIX-only (signals, /proc, dirent) stays out of
// the module's core files: the libretro host keeps its own (src/vr/libretro, src/vr/host).
namespace PSXR::VR::Platform {

#ifdef _WIN32
inline constexpr bool kWindows = true;
inline constexpr bool kAndroid = false;
/// Khronos's loader, shipped beside the program (SteamVR's runtime is found through the registry).
inline constexpr const char* kOpenXrLoaders[] = {"openxr_loader.dll"};
inline constexpr const char* kVulkanLoaders[] = {"vulkan-1.dll"};
#elif defined(__ANDROID__)
inline constexpr bool kWindows = false;
inline constexpr bool kAndroid = true;
/// Meta OpenXR Mobile SDK loader bundled in APK jniLibs/arm64-v8a/.
inline constexpr const char* kOpenXrLoaders[] = {"libopenxr_loader.so"};
inline constexpr const char* kVulkanLoaders[] = {"libvulkan.so"};
#else
inline constexpr bool kWindows = false;
inline constexpr bool kAndroid = false;
/// SteamVR's own loader on the Frame first, then the system's (PC Linux: the tarball's or the
/// distribution's).
inline constexpr const char* kOpenXrLoaders[] = {"/opt/steamvr/bin/linuxarm64/libopenxr_loader.so",
                                                 "libopenxr_loader.so.1", "libopenxr_loader.so"};
inline constexpr const char* kVulkanLoaders[] = {"libvulkan.so.1", "libvulkan.so"};
#endif

/// PSXR: the environment variable that names an OpenXR loader to try first (a desktop test with
/// the mock runtime points it at an x86_64 loader).
inline constexpr const char* kOpenXrLoaderEnv = "PSXR_OPENXR_LOADER";

/// PSXR: a build that may run on the Steam Frame (SteamOS, Linux aarch64). Whether it does is
/// known only at run time (IsSteamFrameRuntime): the same aarch64 build runs under qemu.
#if defined(__linux__) && !defined(__ANDROID__) && defined(__aarch64__)
inline constexpr bool kMaySteamFrame = true;
#else
inline constexpr bool kMaySteamFrame = false;
#endif

/// PSXR: the Frame's SteamVR, by the system name the runtime reports (xrGetSystemProperties) and
/// its runtime name. Frame-only behaviour (the 120 Hz request, vrcmd) checks this.
inline bool IsSteamFrameRuntime(const std::string& runtime_name, const std::string& system_name) {
    if (!kMaySteamFrame) {
        return false;
    }
    return runtime_name.find("SteamVR") != std::string::npos &&
           system_name.find("Frame") != std::string::npos;
}

/// PSXR: a build for headsets that run the game themselves, whose GPU has little to spare (the
/// Steam Frame, Android). PSXR_STANDALONE=1 or 0 says otherwise: the desktop's tests of it.
inline bool Standalone() {
    static const bool on = [] {
        const char* e = std::getenv("PSXR_STANDALONE");
        return e && (e[0] == '0' || e[0] == '1') ? e[0] == '1' : kAndroid || kMaySteamFrame;
    }();
    return on;
}

/// PSXR: what a libretro core's file name ends with, and the characters that end a folder in a path
/// (Windows takes both; elsewhere a backslash is part of a name).
#ifdef _WIN32
inline constexpr const char* kCoreSuffix = ".dll";
inline constexpr const char* kSlashes = "/\\";
#else
inline constexpr const char* kCoreSuffix = ".so";
inline constexpr const char* kSlashes = "/";
#endif

/// PSXR: the player's home folder ("" when the system doesn't say).
inline std::string HomeFolder() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return home ? home : "";
}

/// PSXR: SteamVR's vrcmd on the Frame and on PC Linux (for dock and overlay jobs, later lanes).
inline constexpr const char* kVrcmdPaths[] = {"/opt/steamvr/bin/linuxarm64/vrcmd",
                                              "/opt/steamvr/bin/linux64/vrcmd"};

/// Linux-desktop-only parts (see above): false on Windows and Android, where they are stubs.
inline constexpr bool kHasWatchdog = !kWindows && !kAndroid;
inline constexpr bool kHasEvdev = !kWindows && !kAndroid;
inline constexpr bool kHasMemoryGuard = !kWindows && !kAndroid;

/// A shared library, opened now with its symbols kept local; null on failure (LibraryError says why).
inline void* OpenLibrary(const char* path) {
#ifdef _WIN32
    // PSXR: paths are UTF-8; one with a folder also finds the DLLs beside the library.
    const int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    std::wstring wide(n > 0 ? static_cast<std::size_t>(n) : 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide.data(), n);
    bool folder = false;
    for (wchar_t& c : wide) {
        c = c == L'/' ? L'\\' : c;
        folder |= c == L'\\';
    }
    return reinterpret_cast<void*>(
        folder ? LoadLibraryExW(wide.c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)
               : LoadLibraryW(wide.c_str()));
#else
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
}

inline void* LibrarySymbol(void* library, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(library), name));
#else
    return dlsym(library, name);
#endif
}

/// PSXR: lets go of an OpenLibrary (a core that isn't kept loaded).
inline void CloseLibrary(void* library) {
#ifdef _WIN32
    FreeLibrary(reinterpret_cast<HMODULE>(library));
#else
    dlclose(library);
#endif
}

/// Why the last OpenLibrary failed.
inline std::string LibraryError() {
#ifdef _WIN32
    return "Windows error " + std::to_string(GetLastError());
#else
    const char* e = dlerror();
    return e ? e : "unknown";
#endif
}

} // namespace PSXR::VR::Platform
