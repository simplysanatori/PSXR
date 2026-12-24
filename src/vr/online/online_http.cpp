// SPDX-FileCopyrightText: 2026 Boto VR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Boto VR's UICommon/OnlineHttp.cpp (50091d1b88) on PSXR's requests: the same times and proxy rule.

#include "vr/online/online_http.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>

#include "vr/log.h"
#include "vr/mods/http.h"

namespace PSXR::VR::Online {

namespace {

namespace Http = Mods::Http;

constexpr long kConnectTimeout = 5;
constexpr long kFileConnectTimeout = 30; ///< a server may pack a game first
constexpr long kTransferTimeout = 30;    ///< of an answer kept in memory
// Tailscale's own example for its proxy without a network device (--socks5-server).
constexpr const char* kTailnetProxy = "socks5h://127.0.0.1:1055";
[[maybe_unused]] constexpr std::chrono::seconds kProxyAskAgain{30};

std::mutex g_proxy_mutex;
std::string g_proxy = kTailnetProxy;
bool g_proxy_works = false;
std::optional<std::chrono::steady_clock::time_point> g_proxy_asked;

std::mutex g_test_mutex;
std::map<std::string, int> g_test_hosts;

std::string HostOf(std::string_view address) {
    if (const auto scheme = address.find("://"); scheme != std::string_view::npos) {
        address.remove_prefix(scheme + 3);
    }
    address = address.substr(0, address.find_first_of("/?#"));
    if (const auto user = address.rfind('@'); user != std::string_view::npos) {
        address.remove_prefix(user + 1);
    }
    if (address.starts_with('[')) {
        address = address.substr(0, address.find(']') + 1);
    } else {
        address = address.substr(0, address.find(':'));
    }
    std::string host(address);
    for (char& c : host) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return host;
}


#ifndef __ANDROID__ // Tailscale has a network device there
/// The proxy when the server answers through it: asked once, and again later after a no.
std::string TailnetProxy(const std::string& url) {
    std::scoped_lock lock{g_proxy_mutex};
    const auto now = std::chrono::steady_clock::now();
    if (!g_proxy_works && g_proxy_asked && now - *g_proxy_asked < kProxyAskAgain) {
        return {};
    }
    if (!g_proxy_works) {
        Http::Request probe;
        probe.url = url.substr(0, url.find('/', url.find("://") + 3)) + '/';
        probe.max_bytes = 4u << 20;
        probe.plain_http = true;
        probe.proxy = g_proxy;
        // A tailnet path that has not been used for a while takes a few seconds to come up.
        probe.connect_timeout_s = kConnectTimeout;
        probe.timeout_s = kConnectTimeout;
        const int port = TestPort(url);
        probe.loopback_port = port > 0 ? port : 0;
        const Http::Reply reply = Http::Get(probe);
        g_proxy_works = port >= 0 && reply.status > 0;
        g_proxy_asked = now;
        // (No address: the server may be the player's own.)
        if (g_proxy_works) {
            VR_LOG_INFO("online: a Tailscale server is reached through Tailscale's proxy on this machine");
        }
    }
    return g_proxy_works ? g_proxy : std::string{};
}
#endif

} // namespace

int TestPort(std::string_view url) {
    std::scoped_lock lock{g_test_mutex};
    if (g_test_hosts.empty()) {
        return 0;
    }
    const auto it = g_test_hosts.find(HostOf(url));
    return it != g_test_hosts.end() ? it->second : -1;
}

void SetTestHosts(const std::string& hosts) {
    std::scoped_lock lock{g_test_mutex};
    g_test_hosts.clear();
    for (std::size_t at = 0; at < hosts.size();) {
        const std::size_t end = std::min(hosts.find(',', at), hosts.size());
        const std::string one = hosts.substr(at, end - at);
        at = end + 1;
        if (const auto eq = one.find('='); eq != std::string::npos) {
            g_test_hosts[one.substr(0, eq)] = std::atoi(one.c_str() + eq + 1);
        }
    }
}

void SetTestProxy(const std::string& proxy) {
    std::scoped_lock lock{g_proxy_mutex};
    g_proxy = proxy.empty() ? std::string(kTailnetProxy) : proxy;
    g_proxy_works = false;
    g_proxy_asked.reset();
}

bool IsTailnetAddress(std::string_view address) {
    const std::string host = HostOf(address);
    if (host.ends_with(".ts.net")) {
        return true;
    }
    // 100.64.0.0/10
    unsigned a = 0, b = 0, c = 0, d = 0;
    char end = 0;
    return std::sscanf(host.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &end) == 4 && a == 100 &&
           b >= 64 && b <= 127 && c <= 255 && d <= 255;
}

bool IsHomeAddress(std::string_view address) {
    const std::string host = HostOf(address);
    if (host.empty() || host.starts_with('[')) {
        return false;
    }
    if (host.find('.') == std::string::npos || host.ends_with(".local")) {
        return true;
    }
    unsigned a = 0, b = 0, c = 0, d = 0;
    char end = 0;
    if (std::sscanf(host.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &end) != 4 || b > 255 || c > 255 || d > 255) {
        return false;
    }
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
           (a == 100 && b >= 64 && b <= 127);
}

OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request) {
    using OnlineLibrary::TransportFailure;
    OnlineLibrary::HttpResponse answer;
    const bool to_file = !request.output_path.empty();
    Http::Request http;
    http.url = request.url;
    http.file = request.output_path;
    http.resume = to_file ? request.resume_from : 0;
    http.max_bytes = request.max_bytes;
    http.plain_http = true; // the library asks for it only where the player's own server is http
    http.post = request.method == OnlineLibrary::Method::Post;
    http.post_body = request.body;
    http.keep_going = request.progress;
    http.connect_timeout_s = to_file ? kFileConnectTimeout : kConnectTimeout;
    // A game takes as long as it takes; a transfer that stands still ends.
    http.timeout_s = to_file ? 0 : kTransferTimeout;
    for (const auto& header : request.headers) {
        http.headers.emplace_back(header.name, header.value);
    }
    if (const int port = TestPort(request.url); port != 0) {
        if (port < 0) {
            answer.failure = TransportFailure::NoConnection;
            return answer;
        }
        http.loopback_port = port;
    }
#ifndef __ANDROID__
    if (IsTailnetAddress(request.url)) {
        http.proxy = TailnetProxy(request.url);
    }
#endif

    const Http::Reply reply = Http::Get(http);
    if (to_file) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(request.output_path, ec);
        answer.file_bytes = ec ? 0 : size;
        if (!ec && size == 0) {
            std::filesystem::remove(request.output_path, ec);
        }
    }
    if (reply.cancelled) {
        answer.failure = TransportFailure::Cancelled;
    } else if (reply.too_large) {
        answer.failure = TransportFailure::TooLarge;
    } else if (reply.disk_error) {
        answer.failure = TransportFailure::DiskError;
    } else if (!reply.error.empty() || reply.status == 0) {
        answer.failure = TransportFailure::NoConnection;
    } else if (to_file && !reply.is_file && reply.status == 200 && !reply.body.empty()) {
        answer.file_bytes = 0; // a web page in place of the file: none of it came (BadResponse, not "no answer")
    }
    if (answer.failure != TransportFailure::None) {
        return answer;
    }
    answer.status = reply.status;
    if (!to_file) {
        answer.body = reply.body;
    }
    if (!reply.location.empty()) {
        answer.headers.push_back({"Location", reply.location});
    }
    if (!reply.content_type.empty()) {
        answer.headers.push_back({"Content-Type", reply.content_type});
    }
    if (!reply.retry_after.empty()) {
        answer.headers.push_back({"Retry-After", reply.retry_after});
    }
    return answer;
}

} // namespace PSXR::VR::Online
