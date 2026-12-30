// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrCoreHost.h"
#include "PsxrDesktop.h"
#include "PsxrVrHost.h"

#include "DisplayWidget.h"
#include "QtHost.h"

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/VR/PsxrHooks.h"
#include "pcsx2/Host/AudioStream.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"
#include "pcsx2/SIO/Pad/Pad.h"
#include "pcsx2/SIO/Pad/PadDualshock2.h"

#include "common/Console.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/Path.h"

#include "adapter_internal.h" // vr/libretro: the shared Vulkan device
#include "vr/achievements/achievement_words.h"
#include "core_game.h"        // vr/host: psxr-vrhost's game wiring
#include "vr/flat/flat_presenter.h"
#include "vr/input/bindings.h"
#include "vr/platform.h"
#include "vr/session.h"
#include "vr/shell/vr_shell.h"
#include "vr/stereo/stereo_screen.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QTimer>

#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <mutex>

namespace
{
namespace VR = PSXR::VR;
namespace In = PSXR::VR::Input;
using PSXR::Host::CoreGame;
using PSXR::Host::CoreGameOptions;

PsxrCoreHost::WindowHooks s_hooks;
std::unique_ptr<CoreGame> s_game;            // the Qt thread
std::unique_ptr<VR::Flat::FlatPresenter> s_flat; // Flat: the core's picture in the display window
DisplaySurface* s_surface = nullptr;          // Flat: the display window
QMetaObject::Connection s_resize;
bool s_own_device = false; // Flat: StartVulkan without a runtime, ours to stop
bool s_vr = false;         // the running game shows in the headset
std::atomic<bool> s_running{false};
bool s_switching = false;
bool s_window_holds = false; // WindowHolds()
std::string s_switch_state; // the state the running game came over with (a VR <-> Flat switch), empty none

void DropSwitchState()
{
	if (!s_switch_state.empty())
		FileSystem::DeleteFilePath(s_switch_state.c_str());
	s_switch_state.clear();
}
std::string s_path, s_console; // the Qt thread
QTimer* s_watch = nullptr;
std::atomic<bool> s_paused{false};
bool s_fullscreen = false;
int s_slot = 1; // the hotkeys' selected slot

void OnQtThread(std::function<void()> job)
{
	QMetaObject::invokeMethod(qApp, std::move(job), Qt::QueuedConnection);
}

// The core's file for a console: PSXR_CORE_PS1 / PSXR_CORE_PSP, else beside the program (its lib/
// folder, then its own).
std::string CorePath(const std::string& console)
{
	const char* env = std::getenv(console == "PSP" ? "PSXR_CORE_PSP" : "PSXR_CORE_PS1");
	if (env && *env)
		return env;
	const std::string file = std::string(console == "PSP" ? "ppsspp_libretro" : "psxr_ps1_libretro") + VR::Platform::kCoreSuffix;
	for (const std::string& dir : {Path::Combine(EmuFolders::AppRoot, "../lib"), Path::Combine(EmuFolders::AppRoot, "lib"),
			 EmuFolders::AppRoot})
	{
		const std::string path = Path::Combine(dir, file);
		if (FileSystem::FileExists(path.c_str()))
			return path;
	}
	return {};
}

VR::Flat::Window FlatWindowOf(const WindowInfo& wi)
{
	VR::Flat::Window w;
	if (wi.type == WindowInfo::Type::X11)
		w.type = VR::Flat::Window::Type::Xlib;
	else if (wi.type == WindowInfo::Type::Wayland)
		w.type = VR::Flat::Window::Type::Wayland;
	else if (wi.type == WindowInfo::Type::Win32)
		w.type = VR::Flat::Window::Type::Win32;
	w.display = wi.display_connection;
	w.window = wi.window_handle;
	w.width = wi.surface_width;
	w.height = wi.surface_height;
	return w;
}

// ---- The pad: PCSX2's controller 1 as its bindings have it (the core's thread) ----

// A DualShock 2 input and the control it is on the console's pad (vr/input/bindings.h: the
// joypad button, and whether the PSP has it).
struct PadMap
{
	u32 bind;
	In::PadTarget target;
};
constexpr PadMap kButtons[] = {{PadDualshock2::PAD_CROSS, In::PadTarget::Cross},
	{PadDualshock2::PAD_CIRCLE, In::PadTarget::Circle}, {PadDualshock2::PAD_SQUARE, In::PadTarget::Square},
	{PadDualshock2::PAD_TRIANGLE, In::PadTarget::Triangle}, {PadDualshock2::PAD_L1, In::PadTarget::L1},
	{PadDualshock2::PAD_R1, In::PadTarget::R1}, {PadDualshock2::PAD_L2, In::PadTarget::L2},
	{PadDualshock2::PAD_R2, In::PadTarget::R2}, {PadDualshock2::PAD_L3, In::PadTarget::L3},
	{PadDualshock2::PAD_R3, In::PadTarget::R3}, {PadDualshock2::PAD_SELECT, In::PadTarget::Select},
	{PadDualshock2::PAD_START, In::PadTarget::Start}, {PadDualshock2::PAD_UP, In::PadTarget::Up},
	{PadDualshock2::PAD_DOWN, In::PadTarget::Down}, {PadDualshock2::PAD_LEFT, In::PadTarget::Left},
	{PadDualshock2::PAD_RIGHT, In::PadTarget::Right}};

std::atomic<int> s_family{static_cast<int>(In::PadFamily::DualShock)};

PSXR::Libretro::PadState DesktopPad(unsigned)
{
	PSXR::Libretro::PadState out{};
	PadBase* pad = Pad::GetPad(0);
	if (!pad || pad->GetType() != Pad::ControllerType::DualShock2)
		return out;
	const auto family = static_cast<In::PadFamily>(s_family.load());
	for (const PadMap& m : kButtons)
	{
		if (In::HasTarget(family, m.target) && pad->GetEffectiveInput(m.bind) >= 0.5f)
			out.buttons |= 1u << In::GetJoypadId(m.target);
	}
	// Each axis as libretro has it: -32767 left/up .. 32767 right/down (the left half is negative).
	const auto axis = [pad](u32 negative, u32 positive) {
		const float v = pad->GetEffectiveInput(positive) + pad->GetEffectiveInput(negative);
		return static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
	};
	out.analog[0][0] = axis(PadDualshock2::PAD_L_LEFT, PadDualshock2::PAD_L_RIGHT);
	out.analog[0][1] = axis(PadDualshock2::PAD_L_UP, PadDualshock2::PAD_L_DOWN);
	if (family != In::PadFamily::Psp) // one stick on the PSP
	{
		out.analog[1][0] = axis(PadDualshock2::PAD_R_LEFT, PadDualshock2::PAD_R_RIGHT);
		out.analog[1][1] = axis(PadDualshock2::PAD_R_UP, PadDualshock2::PAD_R_DOWN);
	}
	return out;
}

// ---- The core's sound: PCSX2's own audio output (its backend, device, buffer and volumes) ----

// Made on the core's thread at its first samples (and again for a new rate), gone with the game.
class CoreAudio
{
public:
	// The core's thread.
	void Write(const int16_t* frames, size_t count, double rate)
	{
		const u32 hz = static_cast<u32>(std::lround(rate));
		if (!stream || hz != stream_rate)
			Open(hz);
		if (!stream)
			return;
		const bool ff = fast_forward.load();
		const int mode = ff ? ff_mode.load() : -1;
		if (ff != was_fast_forward || mode != was_mode)
		{
			was_fast_forward = ff;
			was_mode = mode;
			ApplyFastForward(mode);
		}
		written += count;
		LogFlow();
		// PSXR next-rows: Sped Up plays every sample, faster and higher: the core's sound at the
		// Fast Forward Speed is resampled to the device's (linear), as Azahar's does.
		const double step = mode == kSpedUp ? std::max(1.0, ff_speed.load() / 100.0) : 1.0;
		for (; resample_at < static_cast<double>(count); resample_at += step)
		{
			const size_t i = static_cast<size_t>(resample_at);
			const size_t j = std::min(i + 1, count - 1);
			const float f = static_cast<float>(resample_at - static_cast<double>(i));
			chunk[fill * 2] = (frames[i * 2] * (1.0f - f) + frames[j * 2] * f) / 32768.0f;
			chunk[fill * 2 + 1] = (frames[i * 2 + 1] * (1.0f - f) + frames[j * 2 + 1] * f) / 32768.0f;
			if (++fill == AudioStream::CHUNK_SIZE)
			{
				stream->WriteChunk(chunk);
				fill = 0;
			}
		}
		resample_at -= static_cast<double>(count);
	}
	// PSXR next-rows: Fast Forward Audio's choices (VR/fast_forward_audio, Azahar's order).
	static constexpr int kSpedUp = 0, kNormalPitch = 1, kNormalSpeed = 2, kMuted = 3;
	std::atomic<int> ff_mode{kNormalPitch};
	std::atomic<int> ff_speed{200};
	void SetPaused(bool paused)
	{
		std::scoped_lock lock{mutex};
		this->paused = paused;
		if (stream)
			stream->SetPaused(paused);
	}
	std::atomic<bool> fast_forward{false};
	// The Qt thread, after the core's thread ended.
	void Close()
	{
		std::scoped_lock lock{mutex};
		stream.reset();
		stream_rate = 0;
		fill = 0;
		paused = false;
	}

private:
	u32 Volume() const
	{
		if (EmuConfig.SPU2.OutputMuted)
			return 0;
		if (fast_forward && ff_mode == kMuted)
			return 0;
		return fast_forward ? EmuConfig.SPU2.FastForwardVolume : EmuConfig.SPU2.StandardVolume;
	}
	// Normal Pitch: PCSX2's time stretch at the Fast Forward Speed (the sound keeps its pitch);
	// Normal Speed: no stretch, what the device can't take is dropped; Sped Up: resampled in Write;
	// Muted: no sound. Off again: PCSX2's own settings. The core's thread.
	void ApplyFastForward(int mode)
	{
		const bool stretch = mode < 0 ? EmuConfig.SPU2.IsTimeStretchEnabled() : mode == kNormalPitch;
		stream->SetStretchEnabled(stretch);
		stream->SetNominalRate(mode == kNormalPitch ? ff_speed.load() / 100.0f : 1.0f);
		stream->SetOutputVolume(Volume());
		resample_at = 0.0;
		static constexpr const char* kNames[] = {"sped up", "normal pitch", "normal speed", "muted"};
		PSXR::Libretro::Log("PSXR: fast forward sound %s (%d%%): time stretch %s, tempo %.2f, volume %u",
			mode < 0 ? "off" : kNames[std::clamp(mode, 0, 3)], ff_speed.load(), stretch ? "on" : "off",
			stream->GetNominalTempo(), Volume());
	}
	double resample_at = 0.0;
	int was_mode = -1;
	void Open(u32 hz)
	{
		std::scoped_lock lock{mutex};
		stream.reset();
		Error error;
		stream = AudioStream::CreateStream(EmuConfig.SPU2.Backend, hz, EmuConfig.SPU2.StreamParameters,
			EmuConfig.SPU2.DriverName.c_str(), EmuConfig.SPU2.DeviceName.c_str(), EmuConfig.SPU2.IsTimeStretchEnabled(), &error);
		if (!stream)
		{
			::Console.Error("PSXR: no sound for the game (%s)", error.GetDescription().c_str());
			stream = AudioStream::CreateNullStream(hz, EmuConfig.SPU2.StreamParameters.buffer_ms);
		}
		stream_rate = hz;
		fill = 0;
		written = 0;
		log_at = std::chrono::steady_clock::now();
		log_written = log_read = log_silent = 0;
		log_underruns = 0;
		stream->SetOutputVolume(Volume());
		stream->SetPaused(paused);
		::Console.WriteLn("PSXR: the game's sound at %u Hz through PCSX2's audio output", hz);
	}

