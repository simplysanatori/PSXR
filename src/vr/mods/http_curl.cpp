// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: Http::Get on libcurl (desktop). The system's CA store; peer and host verified.

#include "vr/mods/http.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <curl/curl.h>

namespace PSXR::VR::Mods::Http {

namespace {

struct Ctx {
    const Request* req = nullptr;
    Reply* reply = nullptr;
    std::FILE* out = nullptr;
    bool to_file = false; ///< decided at the first body byte: a 200/206 that is not a web page
    bool decided = false;
    uint64_t got = 0;
    uint64_t content_length = 0;
    bool too_large = false;
    bool write_failed = false;
    std::string range_total;
    std::optional<uint64_t> range_start; ///< a 206's first byte
    bool wrong_range = false;
    bool stopped = false; ///< keep_going said no
};

std::string Lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

size_t OnHeader(char* data, size_t size, size_t n, void* user) {
    auto* ctx = static_cast<Ctx*>(user);
    const std::string line(data, size * n);
    const auto colon = line.find(':');
    if (line.rfind("HTTP/", 0) == 0) {
        // A new response (after a 100 Continue): forget the last one's headers
        ctx->reply->location.clear();
        ctx->reply->content_type.clear();
        ctx->content_length = 0;
        ctx->range_total.clear();
        ctx->range_start.reset();
        return size * n;
    }
    if (colon == std::string::npos) {
        return size * n;
    }
    const std::string key = Lower(line.substr(0, colon));
    std::string value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
        value.erase(value.begin());
    }
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ')) {
        value.pop_back();
    }
    if (key == "location") {
        ctx->reply->location = value;
    } else if (key == "content-type") {
        ctx->reply->content_type = value;
    } else if (key == "retry-after") {
        ctx->reply->retry_after = value;
    } else if (key == "content-length") {
        ctx->content_length = std::strtoull(value.c_str(), nullptr, 10);
    } else if (key == "content-range") {
        if (const auto digit = value.find_first_of("0123456789"); digit != std::string::npos && value[digit ? digit - 1 : 0] == ' ') {
            ctx->range_start = std::strtoull(value.c_str() + digit, nullptr, 10);
        }
        const auto slash = value.find('/');
        if (slash != std::string::npos) {
            ctx->range_total = value.substr(slash + 1);
        }
    }
    return size * n;
}

size_t OnBody(char* data, size_t size, size_t n, void* user) {
    auto* ctx = static_cast<Ctx*>(user);
    const size_t len = size * n;
    if (!ctx->decided) {
        ctx->decided = true;
        const int s = ctx->reply->status;
        const bool html = Lower(ctx->reply->content_type).find("text/html") != std::string::npos;
        ctx->to_file = !ctx->req->file.empty() && (s == 200 || s == 206) && !html;
        // Another part than the one asked for would be put in the wrong place.
        if (ctx->to_file && s == 206 && ctx->range_start.value_or(ctx->req->resume) != ctx->req->resume) {
            ctx->wrong_range = true;
            return 0;
        }
        if (ctx->to_file) {
            ctx->out = std::fopen(ctx->req->file.c_str(), s == 206 ? "ab" : "wb");
            if (!ctx->out) {
                ctx->write_failed = true;
                return 0;
            }
        }
    }
    ctx->got += len;
    const uint64_t base = ctx->to_file && ctx->reply->status == 206 ? ctx->req->resume : 0;
    if (ctx->req->max_bytes > 0 && base + ctx->got > ctx->req->max_bytes) {
        ctx->too_large = true;
        return 0;
    }
    if (ctx->to_file) {
        if (std::fwrite(data, 1, len, ctx->out) != len) {
            ctx->write_failed = true;
            return 0;
        }
    } else if (ctx->reply->body.size() < (4u << 20) || ctx->req->file.empty()) {
        ctx->reply->body.append(data, len);
    }
    return len;
}

int OnProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<Ctx*>(user);
    if (ctx->req->cancel && ctx->req->cancel->load()) {
        return 1;
    }
    if ((ctx->req->progress && ctx->to_file) || ctx->req->keep_going) {
        const uint64_t base = ctx->to_file && ctx->reply->status == 206 ? ctx->req->resume : 0;
        uint64_t total = 0;
        if (!ctx->range_total.empty() && ctx->range_total != "*") {
            total = std::strtoull(ctx->range_total.c_str(), nullptr, 10);
        } else if (ctx->content_length > 0) {
            total = base + ctx->content_length;
        }
        if (ctx->req->progress && ctx->to_file) {
            ctx->req->progress(base + ctx->got, total);
        }
        if (ctx->req->keep_going && !ctx->req->keep_going(base + ctx->got, total)) {
            ctx->stopped = true;
            return 1;
        }
    }
    return 0;
}

