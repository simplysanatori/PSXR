// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: one HTTPS GET, as Azahar VR's custom_tex GetStep (download.cpp) and its
// Cheats::Online::HttpsGetRaw: no redirects followed (the caller checks each Location against its
// allowed hosts), the certificate always verified, a Range to resume, a cap on what is kept, and a
// flag that stops it at once. Azahar's runs on cpp-httplib with OpenSSL; PSXR's on libcurl
// (desktop) or java.net.HttpsURLConnection through JNI (Android: the NDK build's curl has no TLS).

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace PSXR::VR::Mods::Http {

struct Request {
    std::string url;          ///< https only
    std::string file;         ///< "" keeps the body in Reply::body; else appended to this file
    uint64_t resume = 0;      ///< with `file`: bytes already there (a Range request)
    uint64_t max_bytes = 0;   ///< 0: no cap; past it the request fails ("Reply too large")
    const std::atomic_bool* cancel = nullptr;
    /// Bytes so far (with `resume`), and the whole size when the host says it (else 0).
    std::function<void(uint64_t done, uint64_t total)> progress;
    std::string accept;       ///< an Accept header ("" none)
};

struct Reply {
    int status = 0;            ///< 0: no reply
    std::string location;      ///< a redirect's Location
    std::string content_type;
    std::string retry_after;
    std::optional<uint64_t> total; ///< the whole file's size, when known (Content-Range, Content-Length)
    std::string body;          ///< without `file`; with it, an HTML page the host sent instead
    bool is_file = false;      ///< a 200/206 that went into `file`
    bool cancelled = false;
    std::string error;         ///< why there is no reply ("Cancelled", a TLS error...)
};

/// Blocking; call it off the XR and core threads.
Reply Get(const Request& request);

/// Android: the JavaVM (android_main.cpp's), before the first Get.
void SetJavaVm(void* vm);

/// The User-Agent every request sends (no user or device details).
constexpr const char* kUserAgent = "PSXR";

} // namespace PSXR::VR::Mods::Http