	// Every 5 s: the core's frames in, the device's frames out (and silence), underruns since the
	// stream started (the first fill's silence is not one), what is buffered (the core's thread).
	void LogFlow()
	{
		const auto now = std::chrono::steady_clock::now();
		const double s = std::chrono::duration<double>(now - log_at).count();
		if (s < 5.0 || !stream)
			return;
		const u64 read = stream->GetReadFrames(), silent = stream->GetSilentFrames();
		const u32 underruns = stream->GetUnderruns();
		::Console.WriteLn("PSXR: sound %.0f frames/s in (the core's rate %u), %.0f/s out, %llu silent, %u underruns "
						  "in %.1f s, %u frames buffered",
			(written - log_written) / s, stream_rate, (read - log_read) / s,
			static_cast<unsigned long long>(silent - log_silent), underruns - log_underruns, s,
			stream->GetBufferedFramesRelaxed());
		log_at = now;
		log_written = written;
		log_read = read;
		log_silent = silent;
		log_underruns = underruns;
	}
	u64 written = 0;
	std::chrono::steady_clock::time_point log_at{};
	u64 log_written = 0, log_read = 0, log_silent = 0;
	u32 log_underruns = 0;

	std::mutex mutex; // stream's making and going, against SetPaused
	std::unique_ptr<AudioStream> stream;
	u32 stream_rate = 0;
	float chunk[AudioStream::CHUNK_SIZE * 2] = {};
	u32 fill = 0;
	bool paused = false;
	bool was_fast_forward = false;
};
CoreAudio s_audio;

void Notice(const std::string& text)
{
	if (s_hooks.notice)
		s_hooks.notice(text);
}

void ShowToast(const std::string& text)
{
	VR::VrShell* shell = PsxrVrHost::Shell();
	if (s_vr && shell)
		shell->ShowToast(text);
	else
		Notice(text); // the Flat picture has no OSD: the window's status bar
}

/// PSXR achievements: what Hardcore Mode forbids says so (the core refuses it too).
bool HardcoreRefuses()
{
	if (!VR::Achievements::HardcoreActive())
		return false;
	ShowToast(VR::Achievements::Words::kRefused);
	return true;
}

void Finish();
void RestartPadPoll();

// Makes the device the game goes on and starts its core (the Qt thread). `state`: a state to load
// once the core runs (a VR <-> Flat switch), empty none.
bool Launch(bool vr, const std::string& state, bool same_game = false)
{
	PSXR::Libretro::FrontendOptions fo;
	PsxrVrHost::FillFrontendOptions(&fo);
	if (vr && !PsxrVrHost::StartXrForCore())
	{
		Notice("VR needs an OpenXR runtime and a headset: Flat."); // draft (PsxrVrHost's)
		PsxrDesktop::FallBackToFlat();
		vr = false;
	}
	VR::Runtime* xr = nullptr;
	VR::VrShell* shell = nullptr;
	if (vr)
	{
		xr = PsxrVrHost::Xr();
		shell = PsxrVrHost::Shell();
	}
	else
	{
		// Flat: a device of the game's own with the window system's surface (the headset's
		// session goes: one Vulkan frontend in the process).
		PsxrVrHost::StopXrForCore();
		for (const char* e : VR::Flat::InstanceExtensions())
			fo.instance_extensions.push_back(e);
		if (!PSXR::Libretro::StartVulkan(fo, nullptr))
		{
			std::unique_ptr<VR::Runtime> none;
			PSXR::Libretro::StopVulkan(none);
			Notice("No Vulkan device for the game."); // draft
			return false;
		}
		s_own_device = true;
		const auto& vk = PSXR::Libretro::s_vk;
		s_flat = std::make_unique<VR::Flat::FlatPresenter>();
		// The window's presents on the family's second queue when the shared device has one (the
		// cores and the passes use the first): a slow present never holds the shared queue's lock.
		for (const auto& [family, count] : vk.device_queues)
		{
			if (family == vk.queue_family && count >= 2)
			{
				VkQueue second = VK_NULL_HANDLE;
				reinterpret_cast<PFN_vkGetDeviceQueue>(vk.GetDeviceProcAddr(vk.device, "vkGetDeviceQueue"))(
					vk.device, family, 1, &second);
				s_flat->SetPresentQueue(second, &PSXR::Libretro::s_vk.second_queue_lock);
			}
		}
		if (!s_flat->Init(vk.GetInstanceProcAddr, vk.instance, vk.gpu, vk.device, vk.queue_family, vk.queue,
				vk.queue_lock, PsxrDesktop::Store()))
		{
			Console.Error("PSXR: no Flat presenter: the game runs unseen");
		}
		s_surface = s_hooks.acquire ? s_hooks.acquire(s_fullscreen) : nullptr;
		if (s_surface)
		{
			if (const std::optional<WindowInfo> wi = s_surface->getWindowInfo())
				s_flat->SetWindow(FlatWindowOf(*wi));
			s_resize = QObject::connect(s_surface, &DisplaySurface::windowResizedEvent, qApp, [](u32, u32, float) {
				if (s_surface && s_flat)
					if (const std::optional<WindowInfo> wi = s_surface->getWindowInfo())
						s_flat->SetWindow(FlatWindowOf(*wi));
			});
		}
	}
	s_vr = vr;
	PsxrVrHost::SetCoreMode(vr);
	if (vr && s_console == "PS1")
	{
		VkPhysicalDeviceProperties gpu{};
		PSXR::Libretro::s_vk.GetPhysicalDeviceProperties(PSXR::Libretro::s_vk.gpu, &gpu);
		s_window_holds = s_window_holds || gpu.vendorID == 0x10DE;
	}

	CoreGameOptions o;
	o.run.core = CorePath(s_console);
	if (s_console == "PS1") // its BIOS can be in the folder the player chose, beside the PS2 one
		o.run.options["psxr_ps1_bios_dir"] = EmuFolders::Bios;
	o.run.game = s_path;
	o.run.pace = true;
	o.run.idle_us = 500;
	o.run.load_state = state;
	o.run.same_game = same_game && !state.empty(); // PSXR achievements
	o.xr = xr;
	o.shell = shell;
	o.settings = PsxrDesktop::Store();
	o.states_dir = Path::Combine(fo.save_dir, "states"); // psxr-vrhost's <save dir>/states
	FileSystem::EnsureDirectoryExists(o.states_dir.c_str(), false);
	o.pad = DesktopPad;
	o.toggled = [](VR::StereoScreen::Result r) {
		switch (r)
		{
			case VR::StereoScreen::Result::On: ShowToast("Immersive Mode: On"); break;
			case VR::StereoScreen::Result::Off: ShowToast("Immersive Mode: Off"); break;
			case VR::StereoScreen::Result::NoStereo:
				ShowToast(VR::UI::ExplainLock(VR::UI::Lock::NoImmersive));
				break;
			case VR::StereoScreen::Result::NoCore: break;
		}
	};
	s_family = static_cast<int>(In::FamilyOf(s_console == "PSP" ? In::Console::PSP : In::Console::PS1));
	PSXR::Libretro::RunHooks hooks;
	hooks.audio = [](const int16_t* frames, size_t count, double rate) { s_audio.Write(frames, count, rate); };
	// Fast Forward (the VR menu's) at PCSX2's fast forward volume.
	hooks.before_frame = [](PSXR::Libretro::LibretroCore& core, unsigned frame) {
		const bool ff = core.FastForward();
		// PSXR next-rows: Fast Forward Audio, the game's own value else the global one (read as
		// Fast Forward goes on, and twice a second while it runs).
		if (ff && (!s_audio.fast_forward || frame % 30 == 0))
		{
			const std::string name = PSXR::VR::StringFor(*PsxrDesktop::Store(), PsxrCoreHost::GameKey(),
				PSXR::VR::Keys::kFastForwardAudio, PSXR::VR::Keys::kFastForwardAudioDefault);
			s_audio.ff_mode = name == "sped_up" ? CoreAudio::kSpedUp : name == "normal_speed" ? CoreAudio::kNormalSpeed :
			                  name == "muted"   ? CoreAudio::kMuted  : CoreAudio::kNormalPitch;
		}
		s_audio.ff_speed = core.FastForwardSpeed();
		s_audio.fast_forward = ff;
	};
	if (s_flat)
	{
		VR::Flat::FlatPresenter* flat = s_flat.get();
		hooks.presented = [flat](PSXR::Libretro::LibretroCore&, const VR::CoreFrame& f) { flat->Present(f); };
		hooks.stopped = [flat](PSXR::Libretro::LibretroCore&) { flat->CoreStopped(); };
	}
	Console.WriteLn("PSXR: %s %s in %s with %s%s", s_console.c_str(), s_path.c_str(), vr ? "VR" : "Flat",
		o.run.core.c_str(), state.empty() ? "" : " (its state from the other mode)");
	s_game = std::make_unique<CoreGame>(std::move(o), hooks);
	if (s_flat)
	{
		s_flat->SetGame(s_game->Game().key);
		if (VR::StereoScreen* stereo = s_game->Stereo())
			stereo->SetZBufferSink([flat = s_flat.get()](const VR::ZBufferSettings& z) { flat->SetZBuffer(z); });
	}
	s_paused = false;
	s_game->Start();
	return true;
}

// The core's thread is over (Stop, the VR menu's Close Game, the headset's quit, a core that would
// not load): what Launch made goes (the Qt thread).
void TearDown()
{
	if (s_game)
	{
		s_game->Join();
		s_game.reset();
	}
	s_audio.Close();
	QObject::disconnect(s_resize);
	if (s_flat)
	{
		s_flat->ClearWindow();
		s_flat->Shutdown();
		s_flat.reset();
	}
	if (s_surface)
	{
		s_surface = nullptr;
		if (s_hooks.release)
			s_hooks.release();
	}
	if (s_own_device)
	{
		std::unique_ptr<VR::Runtime> none;
		PSXR::Libretro::StopVulkan(none);
		s_own_device = false;
	}
	for (const auto& [tag, n] : PSXR::Libretro::ValidationErrors())
		Console.WriteLn("PSXR: validation errors %s: %u", tag.c_str(), n);
}

void Finish()
{
	if (!s_running)
		return;
	// A game that could not start (no disc, no BIOS) or whose core asked to stop: its reason.
	std::string reason;
	bool ended_itself = false, never_started = false;
	if (s_game && s_game->Core().ThreadEnded() && (s_game->Core().LoadFailed() || s_game->Core().ShutdownAsked()))
	{
		ended_itself = true;
		reason = s_game->Core().EndMessage();
		never_started = s_game->Core().LoadFailed() || s_game->Core().Frames() == 0;
		// A core that asks to stop before its first frame did not start either (no BIOS).
		if (reason.empty() && never_started)
			reason = "The game could not start."; // draft (psxr-vrhost's)
	}
	const bool was_vr = s_vr;
	TearDown();
	DropSwitchState();
	if (ended_itself)
	{
		Console.WriteLn("PSXR: the game ended itself: %s", reason.empty() ? "(no reason)" : reason.c_str());
		VR::VrShell* shell = PsxrVrHost::Shell();
		if (was_vr && shell)
			shell->GameEnded(reason); // the Games tab, the reason as a toast
		else if (never_started && s_hooks.failed)
			s_hooks.failed(reason);
		else if (!reason.empty() && s_hooks.notice)
			s_hooks.notice(reason); // no game window left for an OSD message
	}
	s_running = false;
	s_vr = false;
	s_path.clear();
	s_console.clear();
	if (s_watch)
		s_watch->stop();
	PsxrHooks::Hotkey = nullptr;
	s_fullscreen = false;
	PsxrVrHost::CoreEnded();
	RestartPadPoll();
	Console.WriteLn("PSXR: the game stopped");
	if (s_hooks.state)
		s_hooks.state(false, {});
}

// The pads' poll: every 8 ms while a game of this slot runs, PCSX2's 100 ms otherwise (no VM).
void RestartPadPoll()
{
	QMetaObject::invokeMethod(g_emu_thread, [] {
		if (VMManager::HasValidVM())
			return; // the VM polls them itself
		g_emu_thread->stopBackgroundControllerPollTimer();
		g_emu_thread->startBackgroundControllerPollTimer();
	}, Qt::QueuedConnection);
}

// PCSX2's hotkeys while a game of this slot plays (InputManager's thread): those that mean
// something for it go to the Qt thread. True: taken.
bool OnHotkey(const char* name, int pressed)
{
	const std::string n = name;
	static const char* const kTaken[] = {"FrameAdvance", "TogglePause", "ToggleFullscreen", "ToggleTurbo", "HoldTurbo",
		"ToggleFrameLimit", "ShutdownVM", "ResetVM", "SaveStateToSlot", "LoadStateFromSlot", "PreviousSaveStateSlot",
		"NextSaveStateSlot", "SaveStateAndSelectNextSlot", "SelectNextSlotAndSaveState", "Screenshot"};
	bool taken = n.rfind("SaveStateToSlot", 0) == 0 || n.rfind("LoadStateFromSlot", 0) == 0;
	for (const char* k : kTaken)
		taken |= n == k;
	if (!taken || !s_running)
		return false;
	OnQtThread([n, pressed] {
		if (!s_running)
			return;
		if (n == "HoldTurbo")
		{
			if (pressed >= 0)
				PsxrCoreHost::SetFastForward(pressed > 0);
			return;
		}
		if (pressed)
			return; // on release, as PCSX2's
		const auto slot_of = [&n](const char* prefix) {
			return std::atoi(n.c_str() + std::strlen(prefix));
		};
		if (n == "TogglePause")
			PsxrCoreHost::SetPaused(!PsxrCoreHost::Paused());
		else if (n == "FrameAdvance")
			PsxrCoreHost::FrameAdvance();
		else if (n == "ToggleFullscreen")
			PsxrCoreHost::SetFullscreen(!PsxrCoreHost::Fullscreen());
		else if (n == "ToggleTurbo" || n == "ToggleFrameLimit")
			PsxrCoreHost::SetFastForward(!PsxrCoreHost::FastForward());
		else if (n == "ShutdownVM")
			PsxrCoreHost::Stop();
		else if (n == "ResetVM")
			PsxrCoreHost::Reset();
		else if (n == "Screenshot")
			PsxrCoreHost::Screenshot();
		else if (n == "PreviousSaveStateSlot" || n == "NextSaveStateSlot")
		{
			s_slot = (s_slot - 1 + (n == "NextSaveStateSlot" ? 1 : PsxrCoreHost::kSlots - 1)) % PsxrCoreHost::kSlots + 1;
			ShowToast("Save slot " + std::to_string(s_slot)); // draft
		}
		else if (n == "SaveStateToSlot")
			PsxrCoreHost::SaveSlot(s_slot);
		else if (n == "LoadStateFromSlot")
			PsxrCoreHost::LoadSlot(s_slot);
		else if (n == "SaveStateAndSelectNextSlot")
		{
			PsxrCoreHost::SaveSlot(s_slot);
			s_slot = s_slot % PsxrCoreHost::kSlots + 1;
		}
		else if (n == "SelectNextSlotAndSaveState")
		{
			s_slot = s_slot % PsxrCoreHost::kSlots + 1;
			PsxrCoreHost::SaveSlot(s_slot);
		}
		else if (n.rfind("SaveStateToSlot", 0) == 0)
			PsxrCoreHost::SaveSlot(slot_of("SaveStateToSlot"));
		else if (n.rfind("LoadStateFromSlot", 0) == 0)
			PsxrCoreHost::LoadSlot(slot_of("LoadStateFromSlot"));
	});
	return true;
}

void Watch()
{
	PsxrHooks::Hotkey = OnHotkey;
	RestartPadPoll();
	if (!s_watch)
	{
		s_watch = new QTimer(qApp);
		s_watch->setInterval(100);
		QObject::connect(s_watch, &QTimer::timeout, qApp, [] {
			if (s_running && !s_switching && s_game && s_game->Core().ThreadEnded())
				Finish();
		});
	}
	s_watch->start();
}
} // namespace