// The status line arrives before the body: kept from the header callback's view of it.
size_t OnHeaderStatus(char* data, size_t size, size_t n, void* user) {
    auto* ctx = static_cast<Ctx*>(user);
    const std::string line(data, size * n);
    if (line.rfind("HTTP/", 0) == 0) {
        const auto sp = line.find(' ');
        if (sp != std::string::npos) {
            ctx->reply->status = std::atoi(line.c_str() + sp + 1);
        }
    }
    return OnHeader(data, size, n, user);
}

} // namespace

void SetJavaVm(void*) {}

Reply Get(const Request& req) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    Reply reply;
    const bool plain = req.plain_http && req.url.rfind("http://", 0) == 0;
    if (!plain && req.url.rfind("https://", 0) != 0) {
        reply.error = "Not an https address";
        return reply;
    }
    // Tests (PSXR_MODS_LOCAL_HTTP=<port>): https://127.0.0.1/<path> goes to a plain HTTP server on
    // this machine's loopback at that port. Nothing else changes: every other address is https.
    std::string url = req.url;
    bool local = false;
    static const char* local_port = std::getenv("PSXR_MODS_LOCAL_HTTP");
    if (local_port && *local_port && url.rfind("https://127.0.0.1/", 0) == 0) {
        url = "http://127.0.0.1:" + std::string(local_port) + url.substr(std::strlen("https://127.0.0.1"));
        local = true;
    }
    if (req.loopback_port > 0) { // tests: the host's place is taken by a server on this machine
        const std::size_t path = url.find('/', url.find("://") + 3);
        url = "http://127.0.0.1:" + std::to_string(req.loopback_port) +
              (path == std::string::npos ? std::string("/") : url.substr(path));
        local = true;
    }
    if (req.cancel && req.cancel->load()) {
        reply.cancelled = true;
        reply.error = "Cancelled";
        return reply;
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        reply.error = "No connection";
        return reply;
    }
    Ctx ctx;
    ctx.req = &req;
    ctx.reply = &reply;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, local || plain ? "http" : "https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    if (const char* ca = std::getenv("PSXR_CA_BUNDLE")) { // the PC packages' start script, where the system's
        curl_easy_setopt(curl, CURLOPT_CAINFO, ca);       // certificates aren't in Debian's place
    }
    curl_easy_setopt(curl, CURLOPT_USERAGENT, req.user_agent.empty() ? kUserAgent : req.user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, req.connect_timeout_s);
    if (req.timeout_s > 0) {
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, req.timeout_s);
    }
    if (!req.proxy.empty()) {
        curl_easy_setopt(curl, CURLOPT_PROXY, req.proxy.c_str());
    }
    // A stall: under 1 byte/s for 30 s (Azahar's kStallTimeoutS)
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, OnHeaderStatus);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, OnBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, OnProgress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
    curl_slist* headers = nullptr;
    if (!req.accept.empty()) {
        headers = curl_slist_append(headers, ("Accept: " + req.accept).c_str());
    }
    for (const auto& [name, value] : req.headers) {
        headers = curl_slist_append(headers, (name + ": " + value).c_str());
    }
    if (req.post) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req.post_body.size()));
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.post_body.c_str());
    }
    if (!req.file.empty() && req.resume > 0) {
        const std::string range = std::to_string(req.resume) + "-";
        curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    }
    if (headers) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    if (code > 0) {
        reply.status = static_cast<int>(code);
    }
    // A full disk can show only here, with the last of it.
    if (ctx.out && std::fclose(ctx.out) != 0) {
        ctx.write_failed = true;
    }
    if (headers) {
        curl_slist_free_all(headers);
    }
    curl_easy_cleanup(curl);
    reply.is_file = ctx.to_file;
    if (!ctx.range_total.empty() && ctx.range_total != "*") {
        reply.total = std::strtoull(ctx.range_total.c_str(), nullptr, 10);
    } else if (ctx.content_length > 0 && (reply.status == 200 || reply.status == 206)) {
        reply.total = (reply.status == 206 ? req.resume : 0) + ctx.content_length;
    }
    reply.too_large = ctx.too_large;
    reply.disk_error = ctx.write_failed;
    if (ctx.stopped || (req.cancel && req.cancel->load())) {
        reply.cancelled = true;
        reply.error = "Cancelled";
    } else if (ctx.wrong_range) {
        reply.error = "The site sent another part of the file";
        reply.status = 0;
    } else if (ctx.too_large) {
        reply.error = "Reply too large";
    } else if (ctx.write_failed) {
        reply.error = "Not enough free space";
    } else if (rc != CURLE_OK) {
        reply.error = curl_easy_strerror(rc);
        if (rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CACERT_BADFILE) {
            reply.error = "The site's certificate could not be checked";
        }
        if (!reply.is_file) {
            reply.status = 0;
        }
    }
    return reply;
}

} // namespace PSXR::VR::Mods::Http
