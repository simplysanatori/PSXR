// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// The libretro frontend: one Vulkan instance and one device that every core gets, and one core at a time on a
// thread of its own.
//
// StartVulkan makes the instance and (in shared mode) the device before any core loads, with the union of what the
// cores ask for. Each core then gets that device whichever way it negotiates:
//  - negotiation v2 (create_device2): our create_device_wrapper returns the shared device;
//  - negotiation v1 (create_device): the core calls vkCreateDevice through the get_instance_proc_addr we hand it,
//    which returns the shared device (vkDestroyDevice/vkDestroyInstance on shared handles are no-ops);
//  - no negotiation: the device goes straight into retro_hw_render_interface_vulkan.
// Every request is checked against the shared device (extensions, queues, features) and mismatches are logged.
// --probe instead lets each core create its own device (passed through, destroyed after the run) and logs the full
// create info, which is how the union table was built.
//
// With a VR::Runtime the instance and the shared device come from the OpenXR runtime (XR_KHR_vulkan_enable2) and
// each presented frame goes to the headset's screen (vr/core_frame.h). The queue lock is then the runtime's
// (recursive), and vkQueueSubmit, vkQueueSubmit2(KHR), vkQueueWaitIdle and vkDeviceWaitIdle handed to cores take it
// for the shared queue, as ARMSX2's VKLibretro does.
//
// LibretroCore runs one core: dlopen, retro_init, retro_load_game, the HW context, then retro_run in a loop (paced
// at the core's fps if asked), then RetroArch's teardown order, the signal handlers put back and dlclose, all on
// its own thread. libretro callbacks carry no user pointer: one core runs at a time per process.

#pragma once

#include "libretro.h"

#define VK_NO_PROTOTYPES
#include "vulkan/vulkan.h"

#include "libretro_vulkan.h"
#include "psxr_libretro_vr.h"

#include "vr/core_control.h"
#include "vr/session.h"

#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace PSXR::VR::Audio {
class Output;
}

namespace PSXR::Libretro {

/// PSXR audio: where the cores' sound goes (vr/audio); null (the default) drops it. Set before the
/// first core runs; the frontend sets its rate, pauses it with the core and resets it per game.
void SetAudioOutput(VR::Audio::Output* output);

/// "[host:<tag>] ..." on stderr; the tag is the running core's file name, "host" between cores.
void Log(const char* fmt, ...);

struct FrontendOptions
{
  std::string system_dir;
  std::string psp_system_dir; // where the PSP core's PPSSPP/ is when it isn't in system_dir (a PC package's own)
  std::string save_dir;
  bool validate = false;
  bool probe = false;
  bool keep_loaded = false;
  bool restore_signals = true;
  uint32_t max_api = VK_API_VERSION_1_4; // --api 1.2: what OpenXR runtimes take (SteamVR, xrmock)
  /// PSXR qt-cores: more instance extensions, each where the loader has it (a window's surface: pcsx2-qt's Flat).
  std::vector<std::string> instance_extensions;
};

/// Loads Vulkan, makes the instance and (not in --probe) the shared device; with `xr` through the OpenXR runtime,
/// whose CreateInstance already ran, and starts its session on queue 0. False: the host exits.
bool StartVulkan(const FrontendOptions& options, VR::Runtime* xr);
/// After the last core: the XR session (then `xr` is reset), the shared device, the messenger, the instance.
void StopVulkan(std::unique_ptr<VR::Runtime>& xr);
/// Validation layer messages per core tag ("teardown": while the device goes).
const std::map<std::string, unsigned>& ValidationErrors();
const std::map<std::string, unsigned>& ValidationWarnings();

/// What a pad holds right now. The host, or the input layer, fills it from any thread; the core reads it in
/// input_state.
struct PadState
{
  uint32_t buttons = 0;     ///< 1 << RETRO_DEVICE_ID_JOYPAD_* (and PSXR_DEVICE_ID_JOYPAD_ANALOG)
  int16_t analog[2][2] = {}; ///< [RETRO_DEVICE_INDEX_ANALOG_LEFT/RIGHT][RETRO_DEVICE_ID_ANALOG_X/Y]
};
inline constexpr unsigned kMaxPorts = 4;

/// One core option from SET_VARIABLES ("Description; default|other|...").
struct CoreOption
{
  std::string key;
  std::string description;
  std::vector<std::string> values;
  std::string default_value;
};

/// The head the host hands out in GET_VR_FRAME_STATE (no tracking yet: a fixed pose).
struct Pose
{
  float yaw_deg = 0.0f;
  float pitch_deg = 0.0f;
  float ipd = 0.064f;
};

/// Calls 95-98 so far.
struct VRCalls
{
  unsigned status = 0, set_views = 0, frame_state = 0, head_pose = 0;
};

struct RunOptions
{
  std::string core, game;
  std::map<std::string, std::string> options; ///< overrides of the core's defaults
  unsigned vr_status = 0;                       ///< GET_VIDEO_VIEWS_STATUS
  unsigned frames = UINT_MAX;                   ///< retro_run calls of the loop at most
  double seconds = 0.0;  ///< if set: run until this much wall time has passed (frames still caps it)
  bool pace = false;     ///< real time at the core's fps (ARMSX2 boots on its own thread while retro_run dupes)
  double pace_fps = 0.0; ///< PSXR frame gen, tests: pace at this rate instead (50: a PAL game's timing)
  unsigned idle_us = 0;  ///< sleep after a duped frame (unpaced runs: keeps the host from spinning a core)
  std::string load_state; ///< loaded after two settling frames, before the loop
  bool same_game = false; ///< load_state is this game's own, handed over a moment ago (VR <-> Flat): Hardcore Mode takes it
};

class LibretroCore;

/// The host's say in a run. All on the core's thread.
struct RunHooks
{
  /// Before each retro_run (the loop's, RunFrames', the load_state settle): `frame` is the one about to run.
  std::function<void(LibretroCore&, unsigned frame)> before_frame;
  /// After each retro_run of the loop.
  std::function<void(LibretroCore&)> after_frame;
  /// The loop is over and the sink let go of the core's images (CoreStopped); the game is still loaded.
  std::function<void(LibretroCore&)> stopped;
  /// After the run's summary lines, before the teardown: the last picture is still there. False fails the run.
  std::function<bool(LibretroCore&)> finished;
  /// PSXR qt-cores: with no headset (StartVulkan without a runtime), each picture the core presents, as the headset
  /// would get it (inside video_refresh; its semaphores are waited by whoever draws it, before this returns).
  std::function<void(LibretroCore&, const VR::CoreFrame&)> presented;
  /// PSXR qt-cores: the core's sound, interleaved stereo frames at `sample_rate` Hz (audio_sample(_batch), the
  /// core's thread). Empty: counted only.
  std::function<void(const int16_t* frames, size_t count, double sample_rate)> audio;
};

struct Session; // libretro_core.cpp

class LibretroCore final : public VR::CoreControl
{
public:
  LibretroCore(RunOptions options, RunHooks hooks = {});
  ~LibretroCore() override;
  LibretroCore(const LibretroCore&) = delete;
  LibretroCore& operator=(const LibretroCore&) = delete;