namespace PsxrCoreHost
{
	void SetWindowHooks(WindowHooks hooks)
	{
		s_hooks = std::move(hooks);
	}

	bool Start(const std::string& path, const std::string& console, const std::string& state)
	{
		if (s_running)
			Stop();
		const std::string core = CorePath(console);
		if (core.empty())
		{
			Notice(std::string(console == "PSP" ? "No PSP core (ppsspp_libretro" : "No PS1 core (psxr_ps1_libretro") +
				VR::Platform::kCoreSuffix + ") beside PSXR."); // draft
			return false;
		}
		s_path = path;
		s_console = console;
		s_running = true;
		if (!Launch(!PsxrDesktop::IsFlat(), state)) // a state of the core's own format (-statefile), tried for 30 s
		{
			s_running = false;
			TearDown();
			return false;
		}
		Watch();
		if (s_hooks.state)
		{
			std::string title = s_game ? s_game->Game().title : std::string();
			s_hooks.state(true, title.empty() ? Path::GetFileTitle(path).data() : title);
		}
		OnQtThread([] { FollowFlat(); }); // Flat or VR changed while it started
		return true;
	}

	void Stop()
	{
		if (!s_running || !s_game)
			return;
		s_game->Core().Request(VR::CoreCommand::Unload);
		Finish();
	}

