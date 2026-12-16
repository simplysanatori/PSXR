// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PSXR android: the APK's native side (libpsxr.so). PsxrActivity (src/vr/android/java) calls
// nativeRun on a thread of its own; this sends stdout and stderr to logcat, lists the three cores
// (dlopen + retro_get_system_info, before anything of OpenXR), then runs psxr-vrhost's main with
// the headset's command line: the Games tab with no game, the games in <data>/roms.

#ifdef __ANDROID__

#include <android/log.h>
#include <dlfcn.h>
#include <jni.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>

#include "libretro.h"
#include "vr/audio/audio_output.h"
#include "vr/mods/http.h"

int PsxrVrHostMain(int argc, char* argv[]);
bool PsxrVrHostSessionStopped();

namespace {

constexpr const char* kTag = "PSXR";

JavaVM* s_vm = nullptr;
jobject s_activity = nullptr;
std::atomic<bool> s_restarted{false}; // the one restart after a session stop is used (Boto VR's)

/// PsxrActivity.isInFront(): resumed, not paused or going.
bool InFront(JNIEnv* env) {
    jclass cls = env->FindClass("io/github/simplysanatori/psxr/PsxrActivity");
    if (!cls) {
        env->ExceptionClear();
        return false;
    }
    const jmethodID m = env->GetStaticMethodID(cls, "isInFront", "()Z");
    const bool front = m && env->CallStaticBooleanMethod(cls, m);
    env->ExceptionClear();
    env->DeleteLocalRef(cls);
    return front;
}

std::string FromJString(JNIEnv* env, jstring s) {
    if (!s) {
        return {};
    }
    const char* utf = env->GetStringUTFChars(s, nullptr);
    std::string out = utf ? utf : "";
    if (utf) {
        env->ReleaseStringUTFChars(s, utf);
    }
    return out;
}

/// stdout and stderr (the host's, the VR module's and the cores' logs) into logcat, line by line.
void LogcatPipe() {
    static bool started = false;
    if (started) {
        return;
    }
    int fds[2];
    if (pipe(fds) != 0) {
        return;
    }
    started = true;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    close(fds[1]);
    std::thread([fd = fds[0]] {
        std::string line;
        char buf[1024];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] == '\n') {
                    __android_log_write(ANDROID_LOG_INFO, kTag, line.c_str());
                    line.clear();
                } else {
                    line += buf[i];
                }
            }
        }
    }).detach();
}

struct Core {
    const char* console;
    const char* file; // in the APK's lib/arm64-v8a: Android extracts lib*.so only
};
constexpr Core kCores[] = {
    {"ps1", "libpsxr_ps1_libretro.so"},
    {"ps2", "libarmsx2_libretro.so"},
    {"psp", "libppsspp_libretro.so"},
};

/// DuckStation opens libshaderc_shared.so by name at run time (gpu_device.cpp): every function it
/// looks up is there, and one shader compiles to SPIR-V.
bool ProbeShaderc() {
    void* h = dlopen("libshaderc_shared.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "shaderc: dlopen: %s", dlerror());
        return false;
    }
    static constexpr const char* kNames[] = {
        "shaderc_compiler_initialize", "shaderc_compiler_release",
        "shaderc_compile_options_initialize", "shaderc_compile_options_release",
        "shaderc_compile_options_set_source_language",
        "shaderc_compile_options_set_generate_debug_info",
        "shaderc_compile_options_set_optimization_level", "shaderc_compile_options_set_target_env",
        "shaderc_compile_into_spv", "shaderc_result_release", "shaderc_result_get_length",
        "shaderc_result_get_num_warnings", "shaderc_result_get_bytes",
        "shaderc_result_get_compilation_status", "shaderc_result_get_error_message"};
    for (const char* name : kNames) {
        if (!dlsym(h, name)) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "shaderc: no %s", name);
            dlclose(h);
            return false;
        }
    }
    using InitFn = void* (*)();
    using CompileFn = void* (*)(void*, const char*, size_t, int, const char*, const char*, void*);
    using StatusFn = int (*)(void*);
    using LengthFn = size_t (*)(void*);
    using ReleaseFn = void (*)(void*);
    void* compiler = reinterpret_cast<InitFn>(dlsym(h, "shaderc_compiler_initialize"))();
    static constexpr char kShader[] = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n";
    void* result = compiler ? reinterpret_cast<CompileFn>(dlsym(h, "shaderc_compile_into_spv"))(
                                  compiler, kShader, sizeof(kShader) - 1, 0 /* vertex */, "probe",
                                  "main", nullptr)
                            : nullptr;
    const int status =
        result ? reinterpret_cast<StatusFn>(dlsym(h, "shaderc_result_get_compilation_status"))(result) : -1;
    const size_t length =
        result ? reinterpret_cast<LengthFn>(dlsym(h, "shaderc_result_get_length"))(result) : 0;
    if (result) {
        reinterpret_cast<ReleaseFn>(dlsym(h, "shaderc_result_release"))(result);
    }
    if (compiler) {
        reinterpret_cast<ReleaseFn>(dlsym(h, "shaderc_compiler_release"))(compiler);
    }
    dlclose(h);
    const bool ok = status == 0 && length > 0;
    __android_log_print(ok ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, kTag,
                        "shaderc: a vertex shader compiles to %zu bytes of SPIR-V (status %d)",
                        length, status);
    return ok;
}