  /// Starts the core's thread (one LibretroCore at a time).
  void Start();
  /// Waits for the thread; the run's result (loaded, a picture the host liked, no device mismatches).
  bool Join();
  /// The thread is done (the run ended, or the core never loaded).
  bool ThreadEnded() const { return ended; }
  /// How the run ended, once the thread is done: the core's retro_load_game said no (a missing
  /// disc), or it asked to shut down (RETRO_ENVIRONMENT_SHUTDOWN). `EndMessage`: what the core last
  /// told the player, if anything (the reason to show).
  bool LoadFailed() const { return load_failed; }
  bool ShutdownAsked() const { return shutdown_asked; }
  std::string EndMessage() const;

  // VR::CoreControl. Requests run on the core's thread between retro_run calls, Done there too; a request when
  // no core runs fails at once on the caller's thread.
  void Request(VR::CoreCommand command, const std::string& path = {}, Done done = {}) override;
  bool Running() const override;
  bool Paused() const override;
  const char* Console() const override;
  uint64_t Frames() const override;
  /// Unpaced while on (no sleep between retro_runs); GET_FASTFORWARDING and GET_THROTTLE_STATE
  /// tell the core.
  void SetFastForward(bool on) override;
  bool FastForward() const override;
  void SetFastForwardSpeed(int percent) override; // PSXR next-rows
  int FastForwardSpeed() const { return ff_speed; }
  VR::GameSecond LastSecond() const override { return game_meter.Last(); } // PSXR next-rows
  bool PadModeLocked() const override { return ReadBack("psxr_ps1_pad_mode").ends_with("_locked"); }
  int PadAnalog() const override
  {
    const std::string mode = ReadBack("psxr_ps1_pad_mode");
    return mode.empty() ? -1 : mode.starts_with("analog") ? 1 : 0;
  }
  /// Frames left of the Analog press (CoreCommand::Analog), for input_state.
  unsigned AnalogFrames() const { return analog_frames; }
  /// PSXR qt-cores: the frontend's, inside audio_sample(_batch) (RunHooks::audio).
  void Audio(const int16_t* frames, size_t count)
  {
    if (hooks.audio)
      hooks.audio(frames, count, sample_rate);
  }
  /// The core's sample rate (its av info), for Audio.
  double sample_rate = 44100.0;
  /// PSXR qt-cores: the frontend's, inside video_refresh (RunHooks::presented).
  bool HasPresented() const { return static_cast<bool>(hooks.presented); }
  void Presented(const VR::CoreFrame& frame)
  {
    if (hooks.presented)
      hooks.presented(*this, frame);
  }