	bool Running()
	{
		return s_running;
	}

	bool WindowHolds()
	{
		return s_window_holds;
	}

	bool Paused()
	{
		return s_running && s_paused;
	}

	void SetPaused(bool paused)
	{
		if (!s_running || !s_game)
			return;
		s_game->Core().Request(paused ? VR::CoreCommand::Pause : VR::CoreCommand::Resume);
		s_paused = paused;
		::Console.WriteLn("PSXR: %s", paused ? "paused" : "resumed");
		s_audio.SetPaused(paused);
	}

	bool InVr() { return s_running && s_vr; }
	void ShowMessage(const std::string& text) { ShowToast(text); }

	void FrameAdvance()
	{
		if (!s_running || !s_game || HardcoreRefuses())
			return;
		s_paused = true; // the game stays paused after its one frame
		s_audio.SetPaused(true);
		s_game->Core().Request(VR::CoreCommand::FrameAdvance, {}, [](const VR::CoreCommandResult& r) {
			::Console.WriteLn("PSXR: frame advance: %s (%s)", r.ok ? "one frame" : "FAILED", r.detail.c_str());
		});
	}

	void Reset()
	{
		if (s_running && s_game)
			s_game->Core().Request(VR::CoreCommand::Reset);
	}

	std::string SlotPath(int slot)
	{
		if (!s_game)
			return {};
		const VR::ShellGame& g = s_game->Game();
		return g.states_dir + "/" + g.key + ".slot" + std::to_string(slot) + ".state"; // the VR menu's names
	}

