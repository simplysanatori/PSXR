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
#include <utility>
#include <vector>

namespace PSXR::VR::Mods::Http {

struct Request {
    std::string url;          ///< https only, unless plain_http
    std::string file;         ///< "" keeps the body in Reply::body; else appended to this file
    uint64_t resume = 0;      ///< with `file`: bytes already there (a Range request)
    uint64_t max_bytes = 0;   ///< 0: no cap; past it the request fails ("Reply too large")
    const std::atomic_bool* cancel = nullptr;
    /// Bytes so far (with `resume`), and the whole size when the host says it (else 0).
    std::function<void(uint64_t done, uint64_t total)> progress;
    std::string accept;       ///< an Accept header ("" none)
    // PSXR online: RomM and SteamGridDB (src/vr/online/online_http.cpp)
    bool post = false;        ///< a POST of `post_body` in place of the GET
    std::string post_body;
    /// More headers. They can carry a key: never logged.
    std::vector<std::pair<std::string, std::string>> headers;
    /// Asked all through the request, for a body kept in memory too (bytes so far, the whole or 0):
    /// false stops it, as `cancel` does. On Android also from another thread.
    std::function<bool(uint64_t done, uint64_t total)> keep_going;
    std::string user_agent;   ///< PSXR achievements: in place of kUserAgent ("" that)
    std::string proxy;        ///< curl's proxy URL ("" none; not on Android)
    long connect_timeout_s = 10;
    long timeout_s = 0;       ///< the whole request's (0: only a stall ends it)
    bool plain_http = false;  ///< http:// too: only for the player's own RomM server
    int loopback_port = 0;    ///< tests: plain http to this port of 127.0.0.1 in place of the host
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
    bool too_large = false;    ///< past max_bytes
    bool disk_error = false;   ///< `file` could not be written
    std::string error;         ///< why there is no reply ("Cancelled", a TLS error...)
};

/// Blocking; call it off the XR and core threads.
Reply Get(const Request& request);

/// Android: the JavaVM (android_main.cpp's), before the first Get.
void SetJavaVm(void* vm);

/// The User-Agent of a request that names none (no user or device details).
constexpr const char* kUserAgent = "PSXR";

} // namespace PSXR::VR::Mods::Http
