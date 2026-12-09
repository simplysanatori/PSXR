// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/frame_xr/xr_loader.cpp (b10dbbfca); PSXR's namespace and log.

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "vr/log.h"
#include "vr/platform.h" // AzaharVR: dlopen or LoadLibrary
#include "vr/xr_loader.h"

namespace PSXR::VR {

namespace {
XrFunctions g_functions;
void* g_loader = nullptr;
XrInstance g_instance = XR_NULL_HANDLE;
} // namespace

XrFunctions& Xr() {
    return g_functions;
}

bool LoadLoader() {
    if (g_loader) {
        return true;
    }
    // AzaharVR: the platform's loaders (platform.h; on Linux SteamVR's, then the system's).
    std::vector<const char*> candidates{std::getenv(Platform::kOpenXrLoaderEnv)};
    for (const char* name : Platform::kOpenXrLoaders) {
        candidates.push_back(name);
    }
    for (const char* path : candidates) {
        if (!path || !*path) {
            continue;
        }
        g_loader = Platform::OpenLibrary(path);
        if (g_loader) {
            VR_LOG_INFO("xr: OpenXR loader %s", path);
            break;
        }
        VR_LOG_INFO("xr: no OpenXR loader at %s (%s)", path, Platform::LibraryError().c_str());
    }
    if (!g_loader) {
        VR_LOG_ERROR("xr: no OpenXR loader found");
        return false;
    }
    g_functions.xrGetInstanceProcAddr =
        reinterpret_cast<PFN_xrGetInstanceProcAddr>(Platform::LibrarySymbol(g_loader, "xrGetInstanceProcAddr"));
    if (!g_functions.xrGetInstanceProcAddr) {
        VR_LOG_ERROR("xr: the OpenXR loader has no xrGetInstanceProcAddr");
        return false;
    }
#define FRAME_XR_LOAD(name)                                                                        \
    if (XR_FAILED(g_functions.xrGetInstanceProcAddr(                                               \
            XR_NULL_HANDLE, #name, reinterpret_cast<PFN_xrVoidFunction*>(&g_functions.name)))) {   \
        VR_LOG_ERROR("xr: the OpenXR loader has no " #name);                                \
        return false;                                                                              \
    }
    FRAME_XR_GLOBAL_FUNCTIONS(FRAME_XR_LOAD)
#undef FRAME_XR_LOAD
    // Optional pre-instance loader init (required on Android by XR_KHR_loader_init_android).
    if (XR_FAILED(g_functions.xrGetInstanceProcAddr(
            XR_NULL_HANDLE, "xrInitializeLoaderKHR",
            reinterpret_cast<PFN_xrVoidFunction*>(&g_functions.xrInitializeLoaderKHR)))) {
        g_functions.xrInitializeLoaderKHR = nullptr;
    }
    return true;
}

bool LoadInstanceFunctions(XrInstance instance) {
    g_instance = instance;
    bool ok = true;
#define FRAME_XR_LOAD(name)                                                                        \
    if (XR_FAILED(g_functions.xrGetInstanceProcAddr(                                               \
            instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&g_functions.name))) ||         \
        !g_functions.name) {                                                                       \
        VR_LOG_ERROR("xr: the runtime has no " #name);                                      \
        g_functions.name = nullptr;                                                                \
        ok = false;                                                                                \
    }
    FRAME_XR_INSTANCE_FUNCTIONS(FRAME_XR_LOAD)
#undef FRAME_XR_LOAD
#define FRAME_XR_LOAD_OPTIONAL(name)                                                               \
    if (XR_FAILED(g_functions.xrGetInstanceProcAddr(                                               \
            instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&g_functions.name)))) {         \
        g_functions.name = nullptr;                                                                \
    }
    FRAME_XR_EXTENSION_FUNCTIONS(FRAME_XR_LOAD_OPTIONAL)
#undef FRAME_XR_LOAD_OPTIONAL
    return ok;
}

void UnloadInstanceFunctions() {
    g_instance = XR_NULL_HANDLE;
#define FRAME_XR_CLEAR(name) g_functions.name = nullptr;
    FRAME_XR_INSTANCE_FUNCTIONS(FRAME_XR_CLEAR)
    FRAME_XR_EXTENSION_FUNCTIONS(FRAME_XR_CLEAR)
#undef FRAME_XR_CLEAR
}

void ForgetInstance() { // AzaharFrame flat2
    g_instance = XR_NULL_HANDLE;
}

const char* ResultName(XrResult result) {
    thread_local char buffer[XR_MAX_RESULT_STRING_SIZE];
    if (g_instance && g_functions.xrResultToString &&
        XR_SUCCEEDED(g_functions.xrResultToString(g_instance, result, buffer))) {
        return buffer;
    }
    std::snprintf(buffer, sizeof(buffer), "XrResult(%d)", static_cast<int>(result));
    return buffer;
}

} // namespace PSXR::VR