	void SaveSlot(int slot)
	{
		if (!s_running || !s_game || slot < 1 || slot > kSlots)
			return;
		const std::string path = SlotPath(slot);
		s_game->Core().Request(VR::CoreCommand::SaveState, path, [slot](const VR::CoreCommandResult& r) {
			::Console.WriteLn("PSXR: save slot %d: %s (%s)", slot, r.ok ? "saved" : "NOT saved", r.detail.c_str());
			OnQtThread([slot, ok = r.ok] {
				ShowToast(ok ? "State saved to slot " + std::to_string(slot) : "The state was not saved."); // draft
			});
		});
	}

	void LoadSlot(int slot)
	{
		if (!s_running || !s_game || slot < 1 || slot > kSlots || HardcoreRefuses())
			return;
		const std::string path = SlotPath(slot);
		if (!FileSystem::FileExists(path.c_str()))
		{
			ShowToast("Slot " + std::to_string(slot) + " is empty."); // draft
			return;
		}
		s_game->Core().Request(VR::CoreCommand::LoadState, path, [slot](const VR::CoreCommandResult& r) {
			::Console.WriteLn("PSXR: load slot %d: %s", slot, r.ok ? "loaded" : "NOT loaded");
			OnQtThread([slot, ok = r.ok] {
				ShowToast(ok ? "State loaded from slot " + std::to_string(slot) : "The state was not loaded."); // draft
			});
		});
	}