/// The sound output (AAudio): two seconds of a tone pushed as a core would, 48 kHz in frames of
/// 800; how much the device took and the underruns after the start.
bool ProbeAudio() {
    std::string backend;
    auto out = PSXR::VR::Audio::Output::Open(&backend);
    if (!out) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "audio: no output");
        return false;
    }
    out->SetSourceRate(48000.0);
    std::vector<int16_t> frame(800 * 2);
    double phase = 0.0;
    const auto start = std::chrono::steady_clock::now();
    PSXR::VR::Audio::Stats started{};
    for (int f = 0; f < 120; f++) {
        for (size_t i = 0; i < 800; i++) {
            const auto v = static_cast<int16_t>(3000 * std::sin(phase));
            phase += 2 * 3.14159265358979 * 440.0 / 48000.0;
            frame[i * 2] = frame[i * 2 + 1] = v;
        }
        out->Push(frame.data(), 800);
        if (f == 30) {
            started = out->GetStats();
        }
        std::this_thread::sleep_until(start + std::chrono::microseconds(16667 * (f + 1)));
    }
    const PSXR::VR::Audio::Stats s = out->GetStats();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "audio: %s, in %llu, device took %.0f frames/s at %u Hz, underruns after the start %llu, "
                        "queued %.1f ms",
                        backend.c_str(), static_cast<unsigned long long>(s.frames_in), s.frames_out / wall,
                        s.device_rate, static_cast<unsigned long long>(s.underruns - started.underruns),
                        s.queued_ms);
    return s.frames_out > 0;
}

/// Each core opens and says what it is, then closes again: the host loads it fresh for each game.
int ProbeCores(const std::string& lib_dir) {
    int ok = 0;
    for (const Core& c : kCores) {
        const std::string path = lib_dir + "/" + c.file;
        void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "core %s: dlopen %s: %s", c.console,
                                path.c_str(), dlerror());
            continue;
        }
        using ApiFn = unsigned (*)();
        using InfoFn = void (*)(retro_system_info*);
        const auto api = reinterpret_cast<ApiFn>(dlsym(h, "retro_api_version"));
        const auto info_fn = reinterpret_cast<InfoFn>(dlsym(h, "retro_get_system_info"));
        if (!api || !info_fn) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "core %s: no retro_* entry points",
                                c.console);
            dlclose(h);
            continue;
        }
        retro_system_info info{};
        info_fn(&info);
        __android_log_print(ANDROID_LOG_INFO, kTag, "core %s: %s %s (api %u, extensions %s)",
                            c.console, info.library_name ? info.library_name : "?",
                            info.library_version ? info.library_version : "?", api(),
                            info.valid_extensions ? info.valid_extensions : "-");
        dlclose(h);
        ok++;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "cores: %d/%zu load", ok, std::size(kCores));
    return ok;
}

void MakeDir(const std::string& path) {
    mkdir(path.c_str(), 0775);
}

