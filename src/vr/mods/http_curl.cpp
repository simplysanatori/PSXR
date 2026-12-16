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
    if (ctx->req->progress && ctx->to_file) {
        const uint64_t base = ctx->reply->status == 206 ? ctx->req->resume : 0;
        uint64_t total = 0;
        if (!ctx->range_total.empty() && ctx->range_total != "*") {
            total = std::strtoull(ctx->range_total.c_str(), nullptr, 10);
        } else if (ctx->content_length > 0) {
            total = base + ctx->content_length;
        }
        ctx->req->progress(base + ctx->got, total);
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
    if (req.url.rfind("https://", 0) != 0) {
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
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, local ? "http" : "https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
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
    if (ctx.out) {
        std::fclose(ctx.out);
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
    if (req.cancel && req.cancel->load()) {
        reply.cancelled = true;
        reply.error = "Cancelled";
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