	void Screenshot()
	{
		if (!s_running || !s_game)
			return;
		FileSystem::EnsureDirectoryExists(EmuFolders::Snapshots.c_str(), false);
		const std::time_t now = std::time(nullptr);
		char when[32];
		std::strftime(when, sizeof(when), "%Y%m%d-%H%M%S", std::localtime(&now));
		const std::string path = Path::Combine(EmuFolders::Snapshots, s_game->Game().key + "-" + when + ".png");
		const auto done = [path](bool ok) {
			::Console.WriteLn("PSXR: screenshot %s: %s", path.c_str(), ok ? "written" : "NOT written");
			OnQtThread([path, ok] { ShowToast(ok ? "Screenshot saved." : "The screenshot was not saved."); }); // draft
		};
		if (s_flat && s_surface)
			s_flat->RequestScreenshot(path, done); // the window as the player sees it
		else
			s_game->Core().Request(VR::CoreCommand::Screenshot, path,
				[done](const VR::CoreCommandResult& r) { done(r.ok); });
	}

	bool Fullscreen()
	{
		return s_fullscreen;
	}

	void SetFullscreen(bool fullscreen)
	{
		if (!s_running || !s_flat || fullscreen == s_fullscreen || !s_hooks.acquire)
			return;
		// The display window is made again for full screen: the presenter lets go of the old one first.
		s_fullscreen = fullscreen;
		QObject::disconnect(s_resize);
		s_flat->ClearWindow();
		s_surface = s_hooks.acquire(fullscreen);
		if (!s_surface)
			return;
		if (const std::optional<WindowInfo> wi = s_surface->getWindowInfo())
			s_flat->SetWindow(FlatWindowOf(*wi));
		s_resize = QObject::connect(s_surface, &DisplaySurface::windowResizedEvent, qApp, [](u32, u32, float) {
			if (s_surface && s_flat)
				if (const std::optional<WindowInfo> wi = s_surface->getWindowInfo())
					s_flat->SetWindow(FlatWindowOf(*wi));
		});
		::Console.WriteLn("PSXR: %s", fullscreen ? "full screen" : "windowed");
	}

