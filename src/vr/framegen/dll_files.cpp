// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/framegen/dll_files.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>

#include "vr/framegen/lsfg/lsfg.h"
#include "vr/log.h"

namespace PSXR::VR::FrameGen {
namespace {

struct State {
    std::mutex mutex;
    std::string user_folder;
    std::thread probe;
    bool probed = false;  ///< a probe answered (under mutex)
    uint64_t gen = 0;     ///< a probe's answer counts only if nothing changed since it started
    bool found = false;
    std::thread import;
    std::atomic<bool> import_done{false};
    std::atomic<uint8_t> import_result{static_cast<uint8_t>(LosslessImport::NotRead)};
};

State& S() {
    static State* s = new State; // never destroyed: its threads may outlive main's statics
    return *s;
}

std::string Home() {
    const char* home = std::getenv("HOME");
    return home ? home : "";
}

bool Exists(const std::string& path) {
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec);
}

bool Probe() {
    for (const std::string& path : CandidatePaths()) {
        if (Exists(path) && lsfg_dll_validate(path.c_str()) == LSFG_OK) {
            VR_LOG_INFO("lsfg: Lossless.dll found at %s", ShownPath(path).c_str());
            return true;
        }
    }
    VR_LOG_INFO("lsfg: no Lossless.dll found");
    return false;
}

} // namespace

void SetUserFolder(const std::string& folder) {
    {
        State& s = S();
        std::scoped_lock lock{s.mutex};
        s.user_folder = folder;
        s.probed = false;
        s.gen++;
    }
    LosslessDllFound(); // the probe starts now, so the menu's first look has its answer
}

std::string UserFolder() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    return s.user_folder;
}

std::vector<std::string> CandidatePaths() {
    const char* env = std::getenv("PSXR_LSFG_DLL");
#if defined(__ANDROID__)
    constexpr bool kAndroid = true;
#else
    constexpr bool kAndroid = false;
#endif
    return CandidateLosslessDllPaths(UserFolder(), Home(), env ? env : "", kAndroid);
}

bool LosslessDllFound() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    if (!s.probed && !s.probe.joinable()) {
        s.probe = std::thread([&s, gen = s.gen]() mutable {
            while (true) {
                const bool found = Probe();
                std::scoped_lock l{s.mutex};
                if (gen == s.gen) {
                    s.found = found;
                    s.probed = true;
                    s.probe.detach();
                    return;
                }
                gen = s.gen; // the folder changed meanwhile: look again
            }
        });
    }
    return s.probed && s.found;
}

void WaitDllProbe() {
    for (int i = 0; i < 500; i++) {
        {
            State& s = S();
            std::scoped_lock lock{s.mutex};
            if (s.probed) {
                return;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

std::vector<std::string> ImportChoices() {
    std::vector<std::string> out;
    const std::string own = ImportedLosslessDllPath(UserFolder());
    std::vector<std::string> places = CandidatePaths();
    const std::string home = Home();
    if (!home.empty()) {
        places.push_back(home + "/Downloads/Lossless.dll");
        places.push_back(home + "/Desktop/Lossless.dll");
    }
    for (const std::string& p : places) {
        if (p != own && Exists(p) && std::find(out.begin(), out.end(), p) == out.end()) {
            out.push_back(p);
        }
    }
    return out;
}

std::string ShownPath(const std::string& path) {
    const std::string home = Home();
    if (!home.empty() && path.rfind(home, 0) == 0) {
        return "~" + path.substr(home.size());
    }
    return path;
}

void ImportLosslessDllAsync(const std::string& from) {
    State& s = S();
    std::thread before;
    std::string user;
    {
        std::scoped_lock lock{s.mutex};
        before = std::move(s.import);
        user = s.user_folder;
    }
    if (before.joinable()) {
        before.join(); // one at a time
    }
    std::scoped_lock lock{s.mutex};
    s.import_done = false;
    s.import = std::thread([&s, from, user] {
        const LosslessImport r = ImportLosslessDll(from, user);
        s.import_result = static_cast<uint8_t>(r);
        if (r == LosslessImport::Imported) { // the copy is checked: found, no new look
            std::scoped_lock l{s.mutex};
            s.found = true;
            s.probed = true;
            s.gen++;
        }
        s.import_done = true;
        VR_LOG_INFO("lsfg: import: %s", LosslessImportToast(r));
    });
}

LosslessImport LastImport(bool* done) {
    State& s = S();
    if (done) {
        *done = s.import_done.load();
    }
    return static_cast<LosslessImport>(s.import_result.load());
}

} // namespace PSXR::VR::FrameGen