  // Input, from any thread.
  void SetPad(unsigned port, const PadState& state);
  PadState Pad(unsigned port) const;

  // Core options, from any thread. SetOption takes effect at the core's next GET_VARIABLE_UPDATE.
  std::vector<CoreOption> Options() const;
  bool SetOption(const std::string& key, const std::string& value); ///< false: not a key the core gave
  /// The value the core uses now: one it set itself (SET_VARIABLE), the host's, else the default; empty: no such key.
  std::string OptionValue(const std::string& key) const;
  /// A value the core set for one of its own options with SET_VARIABLE (has_3d, immersive_ok); empty: never set.
  std::string ReadBack(const std::string& key) const;

  // The core's thread only (hooks, Done).
  void RunFrames(unsigned n);
  bool SaveState(const std::string& path, size_t* size = nullptr);
  bool LoadState(const std::string& path);
  bool Serialize(std::vector<uint8_t>* state);
  bool Unserialize(const std::vector<uint8_t>& state);
  void Reset();
  /// How many times Reset ran (the mods' Restart the Game to Apply ends with one).
  unsigned Resets() const { return resets.load(); }
  /// Cheats (retro_cheat_reset/retro_cheat_set); false: the core has none.
  bool ResetCheats();
  bool SetCheat(unsigned index, bool enabled, const std::string& code);
  /// The core's RETRO_MEMORY_SYSTEM_RAM (null, size 0: it gives none).
  uint8_t* SystemRam(size_t* size) { return Memory(RETRO_MEMORY_SYSTEM_RAM, size); }
  /// PSXR achievements: any of the core's memories by its id (RETRO_MEMORY_*, or
  /// PSXR_MEMORY_SCRATCHPAD); null, size 0: it gives none.
  uint8_t* Memory(unsigned id, size_t* size);
  /// The last presented image as RGBA8 (waits for the GPU).
  bool ReadLastImage(std::vector<uint8_t>* rgba, unsigned* w, unsigned* h);
  unsigned FramesPresented() const;
  unsigned ViewsStatus() const;
  void SetViewsStatus(unsigned status);
  void SetPose(const Pose& pose);
  const std::vector<retro_video_view>& Views() const;
  unsigned ViewsFlags() const;
  VRCalls Calls() const;

private:
  struct Command
  {
    VR::CoreCommand command;
    std::string path;
    Done done;
  };

  void ThreadMain();
  bool Run();
  /// Runs the queued commands; true when one was Unload.
  bool RunCommands();
  void FailQueued();

  RunOptions options;
  RunHooks hooks;
  std::unique_ptr<Session> session;
  std::thread thread;
  bool result = false;

  mutable std::mutex queue_mutex;
  std::condition_variable queue_cv;
  std::deque<Command> queue;
  bool accepting = false;          ///< under queue_mutex: the thread takes requests
  std::vector<Done> unload_done;   ///< reported after the teardown
  std::atomic<bool> running{false};
  std::atomic<unsigned> resets{0};
  std::atomic<bool> ended{false};
  std::atomic<bool> load_failed{false};
  std::atomic<bool> shutdown_asked{false};
  mutable std::mutex end_mutex;
  std::string end_message; ///< end_mutex
  std::atomic<bool> paused{false};
  std::atomic<bool> resumed{false}; ///< the pacing starts again from now
  std::atomic<bool> fast_forward{false};
  std::atomic<int> ff_speed{200}; ///< PSXR next-rows: Fast Forward Speed, percent
  VR::GameSecondMeter game_meter;  ///< PSXR next-rows: the Stats tab's game numbers (core thread)
  std::chrono::steady_clock::time_point ff_since; ///< SetFastForward's caller
  uint64_t ff_frames = 0;
  uint64_t ff_pictures = 0; ///< pictures made for the headset when Fast Forward went on
  std::atomic<unsigned> analog_frames{0};
public:
  /// PSXR qt-cores: the game's discs as the core counts them (0: it doesn't say), and the one in.
  std::atomic<unsigned> disk_count{0};
  std::atomic<unsigned> disk_index{0};
  /// Each disc's label as the core names it (the ext interface's get_image_label; empty: none).
  std::vector<std::string> DiskLabels() const {
    std::lock_guard lock(disk_mutex);
    return disk_labels;
  }
  void SetDiskLabels(std::vector<std::string> labels) {
    std::lock_guard lock(disk_mutex);
    disk_labels = std::move(labels);
  }
private:
  mutable std::mutex disk_mutex;
  std::vector<std::string> disk_labels; ///< disk_mutex
public:
private:
  std::atomic<uint64_t> frames{0};
  std::atomic<const char*> console{""};

  mutable std::mutex pads_mutex;
  PadState pads[kMaxPorts];
};

} // namespace PSXR::Libretro
