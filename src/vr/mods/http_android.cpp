// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: Http::Get on Android, through java.net.HttpsURLConnection called over JNI (no Java
// file of PSXR's own). The platform's TLS and trust store; nothing is turned off. Cancel: a
// watcher thread calls disconnect(), which ends a blocked connect or read at once.

#include "vr/mods/http.h"

#include <jni.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace PSXR::VR::Mods::Http {

namespace {

JavaVM* g_vm = nullptr;

struct Env {
    JNIEnv* env = nullptr;
    bool attached = false;
    Env() {
        if (!g_vm) {
            return;
        }
        if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
            if (g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                attached = true;
            } else {
                env = nullptr;
            }
        }
    }
    ~Env() {
        if (attached) {
            g_vm->DetachCurrentThread();
        }
    }
};

/// The pending exception's message ("" none), cleared.
std::string TakeException(JNIEnv* env) {
    if (!env->ExceptionCheck()) {
        return {};
    }
    jthrowable t = env->ExceptionOccurred();
    env->ExceptionClear();
    std::string out = "No connection";
    jclass cls = env->GetObjectClass(t);
    jmethodID to_string = env->GetMethodID(cls, "toString", "()Ljava/lang/String;");
    if (to_string) {
        auto s = static_cast<jstring>(env->CallObjectMethod(t, to_string));
        if (!env->ExceptionCheck() && s) {
            const char* c = env->GetStringUTFChars(s, nullptr);
            out = c ? c : out;
            env->ReleaseStringUTFChars(s, c);
            env->DeleteLocalRef(s);
        }
        env->ExceptionClear();
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(t);
    if (out.find("SSL") != std::string::npos || out.find("Certificate") != std::string::npos) {
        return "The site's certificate could not be checked";
    }
    if (out.find("UnknownHost") != std::string::npos) {
        return "No connection";
    }
    if (out.find("SocketTimeout") != std::string::npos) {
        return "The download stalled";
    }
    return out;
}

std::string Str(JNIEnv* env, jstring s) {
    if (!s) {
        return {};
    }
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    env->ReleaseStringUTFChars(s, c);
    return out;
}

} // namespace

void SetJavaVm(void* vm) {
    g_vm = static_cast<JavaVM*>(vm);
}