/// The BIOS files the player put in <data>/bios, copied where the cores look: the PS1 core in
/// the system folder itself, the PS2 core in system/pcsx2/bios. Copies, not links: shared storage
/// has none, and a core's folder scan may skip them. Only when the size or the time changed.
void CopyBios(const std::string& from, const std::string& system) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const fs::directory_entry& e : fs::directory_iterator(from, ec)) {
        if (!e.is_regular_file(ec)) {
            continue;
        }
        for (const fs::path dir : {fs::path(system), fs::path(system) / "pcsx2" / "bios"}) {
            fs::create_directories(dir, ec);
            const fs::path to = dir / e.path().filename();
            std::error_code ec2;
            if (fs::exists(to, ec2) && fs::file_size(to, ec2) == e.file_size(ec2) &&
                fs::last_write_time(to, ec2) >= e.last_write_time(ec2)) {
                continue;
            }
            fs::copy_file(e.path(), to, fs::copy_options::overwrite_existing, ec2);
            if (ec2) {
                __android_log_print(ANDROID_LOG_WARN, kTag, "BIOS %s: %s", to.c_str(),
                                    ec2.message().c_str());
            }
        }
    }
}

} // namespace

/// session.cpp's RuntimeOptions get the VM and the activity (host/main.cpp).
void PsxrAndroidContext(void** vm, void** activity) {
    *vm = s_vm;
    *activity = s_activity;
}

extern "C" JNIEXPORT jint JNICALL Java_io_github_simplysanatori_psxr_PsxrActivity_nativeRun(
    JNIEnv* env, jclass, jobject activity, jstring j_lib_dir, jstring j_files_dir,
    jstring j_data_dir, jboolean probe_only) {
    LogcatPipe();
    env->GetJavaVM(&s_vm);
    PSXR::VR::Mods::Http::SetJavaVm(s_vm); // PSXR mods and covers: HTTPS through the app's Java
    if (!s_activity) {
        s_activity = env->NewGlobalRef(activity);
    }
    const std::string lib_dir = FromJString(env, j_lib_dir);
    const std::string files_dir = FromJString(env, j_files_dir);
    const std::string data_dir = FromJString(env, j_data_dir);
    __android_log_print(ANDROID_LOG_INFO, kTag, "nativeRun: libs %s, files %s, data %s",
                        lib_dir.c_str(), files_dir.c_str(), data_dir.c_str());

    const int cores = ProbeCores(lib_dir);
    if (probe_only) {
        const bool shaderc = ProbeShaderc();
        const bool audio = ProbeAudio();
        return cores == static_cast<int>(std::size(kCores)) && shaderc && audio ? 0 : 1;
    }

    // /sdcard/PSXR (or the app's own external folder): roms, bios, saves. The cores' packs
    // (PPSSPP's assets, the PS1 and PS2 resources) and the shader set stay in the app's files,
    // out of the APK's assets (shared storage has no symlinks and is slow per file).
    for (const char* sub : {"", "/roms", "/bios", "/saves", "/config"}) {
        MakeDir(data_dir + sub);
    }
    const std::string system_dir = files_dir + "/system";
    MakeDir(system_dir);
    CopyBios(data_dir + "/bios", system_dir);
    setenv("PSXR_ANDROID_FILES", files_dir.c_str(), 1);
    setenv("HOME", files_dir.c_str(), 0);

    std::vector<std::string> args = {"psxr-vrhost", "--xr",
                                     "--config", data_dir + "/config/psxr.ini",
                                     "--sys", system_dir,
                                     "--save", data_dir + "/saves",
                                     "--games", data_dir + "/roms",
                                     "--idle", "1000000000"};
    for (const Core& c : kCores) {
        args.push_back("--core");
        args.push_back(std::string(c.console) + "=" + lib_dir + "/" + c.file);
    }
    std::vector<char*> argv;
    for (std::string& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    int rc = PsxrVrHostMain(static_cast<int>(args.size()), argv.data());
    // The runtime stopped the session while the app is still in front (the headset taken off and
    // put on again): the host starts once more; a second stop closes the app (Boto VR's).
    while (PsxrVrHostSessionStopped() && InFront(env) && !s_restarted.exchange(true)) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "the session stopped: psxr-vrhost starts again");
        std::this_thread::sleep_for(std::chrono::seconds(1));
        rc = PsxrVrHostMain(static_cast<int>(args.size()), argv.data());
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "psxr-vrhost returned %d", rc);
    return rc;
}

/// onResume: the restart is there again.
extern "C" JNIEXPORT void JNICALL Java_io_github_simplysanatori_psxr_PsxrActivity_nativeResumed(JNIEnv*, jclass) {
    s_restarted = false;
}

#endif // __ANDROID__