	void SetFastForward(bool on)
	{
		if (s_running && s_game && s_game->Core().FastForward() != on)
		{
			s_game->Core().SetFastForward(on);
			::Console.WriteLn("PSXR: fast forward %s", on ? "on" : "off");
		}
	}

	bool FastForward()
	{
		return s_running && s_game && s_game->Core().FastForward();
	}

	unsigned DiscCount()
	{
		return s_running && s_game ? s_game->Core().disk_count.load() : 0;
	}

	unsigned DiscIndex()
	{
		return s_running && s_game ? s_game->Core().disk_index.load() : 0;
	}

	std::string DiscLabel(unsigned index)
	{
		if (!s_running || !s_game)
			return {};
		const std::vector<std::string> labels = s_game->Core().DiskLabels();
		return index < labels.size() ? labels[index] : std::string();
	}

	void ChangeDisc(unsigned index)
	{
		if (!s_running || !s_game)
			return;
		s_game->Core().Request(VR::CoreCommand::ChangeDisc, std::to_string(index), [](const VR::CoreCommandResult& r) {
			::Console.WriteLn("PSXR: change disc: %s %s", r.detail.c_str(), r.ok ? "in" : "NOT changed");
			OnQtThread([ok = r.ok, d = r.detail] { ShowToast(ok ? "Disc changed: " + d : "The disc was not changed."); }); // draft
		});
	}

