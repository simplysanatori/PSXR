// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>

namespace PSXR::VR::Log {

namespace {

void StderrSink(Level level, const char* line) {
    static const auto start = std::chrono::steady_clock::now();
    static const char* const names[] = {"debug", "info", "warn", "error"};
    const double t =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr, "[%9.3f vr:%s] %s\n", t, names[static_cast<int>(level)], line);
}

std::atomic<Sink> g_sink{StderrSink};

} // namespace

void SetSink(Sink sink) {
    g_sink.store(sink ? sink : StderrSink);
}

void WriteV(Level level, const char* format, std::va_list args) {
    char line[2048];
    std::vsnprintf(line, sizeof(line), format, args);
    g_sink.load()(level, line);
}

void Write(Level level, const char* format, ...) {
    std::va_list args;
    va_start(args, format);
    WriteV(level, format, args);
    va_end(args);
}

} // namespace PSXR::VR::Log