Reply Get(const Request& req) {
    Reply reply;
    if (req.url.rfind("https://", 0) != 0) {
        reply.error = "Not an https address";
        return reply;
    }
    if (req.cancel && req.cancel->load()) {
        reply.cancelled = true;
        reply.error = "Cancelled";
        return reply;
    }
    Env e;
    JNIEnv* env = e.env;
    if (!env) {
        reply.error = "No connection";
        return reply;
    }
    env->PushLocalFrame(64);
    jclass url_cls = env->FindClass("java/net/URL");
    jmethodID url_ctor = env->GetMethodID(url_cls, "<init>", "(Ljava/lang/String;)V");
    jmethodID open = env->GetMethodID(url_cls, "openConnection", "()Ljava/net/URLConnection;");
    jclass https_cls = env->FindClass("javax/net/ssl/HttpsURLConnection");
    jclass http_cls = env->FindClass("java/net/HttpURLConnection");
    jobject url = env->NewObject(url_cls, url_ctor, env->NewStringUTF(req.url.c_str()));
    jobject conn = url ? env->CallObjectMethod(url, open) : nullptr;
    if (std::string ex = TakeException(env); !ex.empty() || !conn ||
                                             !env->IsInstanceOf(conn, https_cls)) {
        reply.error = ex.empty() ? "Not an https address" : ex;
        env->PopLocalFrame(nullptr);
        return reply;
    }
    const auto call_void = [&](const char* name, const char* sig, auto... args) {
        jmethodID m = env->GetMethodID(http_cls, name, sig);
        env->CallVoidMethod(conn, m, args...);
    };
    const auto set_header = [&](const char* k, const std::string& v) {
        call_void("setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V",
                  env->NewStringUTF(k), env->NewStringUTF(v.c_str()));
    };
    call_void("setInstanceFollowRedirects", "(Z)V", JNI_FALSE);
    call_void("setConnectTimeout", "(I)V", jint{10000});
    call_void("setReadTimeout", "(I)V", jint{30000});
    call_void("setUseCaches", "(Z)V", JNI_FALSE);
    set_header("User-Agent", kUserAgent);
    set_header("Accept-Encoding", "identity");
    if (!req.accept.empty()) {
        set_header("Accept", req.accept);
    }
    if (!req.file.empty() && req.resume > 0) {
        set_header("Range", "bytes=" + std::to_string(req.resume) + "-");
    }

    // Cancel: disconnect() from a watcher, which ends what blocks now.
    jobject conn_g = env->NewGlobalRef(conn);
    std::mutex wm;
    std::condition_variable wcv;
    bool done = false;
    std::thread watcher;
    if (req.cancel) {
        watcher = std::thread([&] {
            std::unique_lock lock(wm);
            while (!done) {
                wcv.wait_for(lock, std::chrono::milliseconds(100));
                if (!done && req.cancel->load()) {
                    Env we;
                    if (we.env) {
                        jclass c = we.env->FindClass("java/net/HttpURLConnection");
                        we.env->CallVoidMethod(conn_g, we.env->GetMethodID(c, "disconnect", "()V"));
                        we.env->ExceptionClear();
                        we.env->DeleteLocalRef(c);
                    }
                    break;
                }
            }
        });
    }

    jmethodID get_code = env->GetMethodID(http_cls, "getResponseCode", "()I");
    jmethodID header = env->GetMethodID(http_cls, "getHeaderField",
                                        "(Ljava/lang/String;)Ljava/lang/String;");
    const auto header_of = [&](const char* name) {
        return Str(env, static_cast<jstring>(
                            env->CallObjectMethod(conn, header, env->NewStringUTF(name))));
    };
    const jint code = env->CallIntMethod(conn, get_code);
    std::string ex = TakeException(env);
    std::FILE* out = nullptr;
    if (ex.empty()) {
        reply.status = code;
        reply.location = header_of("Location");
        reply.content_type = header_of("Content-Type");
        reply.retry_after = header_of("Retry-After");
        const std::string range = header_of("Content-Range");
        const std::string length = header_of("Content-Length");
        if (const auto slash = range.find('/'); slash != std::string::npos && range.back() != '*') {
            reply.total = std::strtoull(range.c_str() + slash + 1, nullptr, 10);
        } else if (!length.empty() && (code == 200 || code == 206)) {
            reply.total = (code == 206 ? req.resume : 0) + std::strtoull(length.c_str(), nullptr, 10);
        }
        const bool html = reply.content_type.find("text/html") != std::string::npos;
        reply.is_file = !req.file.empty() && (code == 200 || code == 206) && !html;
        jmethodID get_stream = env->GetMethodID(
            http_cls, code < 400 ? "getInputStream" : "getErrorStream", "()Ljava/io/InputStream;");
        jobject stream = env->CallObjectMethod(conn, get_stream);
        ex = TakeException(env);
        if (stream && ex.empty()) {
            if (reply.is_file) {
                out = std::fopen(req.file.c_str(), code == 206 ? "ab" : "wb");
                if (!out) {
                    ex = "Not enough free space";
                }
            }
            jclass is_cls = env->FindClass("java/io/InputStream");
            jmethodID read = env->GetMethodID(is_cls, "read", "([B)I");
            jbyteArray buf = env->NewByteArray(64 * 1024);
            std::vector<char> chunk(64 * 1024);
            const uint64_t base = code == 206 ? req.resume : 0;
            uint64_t got = 0;
            while (ex.empty()) {
                if (req.cancel && req.cancel->load()) {
                    break;
                }
                const jint n = env->CallIntMethod(stream, read, buf);
                if (std::string rex = TakeException(env); !rex.empty()) {
                    ex = rex;
                    break;
                }
                if (n < 0) {
                    break;
                }
                env->GetByteArrayRegion(buf, 0, n, reinterpret_cast<jbyte*>(chunk.data()));
                got += static_cast<uint64_t>(n);
                if (req.max_bytes > 0 && base + got > req.max_bytes) {
                    ex = "Reply too large";
                    break;
                }
                if (out) {
                    if (std::fwrite(chunk.data(), 1, static_cast<size_t>(n), out) !=
                        static_cast<size_t>(n)) {
                        ex = "Not enough free space";
                        break;
                    }
                    if (req.progress) {
                        req.progress(base + got, reply.total.value_or(0));
                    }
                } else if (reply.body.size() < (4u << 20) || req.file.empty()) {
                    reply.body.append(chunk.data(), static_cast<size_t>(n));
                }
            }
            jmethodID close = env->GetMethodID(is_cls, "close", "()V");
            env->CallVoidMethod(stream, close);
            env->ExceptionClear();
        }
    }
    if (out) {
        std::fclose(out);
    }
    {
        std::lock_guard lock(wm);
        done = true;
    }
    wcv.notify_all();
    if (watcher.joinable()) {
        watcher.join();
    }
    call_void("disconnect", "()V");
    env->ExceptionClear();
    env->DeleteGlobalRef(conn_g);
    env->PopLocalFrame(nullptr);
    if (req.cancel && req.cancel->load()) {
        reply.cancelled = true;
        reply.error = "Cancelled";
    } else if (!ex.empty()) {
        reply.error = ex;
        if (!reply.is_file) {
            reply.status = 0;
        }
    }
    return reply;
}

} // namespace PSXR::VR::Mods::Http