	std::string GameKey()
	{
		return s_game ? s_game->Game().key : std::string();
	}

	std::string GamePath()
	{
		return s_running ? s_path : std::string();
	}

	void LoadState(const std::string& path)
	{
		if (!s_running || !s_game || HardcoreRefuses())
			return;
		s_game->Core().Request(VR::CoreCommand::LoadState, path, [path](const VR::CoreCommandResult& r) {
			::Console.WriteLn("PSXR: state %s: %s", path.c_str(), r.ok ? "loaded" : "NOT loaded");
		});
	}

	std::string Console()
	{
		return s_running ? s_console : std::string();
	}

	PSXR::VR::StereoScreen* Stereo()
	{
		return s_game ? s_game->Stereo() : nullptr;
	}

	void FollowFlat()
	{
		const bool want_vr = !PsxrDesktop::IsFlat();
		// No game yet: Launch runs the events while it opens the window, and Start comes back here after it.
		if (!s_running || !s_game || s_switching || want_vr == s_vr)
			return;
		s_switching = true;
		// The game's state goes over: saved by this core, loaded by the next one on the other device.
		// A file of its own each time: a switch while this core still starts must leave it the one it has yet to load.
		std::string state = Path::Combine(EmuFolders::Cache, "psxr-switch-a.state");
		if (state == s_switch_state)
			state = Path::Combine(EmuFolders::Cache, "psxr-switch-b.state");
		FileSystem::DeleteFilePath(state.c_str());
		::Console.WriteLn("PSXR: %s -> %s", s_vr ? "VR" : "Flat", want_vr ? "VR" : "Flat");
		s_game->Core().Request(VR::CoreCommand::SaveState, state);
		s_game->Core().Request(VR::CoreCommand::Unload);
		TearDown();
		const bool saved = FileSystem::FileExists(state.c_str());
		if (saved)
			DropSwitchState();
		else if (!s_switch_state.empty())
			::Console.Warning("PSXR: the game's state was not saved: it goes on from the last switch");
		else
			::Console.Warning("PSXR: the game's state was not saved: it starts again");
		if (saved)
			s_switch_state = std::move(state);
		const bool ok = Launch(want_vr, s_switch_state, saved); // an older state is a load like any other: Hardcore Mode refuses it
		s_switching = false;
		if (!ok)
		{
			Finish();
			return;
		}
		// A change while switching.
		OnQtThread([] { FollowFlat(); });
	}

	void PlayFromMenu(const std::string& path, const std::string& console)
	{
		::Console.WriteLn("PSXR: the VR menu plays %s (%s)", path.c_str(), console.c_str());
		if (s_hooks.play)
			s_hooks.play(path, console);
	}

	unsigned DesktopPadButtons()
	{
		return DesktopPad(0).buttons;
	}

	void Shutdown()
	{
		Stop();
		delete s_watch;
		s_watch = nullptr;
		s_hooks = {};
	}
} // namespace PsxrCoreHost
