// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrVrHost.h"
#include "PsxrDesktop.h"
#include "PsxrCoreHost.h"
#include "PsxrModsSink.h"
#include "PsxrWindow.h"

#include "QtHost.h"

#include "pcsx2/Config.h"
#include "pcsx2/GS/GS.h"
#include "pcsx2/GS/Renderers/Vulkan/VKLibretro.h"
#include "pcsx2/Host.h"
#include "pcsx2/MTGS.h"
#include "pcsx2/SIO/Pad/Pad.h"
#include "pcsx2/SIO/Pad/PadDualshock2.h"
#include "pcsx2/SPU2/spu2.h"
#include "pcsx2/Counters.h"
#include "pcsx2/PerformanceMetrics.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/VR/PsxrHooks.h"
#include "pcsx2/VR/PsxrFrameCalls.h" // before any other libretro header (its include order)
#include "pcsx2/VR/PSXRImmersive.h"
#include "pcsx2/GS/Renderers/Common/GSPsxrDepth.h"
#include "pcsx2/GS/Renderers/Common/GSPsxrEyes.h"
#include "pcsx2/GS/Renderers/Vulkan/GSFoveationVK.h"

#include "common/Console.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/Path.h"

#include "adapter_internal.h" // vr/libretro: the shared Vulkan device
#include "vr_calls.h"          // vr/libretro: the VR calls, answered as for a libretro core

// PsxrFrameCalls.h came first with the core's copy of the view calls, which has no status bits.
#ifndef RETRO_VIDEO_VIEWS_STATUS_PRESENTS
#define RETRO_VIDEO_VIEWS_STATUS_PRESENTS (1 << 0)
#define RETRO_VIDEO_VIEWS_STATUS_STEREO (1 << 1)
#define RETRO_VIDEO_VIEWS_STATUS_HMD (1 << 2)
#endif
#include "vr_shared/common/transient_memory.h" // PSXR next-memory
#include "vr/libretro/libretro_frontend.h"
#include "common/cpu_affinity.h" // PSXR next-picture: Use All CPU Cores (vr_shared)
#include "frame_xr/immersive_names.h" // PSXR next-scale: World Scale's stops (vr_shared)
#include "vr/diorama/core_layers_state.h"
#include "vr/direct_drawing.h"
#include "vr/dynamic_res.h" // PSXR next-rows: Dynamic Resolution
#include "vr/flat/flat_presenter.h"
#include "vr/framegen/dll_files.h"
#include "vr/log.h"
#include "vr/post/post_shaders.h"
#include "vr/post/shader_files.h"
#include "vr/session.h"
#include "vr/settings_keys.h"
#include "vr/shell/game_scan.h"
#include "vr/shell/vr_shell.h"
#include "vr/stereo/eye_convergence.h"
#include "vr/stereo/stereo_screen.h"
#include "vr/stereo/window_parallax.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QTimer>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace
{
namespace VR = PSXR::VR;
namespace Keys = PSXR::VR::Keys;

VR::SettingsStore* s_store = nullptr;
std::unique_ptr<VR::VrShell> s_shell;
std::unique_ptr<VR::Games::GameLibrary> s_library; // PSXR qt-cores: the Games tab's list
std::unique_ptr<VR::Runtime> s_xr;
std::atomic<VR::Runtime*> s_xr_frames{nullptr}; // the GS thread's view of s_xr while VR draws
std::atomic<bool> s_available{true};
std::atomic<bool> s_vr{false}; // VKLibretro is (or is about to be) the GS's way out

// Where a PS2 game's picture goes (PSXR desktop): the GS's own swapchain in the window (plain
// Flat), the Flat presenter in the window (Flat with Flat 3D or the passes: the GS draws
// swapchain-less on a device of the presenter's, as in VR), or the headset.
enum class Mode { FlatDirect, FlatPresented, Vr };
Mode s_mode = Mode::FlatDirect;                    // Qt thread: where the GS is now
std::atomic<Mode> s_gs_mode{Mode::FlatDirect};     // AdjustConfig's view (any thread)
std::unique_ptr<VR::Flat::FlatPresenter> s_flat;   // Flat presented: on the shared device
std::atomic<VR::Flat::FlatPresenter*> s_flat_frames{nullptr}; // the GS thread's view of s_flat
bool s_flat_failed = false; // no presenter device could be made: plain Flat (once a session)
std::atomic<bool> s_no_window{false}; // the GS is between two shared devices: nothing of it on the window
std::atomic<bool> s_switching{false};
int s_flat_subscription = 0;
std::vector<int> s_apply_subscriptions;
std::string s_game; // the running game's serial (Qt thread)

void OnQtThread(std::function<void()> job)
{
	QMetaObject::invokeMethod(qApp, std::move(job), Qt::QueuedConnection);
}

// ---- The native PS2's libretro environment (step 1 of the one app, PLAN.md) ----
//
// The PS2 VR code the libretro core has (pcsx2/VR: PsxrFrameCalls, PSXRImmersive) talks to its
// frontend through environment calls. Here pcsx2-qt is that frontend: the VR calls get the same
// answers psxr-vrhost gives a libretro core (src/vr/libretro/vr_calls.h), the options are
// StereoScreen's (below). The GS thread (a presented frame), the CPU thread (each vsync) and the
// Qt thread call in; one mutex keeps the calls' state.

std::mutex s_env_mutex;
std::mutex s_readback_mutex;               // VrSide::readback (StereoScreen reads it on its threads)
PSXR::Libretro::VrSide s_side;             // s_env_mutex
std::atomic<unsigned> s_env_frame{0};      // vsyncs, for the logs
std::vector<std::string> s_option_storage; // GET_VARIABLE's answers stay alive (s_env_mutex)

std::string Option(const char* key);

bool NativeEnvironment(unsigned cmd, void* data)
{
	std::lock_guard lock(s_env_mutex);
	VR::Runtime* xr = s_xr_frames.load();
	if (bool result = false; PSXR::Libretro::VrEnvironment(s_side, cmd, data, s_env_frame, xr, &s_readback_mutex, &result))
		return result;
	switch (cmd)
	{
		case RETRO_ENVIRONMENT_GET_VARIABLE:
		{
			auto* var = static_cast<retro_variable*>(data);
			const std::string value = Option(var->key);
			if (value.empty())
				return false;
			if (s_option_storage.size() > 64)
				s_option_storage.erase(s_option_storage.begin(), s_option_storage.begin() + 32);
			s_option_storage.push_back(value);
			var->value = s_option_storage.back().c_str();
			return true;
		}
		default:
			return false;
	}
}

// The headset is there (VR on): GET_VR_FRAME_STATE answers, as psxr-vrhost's HMD status.
void SetHmd(bool on)
{
	std::lock_guard lock(s_env_mutex);
	s_side.vr_status = on ? (RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO | RETRO_VIDEO_VIEWS_STATUS_HMD) : 0;
}

// Immersive's options PSXRImmersive reads as they change: no settings reload.
bool LiveImmersiveOption(const std::string& key)
{
	return key == "armsx2_world_scale" || key == "armsx2_camera_pullback" || key == "armsx2_hud_spacing_x" ||
	       key == "armsx2_hud_spacing_y";
}

// An option StereoScreen set that the PS2 reads itself (the rest go through AdjustConfig).
void ApplyNativeOption(const std::string& key)
{
	if (key == "psxr_depth")
		GSPsxrDepth::s_enabled.store(Option("psxr_depth") == "enabled", std::memory_order_relaxed);
	else if (key == "armsx2_immersive" || LiveImmersiveOption(key)) // PSXR next-scale: World Scale too
		PSXRImmersive::ApplyOptions(NativeEnvironment);
}

// ---- PSXR's 3D for the GS: StereoScreen's ARMSX2 options, without a libretro core ----
//
// The libretro core reads these options into the GS's stereo settings (pcsx2-libretro/Main.cpp,
// armsx2_stereo*); here AdjustConfig does the same on the settings PCSX2 just read.

// Flat 3D and Swap Eyes as the store has them (AdjustConfig runs under PCSX2's settings lock).
std::atomic<int> s_flat_3d{Keys::kFlat3DDefault};
std::atomic<bool> s_swap_eyes{Keys::kFlatSwapEyesDefault};

std::mutex s_options_mutex;
std::map<std::string, std::string> s_options; // s_options_mutex
// The running game's 3D: the Qt thread replaces it, the CPU thread (Poll) and the XR thread (the
// shell's caps and toggle) use it, each through a copy taken under the mutex.
std::mutex s_stereo_mutex;
std::shared_ptr<VR::StereoScreen> s_stereo_now;
std::shared_ptr<VR::StereoScreen> Stereo()
{
	std::scoped_lock lock{s_stereo_mutex};
	return s_stereo_now;
}
void SetStereo(std::shared_ptr<VR::StereoScreen> stereo)
{
	std::shared_ptr<VR::StereoScreen> old;
	{
		std::scoped_lock lock{s_stereo_mutex};
		old = std::exchange(s_stereo_now, std::move(stereo));
	}
	if (old)
		old->Attach(VR::StereoScreen::CoreAccess{});
}
std::atomic<bool> s_apply_posted{false};

const std::map<std::string, std::vector<std::string>>& OptionValues()
{
	static const std::map<std::string, std::vector<std::string>> values = [] {
		std::map<std::string, std::vector<std::string>> v;
		v["armsx2_stereo"] = {"disabled", "enabled"};
		for (int i = 0; i <= 200; i += 10)
			v["armsx2_stereo_separation"].push_back(std::to_string(i));
		for (int i = -100; i <= 100; i += 10)
			v["armsx2_stereo_convergence"].push_back(std::to_string(i));
		v["armsx2_dominant_eye"] = {"both", "left", "right"};
		for (int i = -50; i <= 50; i += 10)
			v["armsx2_hud_depth"].push_back(std::to_string(i));
		v["armsx2_window_parallax"] = {"disabled", "enabled"};
		v["armsx2_immersive"] = {"disabled", "enabled"}; // PSXR Immersive (pcsx2/VR/PSXRImmersive.h)
		for (const float stop : FrameXr::Immersive::Names::kWorldScaleStops) // PSXR next-scale
			v["armsx2_world_scale"].push_back(std::to_string(static_cast<int>(stop)));
		for (int i = -100; i <= 300; i += 5) // PSXR n-immersive
			v["armsx2_camera_pullback"].push_back(std::to_string(i));
		for (int i = 0; i <= 150; i += 5)
			for (const char* key : {"armsx2_hud_spacing_x", "armsx2_hud_spacing_y"})
				v[key].push_back(std::to_string(i));
		v["psxr_depth"] = {"disabled", "enabled"};       // Z-Buffer 3D: the GS keeps the shown frame's depth
		for (int i = 1; i <= 8; i++)                     // PSXR picture: Internal Resolution in the headset
			v["armsx2_upscale"].push_back(std::to_string(i) + "x");
		// Texture Filter: the libretro core's names (pcsx2-libretro/Main.cpp)
		v["armsx2_texture_filtering"] = {"Bilinear (PS2)", "Nearest", "Bilinear (Forced excluding sprites)"};
		v["armsx2_anisotropic_filtering"] = {"0", "8"};
		return v;
	}();
	return values;
}

void PostApplySettings()
{
	// One reload for a burst of changes (StereoScreen sends its options one by one).
	if (s_apply_posted.exchange(true))
		return;
	OnQtThread([] {
		s_apply_posted = false;
		if (VMManager::HasValidVM())
			g_emu_thread->applySettings();
	});
}

std::string Option(const char* key)
{
	std::scoped_lock lock{s_options_mutex};
	const auto it = s_options.find(key);
	return it == s_options.end() ? std::string() : it->second;
}

// VMManager::LoadCoreSettings, any thread that loads settings: the stereo rendering is PSXR's.
void AdjustConfig(Pcsx2Config& config)
{
	Pcsx2Config::GSOptions& gs = config.GS;
	const bool three_d = Option("armsx2_stereo") == "enabled";
	const bool flat = PsxrDesktop::IsFlat();
	const int flat_3d = s_flat_3d;
	const bool swap = s_swap_eyes;
	GSStereoMode mode = GSStereoMode::Off;
	const Mode gs_mode = s_gs_mode.load();
	if (three_d && (gs_mode == Mode::Vr || (gs_mode == Mode::FlatPresented && flat_3d != Keys::kFlat3DOff)))
		mode = GSStereoMode::FullSideBySide; // each eye its own canvas; the headset or the presenter lays them out
	else if (three_d && flat && flat_3d == Keys::kFlat3DSideBySide)
		mode = GSStereoMode::FullSideBySide; // no presenter: the GS's own side-by-side present
	else if (three_d && flat && flat_3d == Keys::kFlat3DHalfSideBySide)
		mode = GSStereoMode::HalfSideBySide;
	gs.StereoMode = mode;
	// PSXR picture: in the headset the GS draws at the VR menu's Internal Resolution (two steps more in
	// Immersive: StereoScreen sends armsx2_upscale); Flat keeps PCSX2's own.
	if (gs_mode == Mode::Vr)
	{
		if (const std::string u = Option("armsx2_upscale"); !u.empty())
			gs.UpscaleMultiplier = static_cast<float>(std::clamp(std::atoi(u.c_str()), 1, 8));
		// Texture Filter, the same way.
		if (const std::string f = Option("armsx2_texture_filtering"); !f.empty())
			gs.TextureFiltering = f == "Nearest"        ? BiFiltering::Nearest :
			                      f == "Bilinear (PS2)" ? BiFiltering::PS2 :
			                                              BiFiltering::Forced_But_Sprite;
		if (const std::string a = Option("armsx2_anisotropic_filtering"); !a.empty())
			gs.MaxAnisotropy = static_cast<u8>(std::clamp(std::atoi(a.c_str()), 0, 16));
	}
	// The headset's and the presenter's eyes are taken in order (VKLibretro's frame says which is
	// which, the presenter swaps them itself); Swap Eyes is the GS's only without a presenter.
	gs.StereoSwapEyes = flat && swap && s_gs_mode.load() == Mode::FlatDirect;
	if (mode == GSStereoMode::Off)
		return;
	// The same numbers as the libretro core (pcsx2-libretro/Main.cpp, PSXR Wave 2).
	if (const std::string s = Option("armsx2_stereo_separation"); !s.empty())
		gs.StereoSeparation = 20.0f * std::clamp(std::atoi(s.c_str()), 0, 200) / 100.0f;
	if (const std::string c = Option("armsx2_stereo_convergence"); !c.empty())
		gs.StereoConvergence = 20.0f * std::exp2(-static_cast<float>(std::clamp(std::atoi(c.c_str()), -100, 100)) / 100.0f);
	if (const std::string h = Option("armsx2_hud_depth"); !h.empty())
		GSPsxrEyes::s_hud_depth.store(std::clamp(std::atoi(h.c_str()), -50, 50), std::memory_order_relaxed);
	if (const std::string e = Option("armsx2_dominant_eye"); !e.empty())
		gs.StereoDominantEye = e == "left" ? GSStereoDominantEye::Left :
		                       e == "right" ? GSStereoDominantEye::Right : GSStereoDominantEye::None;
}

VR::StereoScreen::CoreAccess NativeAccess()
{
	VR::StereoScreen::CoreAccess access;
	access.set = [](const std::string& key, const std::string& value) {
		if (!OptionValues().contains(key))
			return false;
		{
			std::scoped_lock lock{s_options_mutex};
			std::string& now = s_options[key];
			if (now == value)
				return true;
			now = value;
		}
		Console.WriteLn("PSXR: %s = %s", key.c_str(), value.c_str());
		ApplyNativeOption(key);
		if (!LiveImmersiveOption(key))
			PostApplySettings();
		return true;
	};
	access.values = [](const std::string& key) {
		const auto it = OptionValues().find(key);
		return it == OptionValues().end() ? std::vector<std::string>{} : it->second;
	};
	// What the PS2 said for its own options (armsx2_immersive_ok, from PSXRImmersive::AfterFrame).
	access.read_back = [](const std::string& key) {
		std::lock_guard lock(s_readback_mutex);
		const auto it = s_side.readback.find(key);
		return it == s_side.readback.end() ? std::string() : it->second;
	};
	access.set_hmd = [](bool) {};
	// Eye-Tracked Convergence: straight to the GS, no settings reload (AdjustConfig's formula from the
	// player's Convergence up, the world moved nearer below it: eye_convergence.h Geometry::Kind::Depth).
	access.set_live = [](std::optional<float> convergence) {
		const float rest = static_cast<float>(std::atoi(Option("armsx2_stereo_convergence").c_str()));
		const float c = convergence.value_or(rest);
		GSPsxrEyes::s_live_nearer.store(std::max(rest - c, 0.0f) / 100.0f, std::memory_order_relaxed);
		GSPsxrEyes::s_live_convergence.store(
			convergence ? 20.0f * std::exp2(-std::clamp(std::max(c, rest), -300.0f, 300.0f) / 100.0f) : 0.0f,
			std::memory_order_relaxed);
	};
	return access;
}

// ---- The game's pad from the headset's controllers (each vsync, the CPU thread) ----

// libretro's RetroPad ids (the shell's pad) to the DualShock 2's.
constexpr u32 kPadFromRetro[16] = {
	PadDualshock2::PAD_CROSS, PadDualshock2::PAD_SQUARE, PadDualshock2::PAD_SELECT, PadDualshock2::PAD_START,
	PadDualshock2::PAD_UP, PadDualshock2::PAD_DOWN, PadDualshock2::PAD_LEFT, PadDualshock2::PAD_RIGHT,
	PadDualshock2::PAD_CIRCLE, PadDualshock2::PAD_TRIANGLE, PadDualshock2::PAD_L1, PadDualshock2::PAD_R1,
	PadDualshock2::PAD_L2, PadDualshock2::PAD_R2, PadDualshock2::PAD_L3, PadDualshock2::PAD_R3};

std::atomic<u64> s_frames{0};
std::atomic<unsigned> s_analog_frames{0};
std::atomic<bool> s_pad_mode_locked{false}; // PSXR next-rows: the game locked pad 1's mode (each vsync)
std::atomic<bool> s_pad_digital{false}; // pad 1 is a DualShock 2 in digital mode (each vsync)
std::atomic<bool> s_fast_forward{false};
u32 s_sent_buttons = 0;
float s_sent_axes[8] = {};

void SendAxis(int i, u32 bind, float value)
{
	if (std::abs(s_sent_axes[i] - value) > 1e-4f)
	{
		s_sent_axes[i] = value;
		Pad::SetControllerState(0, bind, value);
	}
}

void VSync()
{
	s_frames++;
	s_env_frame++;
	PsxrMods::VSync(); // PSXR mods: test peeks
	// As the libretro core's retro_run: the read-back of the frame before, then the head for the
	// EE's next vsync, then this frame's foveation rings.
	PSXRImmersive::AfterFrame(NativeEnvironment);
	PSXRImmersive::BeforeFrame(NativeEnvironment);
	if (GSFoveation::FrontendCan())
		PsxrFrameCalls::AskFoveation(NativeEnvironment);
	// Flat has no frame sink: whether the game is 3D is noted each vsync instead (Flat 3D needs it).
	if (!s_vr)
		PsxrFrameCalls::NoteHas3d(NativeEnvironment);
	if (s_analog_frames > 0 && --s_analog_frames == 0)
		Pad::SetControllerState(0, PadDualshock2::PAD_ANALOG, 0.0f);
	if (const PadBase* const pad = Pad::GetPad(0))
	{
		s_pad_mode_locked.store(pad->IsAnalogLocked(), std::memory_order_relaxed);
		s_pad_digital.store(pad->GetType() == Pad::ControllerType::DualShock2 && !pad->IsAnalogLightEnabled(),
			std::memory_order_relaxed);
	}
	if (!s_shell || !s_vr)
		return;
	if (const auto stereo = Stereo())
		stereo->Poll();
	// Only what changed, so a desktop pad bound in PCSX2 still works beside the controllers.
	const VR::ShellPad pad = s_shell->Pad();
	const u32 changed = (pad.joypad ^ s_sent_buttons) & 0xFFFFu;
	for (u32 b = 0; b < 16; b++)
	{
		if (changed & (1u << b))
			Pad::SetControllerState(0, kPadFromRetro[b], (pad.joypad & (1u << b)) ? 1.0f : 0.0f);
	}
	s_sent_buttons = pad.joypad & 0xFFFFu;
	const auto axis = [](int16_t v, bool positive) {
		const float f = static_cast<float>(v) / 32767.0f;
		return std::clamp(positive ? f : -f, 0.0f, 1.0f);
	};
	SendAxis(0, PadDualshock2::PAD_L_RIGHT, axis(pad.analog[0][0], true));
	SendAxis(1, PadDualshock2::PAD_L_LEFT, axis(pad.analog[0][0], false));
	SendAxis(2, PadDualshock2::PAD_L_DOWN, axis(pad.analog[0][1], true));
	SendAxis(3, PadDualshock2::PAD_L_UP, axis(pad.analog[0][1], false));
	SendAxis(4, PadDualshock2::PAD_R_RIGHT, axis(pad.analog[1][0], true));
	SendAxis(5, PadDualshock2::PAD_R_LEFT, axis(pad.analog[1][0], false));
	SendAxis(6, PadDualshock2::PAD_R_DOWN, axis(pad.analog[1][1], true));
	SendAxis(7, PadDualshock2::PAD_R_UP, axis(pad.analog[1][1], false));
}

// ---- What the VR menu asks of PCSX2 (vr/core_control.h) ----

// A save's answer comes late (PCSX2 writes the file on its own thread): the answers of the commands
// after it wait, so the shell gets them in the order it asked.
class SaveAnswers
{
public:
	static void Begin()
	{
		std::lock_guard lock(s_mutex);
		s_saving = true;
	}
	static void Send(std::function<void()> answer)
	{
		{
			std::lock_guard lock(s_mutex);
			if (s_saving)
			{
				s_held.push_back(std::move(answer));
				return;
			}
		}
		answer();
	}
	static void End(const std::function<void()>& answer)
	{
		answer();
		for (;;)
		{
			std::vector<std::function<void()>> held;
			{
				std::lock_guard lock(s_mutex);
				held.swap(s_held);
				if (held.empty())
				{
					s_saving = false;
					return;
				}
			}
			for (const auto& h : held)
				h();
		}
	}

private:
	static inline std::mutex s_mutex;
	static inline bool s_saving = false;
	static inline std::vector<std::function<void()>> s_held;
};

// PSXR next-memory: about what a PS2 state holds while it is zipped and written (ARMSX2's states
// are about 71 MB: libretro_core.cpp LoadState)
constexpr u64 kPs2StateBytes = 72ull << 20;

struct SaveAnswer
{
	VR::CoreCommandResult result;
	VR::CoreControl::Done done;
	// PSXR next-memory: Azahar's savemem: left out of the memory watch's rules until PCSX2 lets go
	// of the state (the answer goes then)
	Common::TransientMemory::Hold hold{kPs2StateBytes};
	SaveAnswer(VR::CoreCommandResult r, VR::CoreControl::Done d) : result(std::move(r)), done(std::move(d)) {}
	SaveAnswer(const SaveAnswer&) = delete;
	SaveAnswer& operator=(const SaveAnswer&) = delete;
	~SaveAnswer()
	{
		SaveAnswers::End([this] {
			if (done)
				done(result);
		});
	}
};

class PcsxCore final : public VR::CoreControl
{
public:
	void Request(VR::CoreCommand command, const std::string& path, Done done) override
	{
		if (!VMManager::HasValidVM())
		{
			if (done)
				done({command, false, "no game runs"});
			return;
		}
		Host::RunOnCPUThread([command, path, done = std::move(done)]() {
			VR::CoreCommandResult r{command, true, path};
			switch (command)
			{
				case VR::CoreCommand::Pause:
					VMManager::SetPaused(true);
					break;
				case VR::CoreCommand::Resume:
					VMManager::SetPaused(false);
					break;
				case VR::CoreCommand::Reset:
					VMManager::Reset();
					break;
				case VR::CoreCommand::SaveState:
				{
					// The state is taken here, then zipped and written on PCSX2's own thread (it took the
					// game 0.3 s). The answer goes out when PCSX2 lets go of the callback: the file is
					// there then, or the callback was told why not.
					VMManager::WaitForSaveStateFlush(); // one at a time: two could write the same file
					SaveAnswers::Begin();
					auto answer = std::make_shared<SaveAnswer>(r, done);
					VMManager::SaveState(path.c_str(), true, false, [answer](const std::string& error) {
						answer->result.ok = false;
						answer->result.detail = error;
					});
					return;
				}
				case VR::CoreCommand::LoadState:
				{
					VMManager::WaitForSaveStateFlush();
					Error error;
					r.ok = VMManager::LoadState(path.c_str(), &error);
					if (!r.ok)
						r.detail = error.GetDescription();
					break;
				}
				case VR::CoreCommand::Unload:
					VMManager::WaitForSaveStateFlush();
					OnQtThread([] { g_emu_thread->shutdownVM(false); });
					break;
				case VR::CoreCommand::Screenshot:
					r.ok = GSQueueSnapshot(path);
					break;
				case VR::CoreCommand::Thumbnail: // PSXR next-controls: the GS writes it later, both eyes in 3D
					r.ok = GSQueueSnapshot(path);
					r.views = EmuConfig.GS.StereoMode != GSStereoMode::Off ? 2 : 1;
					break;
				case VR::CoreCommand::Analog:
				{
					// PSXR next-rows: a game can lock the pad's mode (config command 0x44): the
					// press then changes nothing, so say so.
					const PadBase* const pad = Pad::GetPad(0);
					if (pad && pad->IsAnalogLocked())
					{
						r.ok = false;
						r.detail = std::string("the game holds the controller in ") +
						           (pad->IsAnalogLightEnabled() ? "analog" : "digital") + " mode";
						break;
					}
					r.detail = std::string("analog light was ") +
					           (pad && pad->IsAnalogLightEnabled() ? "on" : "off");
					Pad::SetControllerState(0, PadDualshock2::PAD_ANALOG, 1.0f);
					s_analog_frames = 6;
					break;
				}
				case VR::CoreCommand::ChangeDisc:
				case VR::CoreCommand::FrameAdvance:
					r.ok = false; // PCSX2's own menu and hotkey
					break;
			}
			if (done)
				SaveAnswers::Send([done, r] { done(r); });
		});
	}
	bool Running() const override { return VMManager::HasValidVM(); }
	bool Paused() const override { return VMManager::GetState() == VMState::Paused; }
	const char* Console() const override { return "PS2"; }
	uint64_t Frames() const override { return s_frames; }
	void SetFastForward(bool on) override
	{
		s_fast_forward = on;
		const int speed = s_ff_speed.load();
		// PSXR next-rows: Fast Forward Audio (VR/fast_forward_audio, the game's own value else the
		// global one) through PCSX2's own sound (SPU2): Muted is the fast-forward volume at 0;
		// Normal Pitch stretches the sound to the game's speed (time stretch, PCSX2's default);
		// Normal Speed plays it as it comes, without stretching; Sped Up has no resampler in SPU2
		// and plays as Normal Pitch. Off again: PCSX2's own values back.
		VR::SettingsStore* store = PsxrDesktop::Store();
		// s_game: the running PS2 game's serial, its per-game key
		const std::string audio = VR::StringFor(*store, s_game, VR::Keys::kFastForwardAudio, VR::Keys::kFastForwardAudioDefault);
		Host::RunOnCPUThread([this, on, speed, audio] {
			const Pcsx2Config old = EmuConfig;
			if (on && !m_ff_saved)
			{
				m_ff_saved = true;
				m_ff_volume = EmuConfig.SPU2.FastForwardVolume;
				m_ff_sync = EmuConfig.SPU2.SyncMode;
				m_ff_turbo = EmuConfig.EmulationSpeed.TurboScalar;
			}
			if (on)
			{
				EmuConfig.SPU2.FastForwardVolume = audio == "muted" ? 0 : EmuConfig.SPU2.StandardVolume;
				EmuConfig.SPU2.SyncMode = audio == "normal_speed" ? Pcsx2Config::SPU2Options::SPU2SyncMode::Disabled :
				                                                    Pcsx2Config::SPU2Options::SPU2SyncMode::TimeStretch;
				EmuConfig.EmulationSpeed.TurboScalar = speed / 100.0f;
			}
			else if (m_ff_saved)
			{
				m_ff_saved = false;
				EmuConfig.SPU2.FastForwardVolume = m_ff_volume;
				EmuConfig.SPU2.SyncMode = m_ff_sync;
				EmuConfig.EmulationSpeed.TurboScalar = m_ff_turbo;
			}
			SPU2::CheckForConfigChanges(old);
			VMManager::SetLimiterMode(on ? LimiterModeType::Turbo : LimiterModeType::Nominal);
			PSXR::Libretro::Log("PSXR: fast forward %s at %.0f%%, sound %s (volume %u, time stretch %s), frame %llu", on ? "on" : "off",
				EmuConfig.EmulationSpeed.TurboScalar * 100.0f, on ? audio.c_str() : "as set", EmuConfig.SPU2.FastForwardVolume,
				EmuConfig.SPU2.IsTimeStretchEnabled() ? "on" : "off", static_cast<unsigned long long>(s_frames));
		});
	}
	bool m_ff_saved = false; // the CPU thread's
	u32 m_ff_volume = 0;
	Pcsx2Config::SPU2Options::SPU2SyncMode m_ff_sync = Pcsx2Config::SPU2Options::DEFAULT_SYNC_MODE;
	float m_ff_turbo = 2.0f;
	bool FastForward() const override { return s_fast_forward; }
	void SetFastForwardSpeed(int percent) override { s_ff_speed = std::clamp(percent, 100, 1000); }
	// PSXR next-rows: the Stats tab. App FPS, Speed, Frame Time and its peak are PCSX2's own (the
	// game's pictures, percent of full speed, the time from one vsync to the next as Azahar's is
	// from one vblank to the next); Slow Frames are the game's pictures later than 125% of its own
	// picture time (OnGsFrame).
	bool PadModeLocked() const override { return s_pad_mode_locked.load(std::memory_order_relaxed); }
	bool PadDigital() const override { return s_pad_digital.load(std::memory_order_relaxed); }

	VR::GameSecond LastSecond() const override
	{
		VR::GameSecond g = meter.Last();
		if (g.valid)
		{
			g.fps = PerformanceMetrics::GetInternalFPS();
			g.speed = PerformanceMetrics::GetSpeed() / 100.0;
			g.frame_ms = PerformanceMetrics::GetAverageFrameTime();
			g.frame_peak_ms = PerformanceMetrics::GetMaximumFrameTime();
		}
		return g;
	}
	VR::GameSecondMeter meter; // the GS thread
	std::atomic<int> s_ff_speed{200};
};
PcsxCore s_core;

// ---- The GS's frames to the headset (the GS thread) ----

std::atomic<u64> s_picture{0};
bool s_stopped = true; // GS thread
u64 s_xr_core = 0; // GS thread: what CoreStarting gave this game

void OnGsFrame(const VKLibretro::Frame& f, void*)
{
	VR::Runtime* xr = s_xr_frames.load();
	VR::Flat::FlatPresenter* flat = s_flat_frames.load();
	if (!xr && !flat)
		return;
	if (f.image == VK_NULL_HANDLE)
	{
		// The device goes (another mode, or the game stops): the headset's screen or the
		// presenter lets go of its images first.
		if (!s_stopped)
		{
			if (xr)
				xr->CoreStopped(s_xr_core);
			if (flat)
				flat->CoreStopped();
			s_stopped = true;
			s_core.meter.Clear();
		}
		return;
	}
	if (s_stopped)
	{
		if (xr)
			s_xr_core = xr->CoreStarting();
		s_stopped = false;
	}
	// What the PS2 tells a frontend about the frame (its views, Immersive's poses, its depth), then
	// the frame from it, the same way psxr-vrhost makes one for the libretro core: for the headset,
	// or for the Flat presenter (the same passes, into the window).
	PsxrFrameCalls::Present(NativeEnvironment, f);
	VR::CoreFrame c;
	c.color.image = f.image;
	c.color.view = f.view;
	c.color.format = f.format;
	c.color.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	c.color.width = f.width;
	c.color.height = f.height;
	c.aspect = f.height ? static_cast<float>(f.width) / static_cast<float>(f.height) : 4.0f / 3.0f; // the canvas, 1:1
	c.picture = ++s_picture;
	GSPsxrEyes::s_head.store(xr && Option("armsx2_window_parallax") == "enabled" ? VR::WindowParallax::Now() : 0.0f,
		std::memory_order_relaxed);
	{ // PSXR next-rows: Stats. The game's picture rate: the vsync rate over a whole number of vsyncs.
		const float vsync = VMManager::GetFrameRate(), fps = PerformanceMetrics::GetInternalFPS();
		const float per = fps > 1.0f ? std::max(1.0f, std::round(vsync / fps)) : 1.0f;
		s_core.meter.Frame(true, vsync / per);
		// Dynamic Resolution: a frame is a vsync (PCSX2's count), a picture each present (PCSX2
		// skips the duplicate ones), its GPU time PCSX2's own timestamps around its command buffers
		// since the present before (GSDeviceVK's GPU timing).
		static uint s_last_vsync = 0;
		const uint vsyncs_now = std::atomic_ref<uint>(g_FrameCount).load(std::memory_order_relaxed);
		uint vsyncs = vsyncs_now - s_last_vsync;
		s_last_vsync = vsyncs_now;
		if (vsyncs == 0 || vsyncs > 8) // the first present, or a jump (a state loaded)
			vsyncs = 1;
		for (uint i = 1; i < vsyncs; i++)
			VR::DynamicRes::NoteGameFrame(false);
		VR::DynamicRes::NoteGameFrame(true);
		if (VR::DynamicRes::Timing() && PerformanceMetrics::HasGPUTimer())
			VR::DynamicRes::NoteGameGpu(PerformanceMetrics::GetLastGPUTime());
	}
	{
		std::lock_guard lock(s_env_mutex);
		PSXR::Libretro::BuildVrFrame(s_side, f.width, f.height, c.aspect, xr, &c);
	}
	c.color.scale = c.right.scale = PSXR::VR::Post::NativeScale("PS2", c.eye_rect[0].width, c.eye_rect[0].height);
	if (!xr)
	{
		flat->Present(c);
		return;
	}
	if (s_core.FastForward() && xr->FrameInFlight())
		return;
	if (!xr->WantsFrames())
		return;
	xr->SubmitFrame(c);
}

// The window pcsx2-qt made for the game (the GS thread, VKLibretro::NoteHostWindow): the Flat
// presenter draws into it.
void OnHostWindow(const WindowInfo& wi)
{
	VR::Flat::FlatPresenter* flat = s_flat_frames.load();
	if (!flat)
		flat = s_flat.get();
	if (!flat)
		return;
	VR::Flat::Window w;
	if (wi.type == WindowInfo::Type::X11)
		w.type = VR::Flat::Window::Type::Xlib;
	else if (wi.type == WindowInfo::Type::Wayland)
		w.type = VR::Flat::Window::Type::Wayland;
	w.display = wi.display_connection;
	w.window = wi.window_handle;
	w.width = wi.surface_width;
	w.height = wi.surface_height;
	flat->SetWindow(w);
}

// ---- The XR session and the shared device ----

struct QueueIface
{
	retro_hw_render_interface_vulkan iface{};
} s_queue_iface;

VkDevice SharedDeviceForGs(VkPhysicalDevice gpu, void*, const VkDeviceCreateInfo* ci)
{
	const unsigned mismatches = PSXR::Libretro::CheckRequest(gpu, ci);
	Console.WriteLn("PSXR: the GS gets the headset's device (%u mismatches)", mismatches);
	return PSXR::Libretro::s_vk.device;
}

void ShowToast(const std::string& text)
{
	// In the headset while VR runs, else PCSX2's OSD in the window.
	if (s_vr && s_shell)
		s_shell->ShowToast(text);
	else
		Host::AddKeyedOSDMessage("PSXRToast", text, Host::OSD_QUICK_DURATION);
}

// Makes the XR session and the device it wants (Qt thread). False: no runtime or no headset.
bool StartXr()
{
	if (s_xr)
		return true;
	VR::ShellOptions so;
	so.settings = s_store;
	so.screenshots_dir = EmuFolders::Snapshots;
	so.placement_dir = EmuFolders::DataRoot; // PSXR display: Azahar's screen-placement.txt
	so.switch_to_flat = [] { OnQtThread([] { PsxrDesktop::SetFlat(true); }); };
	// PSXR qt-cores: Play on the Games tab starts the game as the list does (any console).
	so.play = [](const std::string& path, const std::string& console) {
		OnQtThread([path, console] { PsxrCoreHost::PlayFromMenu(path, console); });
	};
	// PSXR display: PSXR's window in the in-game menu (Azahar's SetInGameMenu, the window's tile).
	so.menu_open_changed = [](bool open) { OnQtThread([open] { PsxrWindow::SetMenuOpen(open); }); };
	so.show_window = [] { OnQtThread([] { PsxrWindow::ShowInMenu(); }); };
	so.show_about = [] { OnQtThread([] { PsxrWindow::ShowAbout(); }); }; // PSXR next-picture
	so.show_settings = [] { OnQtThread([] { PsxrWindow::ShowSettings(); }); };
	// PSXR next-files: Add Folder and Use My Own Image: Qt's dialogs in PSXR's Window (Azahar's).
	so.add_game_folder = [] { OnQtThread([] { PsxrWindow::AddGameFolder(); }); };
	so.own_image = [](const std::string& path) { OnQtThread([path] { PsxrWindow::UseOwnImage(path); }); };
	s_shell = std::make_unique<VR::VrShell>(so);
	// The Games tab's list from the same folders (psxr-vrhost's GameLibrary).
	s_library = std::make_unique<VR::Games::GameLibrary>(*s_store, PsxrMods::Covers(*s_store, [](FrameXr::Menu::GamesList list) {
		if (VR::VrShell* shell = s_shell.get())
			shell->SetGames(std::move(list));
	}));
	s_library->Start();
	VR::RuntimeOptions xo;
	xo.app_name = "PSXR";
	xo.settings = s_store;
	xo.hooks = s_shell.get();
	xo.user_dir = EmuFolders::DataRoot + "/"; // PSXR next-rows: Dynamic Resolution's levels
	// PSXR next-visuals: Show Controllers' models, made from the player's SteamVR on first use.
	xo.models_dir = Path::Combine(EmuFolders::DataRoot, "frame-models");
	s_xr = std::make_unique<VR::Runtime>(xo);
	PSXR::Libretro::FrontendOptions fo;
	PsxrVrHost::FillFrontendOptions(&fo);
	const bool instance = s_xr->CreateInstance();
	if (!instance || !PSXR::Libretro::StartVulkan(fo, s_xr.get()))
	{
		Console.Error("PSXR: no OpenXR runtime or headset; Flat");
		if (instance)
			PSXR::Libretro::StopVulkan(s_xr); // the bridge made what there is
		s_library.reset();
		PsxrMods::StopCovers();
		s_xr.reset();
		s_shell.reset();
		s_available = false;
		return false;
	}
	s_available = true;
	s_xr->SetCoreFps(59.94);
	// The GS takes the instance, the GPU and the device the runtime made (VKLibretro), and locks
	// the shared queue as the XR thread does.
	s_queue_iface.iface.handle = &PSXR::Libretro::s_vk;
	s_queue_iface.iface.lock_queue = [](void*) { PSXR::Libretro::s_vk.queue_lock->Lock(); };
	s_queue_iface.iface.unlock_queue = [](void*) { PSXR::Libretro::s_vk.queue_lock->Unlock(); };
	return true;
}

void StopXr()
{
	if (!s_xr)
		return;
	s_library.reset(); // its scan thread publishes to the shell
	PsxrMods::StopCovers(); // and the covers' thread
	s_shell->SetCore(nullptr, {});
	s_xr->RequestExit();
	s_xr->WaitEnded(5000);
	PSXR::Libretro::StopVulkan(s_xr);
	s_shell.reset();
	// With PSXR_VK_VALIDATE: what the validation layer said (the test runs' check).
	unsigned errors = 0, warnings = 0;
	for (const auto& [tag, n] : PSXR::Libretro::ValidationErrors())
		errors += n;
	for (const auto& [tag, n] : PSXR::Libretro::ValidationWarnings())
		warnings += n;
	Console.WriteLn("PSXR: validation errors %u, warnings %u", errors, warnings);
}

// Flat presented: a device of the presenter's (the window system's surface on its instance, no
// headset), as pcsx2-qt's PS1/PSP slot makes one (PsxrCoreHost). The Qt thread.
bool StartFlatDevice()
{
	if (s_flat)
		return true;
	PSXR::Libretro::FrontendOptions fo;
	PsxrVrHost::FillFrontendOptions(&fo);
	for (const char* e : VR::Flat::InstanceExtensions())
		fo.instance_extensions.push_back(e);
	if (!PSXR::Libretro::StartVulkan(fo, nullptr))
	{
		std::unique_ptr<VR::Runtime> none;
		PSXR::Libretro::StopVulkan(none);
		return false;
	}
	const auto& vk = PSXR::Libretro::s_vk;
	s_flat = std::make_unique<VR::Flat::FlatPresenter>();
	if (!s_flat->Init(vk.GetInstanceProcAddr, vk.instance, vk.gpu, vk.device, vk.queue_family, vk.queue, vk.queue_lock,
			s_store))
	{
		s_flat.reset();
		std::unique_ptr<VR::Runtime> none;
		PSXR::Libretro::StopVulkan(none);
		return false;
	}
	s_flat->SetGame(s_game);
	s_queue_iface.iface.handle = &PSXR::Libretro::s_vk;
	s_queue_iface.iface.lock_queue = [](void*) { PSXR::Libretro::s_vk.queue_lock->Lock(); };
	s_queue_iface.iface.unlock_queue = [](void*) { PSXR::Libretro::s_vk.queue_lock->Unlock(); };
	Console.WriteLn("PSXR: Flat presenter on its own device");
	return true;
}

void StopFlatDevice()
{
	if (!s_flat)
		return;
	s_flat_frames = nullptr;
	s_flat->Shutdown();
	s_flat.reset();
	std::unique_ptr<VR::Runtime> none;
	PSXR::Libretro::StopVulkan(none);
	unsigned errors = 0;
	for (const auto& [tag, n] : PSXR::Libretro::ValidationErrors())
		errors += n;
	Console.WriteLn("PSXR: Flat presenter's device gone (validation errors %u)", errors);
}

// VKLibretro's say: the GS on the headset's device, or its own (the GS thread, between devices).
void SetGsOn(Mode m)
{
	s_gs_mode = m;
	if (m != Mode::FlatDirect)
	{
		VKLibretro::Init = {};
		VKLibretro::Init.instance = PSXR::Libretro::s_vk.instance;
		VKLibretro::Init.gpu = PSXR::Libretro::s_vk.gpu;
		VKLibretro::Init.create_device_wrapper = SharedDeviceForGs;
		VKLibretro::SetHWRenderInterface(&s_queue_iface.iface);
		VKLibretro::SetPacing(false);
		VKLibretro::Active = true;
		s_xr_frames = m == Mode::Vr ? s_xr.get() : nullptr;
		s_flat_frames = m == Mode::FlatPresented ? s_flat.get() : nullptr;
		SetHmd(m == Mode::Vr);
		// Foveated Rendering: asked before the GS makes its device, as the libretro core does at load.
		GSFoveation::SetFrontendCan(m == Mode::Vr && PsxrFrameCalls::AskFoveation(NativeEnvironment));
	}
	else
	{
		SetHmd(false);
		GSFoveation::SetFrontendCan(false);
		VKLibretro::Active = false;
		VKLibretro::Init = {};
		VKLibretro::SetHWRenderInterface(nullptr);
		s_xr_frames = nullptr;
		s_flat_frames = nullptr;
	}
}

void AttachGame()
{
	// The running game's 3D and the menu's game (Qt thread).
	SetStereo(nullptr);
	// With no game (the BIOS, between games) the global values: the BIOS's towers are 3D too.
	if (s_store)
	{
		auto stereo = std::make_shared<VR::StereoScreen>(*s_store, s_game, "PS2");
		if (s_xr)
			stereo->SetMaxShift([] { VR::Runtime* xr = s_xr_frames.load(); return xr ? xr->MaxShift() : 1.0f; });
		// Z-Buffer 3D: the headset's pass makes the eyes from the PS2's depth (as psxr-vrhost).
		stereo->SetZBufferSink([](const VR::ZBufferSettings& z) {
			if (VR::Runtime* xr = s_xr_frames.load())
				xr->SetZBuffer(z);
			if (VR::Flat::FlatPresenter* flat = s_flat_frames.load())
				flat->SetZBuffer(z);
		});
		stereo->Attach(NativeAccess());
		if (s_xr)
			stereo->AttachDynamicResolution(); // PSXR next-rows: through armsx2_upscale (AdjustConfig)
		SetStereo(std::move(stereo));
	}
	if (s_shell)
	{
		s_shell->SetStereoToggle([] { PsxrVrHost::ToggleImmersiveMode(); });
		s_shell->SetThreeDCaps([] {
			const auto stereo = Stereo();
			return stereo ? stereo->Caps() : VR::ThreeDCaps{};
		});
		VR::ShellGame g;
		g.key = s_game;
		g.title = s_game.empty() ? std::string() : VMManager::GetTitle(true);
		g.states_dir = EmuFolders::Savestates;
		s_shell->SetCore(s_game.empty() ? nullptr : &s_core, g);
	}
	PsxrMods::GameChanged(s_game); // PSXR mods: the PS2 game's Mods tab
	if (s_xr)
		s_xr->SetGame(s_game);
	if (s_flat)
		s_flat->SetGame(s_game);
}

// The driver's option for the games it helps (vr/direct_drawing.h); nothing without psxr.sh's variable.
static void DrawDirectly(const std::string& serial)
{
	namespace DD = VR::DirectDrawing;
	const char* file = std::getenv(DD::kFileVariable);
	if (!file || !*file)
		return;
	static bool s_on = false;
	const bool on = DD::HelpsGame(serial);
	if (on == s_on)
		return;
	if (!DD::Write(file, serial))
	{
		VR_LOG_WARNING("direct drawing: the driver's file can't be written");
		return;
	}
	s_on = on;
	VR_LOG_INFO("direct drawing: %s", on ? "asked for (this game)" : "back to the driver's own choice");
}

// Where the picture should go now: the headset, or Flat; Flat goes through the presenter while
// Flat 3D is on or a pass runs (Super Resolution, a Shader: the game's own values or the global),
// and where the window's own device would hold the app (PsxrCoreHost::WindowHolds).
Mode WantedMode()
{
	if (!PsxrDesktop::IsFlat())
		return Mode::Vr;
	if (s_flat_failed || !s_store)
		return Mode::FlatDirect;
	const PSXR::VR::UI::SettingValues v = PSXR::VR::UI::ReadSettings(*s_store, s_game);
	const auto value = [&v](PSXR::VR::UI::SettingId id) {
		const auto i = static_cast<std::size_t>(id);
		return v.own.test(i) ? v.game[i] : v.global[i];
	};
	const bool passes = value(PSXR::VR::UI::SettingId::SuperResolution) != 0.0 ||
	                    value(PSXR::VR::UI::SettingId::Shader) != 0.0;
	const bool presented = s_flat_3d != Keys::kFlat3DOff || passes || PsxrCoreHost::WindowHolds();
	return presented ? Mode::FlatPresented : Mode::FlatDirect;
}

const char* ModeName(Mode m)
{
	return m == Mode::Vr ? "VR" : m == Mode::FlatPresented ? "Flat (presented)" : "Flat";
}

void Follow();

// The GS to `m` (a new device for the running game, its state kept), then `then` (the Qt thread).
// `between`: only until the next device is there, so without the window: a swapchain made and
// destroyed for it held the driver (NVIDIA, X11) for half a minute with the picture frozen.
void SwitchGs(Mode m, std::function<void()> then, bool between = false)
{
	s_vr = m == Mode::Vr;
	s_no_window = between && MTGS::IsOpen();
	if (MTGS::IsOpen())
	{
		s_switching = true;
		s_gs_mode = m; // the stereo rendering the new device starts with
		auto done = [then = std::move(then)]() mutable {
			OnQtThread([then = std::move(then)] {
				s_switching = false;
				then();
				Follow(); // a change while switching
			});
		};
		// By way of the CPU thread: the GS's ring has one writer (MTGS::RunOnGSThread's comment). Put
		// there from the Qt thread, the switch or a packet of the game's was lost now and then.
		Host::RunOnCPUThread([m, done = std::move(done)]() mutable {
			if (!MTGS::IsOpen()) // the game stopped meanwhile
			{
				SetGsOn(m);
				done();
				return;
			}
			MTGS::RunOnGSThread([m, done = std::move(done)]() mutable {
				// The old device goes first (its frames leave the headset or the presenter:
				// NotifyClosing), then the new one is made the other way.
				const bool ok = GSSwitchDevice([m] { SetGsOn(m); });
				Console.WriteLn("PSXR: GS for %s (%s)", ModeName(m), ok ? "ok" : "failed");
				done();
			});
		});
		PostApplySettings();
	}
	else
	{
		SetGsOn(m);
		then();
		OnQtThread(Follow); // the next step, if any
	}
}

// VR or Flat as the store says (Qt thread). From one shared device to another the GS goes by its
// own device first (the headset's session or the presenter's device goes in between).
void Follow()
{
	// PSXR qt-cores: a PS1 or PSP game moves over to the other device itself.
	if (PsxrCoreHost::Running())
	{
		PsxrCoreHost::FollowFlat();
		return;
	}
	if (s_switching)
		return;
	const Mode want = WantedMode();
	if (want == s_mode && !s_no_window)
		return;
	if (s_mode != Mode::FlatDirect)
	{
		const Mode old = s_mode;
		if (old == Mode::Vr && s_shell)
			s_shell->CloseMenu(); // the other mode's dialogs: the VR menu
		Console.WriteLn("PSXR: leaving %s", ModeName(old));
		SwitchGs(Mode::FlatDirect, [old] {
			s_mode = Mode::FlatDirect;
			if (old == Mode::Vr)
				StopXr();
			else
				StopFlatDevice();
			AttachGame();
		}, want != Mode::FlatDirect);
		return;
	}
	if (want == Mode::Vr)
	{
		if (!StartXr())
		{
			Host::AddKeyedOSDMessage("PSXRFlat", "VR needs an OpenXR runtime and a headset: Flat.", Host::OSD_INFO_DURATION); // draft
			PsxrDesktop::FallBackToFlat(); // this session only: the next start tries VR again
			if (s_no_window)
				OnQtThread(Follow); // the window again
			return;
		}
		// The other mode's dialogs: the window's modal questions (the settings window stays: its
		// Flat box may be what switched).
		while (QWidget* modal = QApplication::activeModalWidget())
		{
			Console.WriteLn("PSXR: VR closes %s", modal->metaObject()->className());
			modal->close();
			if (QApplication::activeModalWidget() == modal)
				break;
		}
	}
	else if (want == Mode::FlatPresented && !StartFlatDevice())
	{
		Console.Error("PSXR: no Flat presenter: Flat 3D and the passes use the GS's own present");
		s_flat_failed = true;
		PostApplySettings();
		if (s_no_window)
			OnQtThread(Follow); // the window again
		return;
	}
	Console.WriteLn("PSXR: %s", ModeName(want));
	AttachGame();
	SwitchGs(want, [want] { s_mode = want; });
}
} // namespace

namespace PsxrVrHost
{
	void Initialize(PSXR::VR::SettingsStore& store)
	{
		s_store = &store;
		// psxr-vrhost's folders (host/main.cpp), in PCSX2's data folder: Custom Shader's files, the
		// player's own (saves/shaders) first, then the set that ships next to the program; Import
		// Lossless.dll copies into saves/lsfg.
		const std::string saves = Path::Combine(EmuFolders::DataRoot, "saves");
		PSXR::VR::Post::SetShaderFolders({Path::Combine(saves, "shaders"), Path::Combine(EmuFolders::AppRoot, "shaders")});
		PSXR::VR::FrameGen::SetUserFolder(saves);
		PsxrHooks::AdjustConfig = AdjustConfig;
		PsxrHooks::VSync = VSync;
		PsxrHooks::StateLoaded = [] { PSXRImmersive::OnStateLoaded(); };
		VKLibretro::SetFrameSink(OnGsFrame, nullptr);
		s_flat_subscription = store.Subscribe(Keys::kFlat, [](const std::string&, const PSXR::VR::SettingValue&) {
			OnQtThread(Follow);
		});
		const auto read_flat_3d = [] {
			s_flat_3d = static_cast<int>(s_store->GetInt(Keys::kFlat3D, Keys::kFlat3DDefault));
			s_swap_eyes = s_store->GetBool(Keys::kFlatSwapEyes, Keys::kFlatSwapEyesDefault);
		};
		read_flat_3d();
		for (const char* key : {Keys::kFlat3D, Keys::kFlatSwapEyes})
		{
			s_apply_subscriptions.push_back(store.Subscribe(key, [read_flat_3d](const std::string&, const PSXR::VR::SettingValue&) {
				read_flat_3d();
				PostApplySettings();
				OnQtThread(Follow); // Flat 3D on or off: the presenter or the GS's own present
			}));
		}
		// Super Resolution and Shader (global or a game's own): Flat needs the presenter for them.
		s_apply_subscriptions.push_back(store.Subscribe({}, [](const std::string& key, const PSXR::VR::SettingValue&) {
			const auto ends = [&key](const char* tail) {
				const size_t n = std::strlen(tail);
				return key.size() >= n && key.compare(key.size() - n, n, tail) == 0;
			};
			if (ends(Keys::kSuperResolution) || ends(Keys::kShader))
				OnQtThread(Follow);
		}));
		VKLibretro::SetHostWindowSink(OnHostWindow);
		Follow(); // before any game starts: the GS opens the right way the first time
		if (!s_vr)
			AttachGame(); // Flat from the start: the 3D for Flat 3D (Follow attached it for VR)
	}

	bool Switching()
	{
		return s_switching;
	}

	bool NoWindow()
	{
		return s_no_window;
	}

	void Shutdown()
	{
		if (!s_store)
			return;
		s_store->Unsubscribe(s_flat_subscription);
		for (int id : s_apply_subscriptions)
			s_store->Unsubscribe(id);
		s_apply_subscriptions.clear();
		SetStereo(nullptr);
		VKLibretro::SetFrameSink(nullptr, nullptr);
		PsxrHooks::AdjustConfig = nullptr;
		PsxrHooks::VSync = nullptr;
		PsxrHooks::StateLoaded = nullptr;
		VKLibretro::SetHostWindowSink(nullptr);
		SetGsOn(Mode::FlatDirect);
		s_xr_frames = nullptr;
		s_vr = false;
		s_mode = Mode::FlatDirect;
		StopXr();
		StopFlatDevice();
		s_store = nullptr;
	}

	void RescanGames()
	{
		if (s_library)
			s_library->Rescan();
	}

	void FollowFlat()
	{
		OnQtThread(Follow);
	}

	bool Available()
	{
		return s_available;
	}

	bool Active()
	{
		return s_vr;
	}

	bool GameRunning()
	{
		return !s_game.empty() || PsxrCoreHost::Running();
	}

	PSXR::VR::UI::SettingState MenuContext()
	{
		PSXR::VR::UI::SettingState state;
		state.console = PSXR::VR::UI::Console::PS2;
		state.cpu_narrowed = Common::CpuAffinity::Narrowed(); // PSXR next-picture
		state.passthrough_ok = PSXR::VR::PassthroughOffered(); // the last headset session's
		state.gaze_available = PSXR::VR::EyeConvergence::Offered();
		if (const std::string console = PsxrCoreHost::Console(); !console.empty())
		{
			// PSXR qt-cores: the PS1 or PSP game of the second slot.
			state.console = console == "PSP" ? PSXR::VR::UI::Console::PSP : PSXR::VR::UI::Console::PS1;
			if (PSXR::VR::StereoScreen* stereo = PsxrCoreHost::Stereo())
				state.three_d = stereo->Caps();
			const auto layers = PSXR::VR::Diorama::CurrentCoreState(); // as vr_shell.cpp: which rows are the game's
			state.layers_ok = layers == PSXR::VR::Diorama::CoreLayersState::Is2D;
			state.game_3d = layers == PSXR::VR::Diorama::CoreLayersState::Has3D;
			return state;
		}
		if (const auto stereo = Stereo())
			state.three_d = stereo->Caps();
		return state;
	}

	void ToggleImmersiveMode()
	{
		// The game's own value, as the headset's chord (StereoScreen::Toggle); a PS1 or PSP game's
		// in the second slot (PSXR qt-cores).
		PSXR::VR::StereoScreen* core_stereo = PsxrCoreHost::Running() ? PsxrCoreHost::Stereo() : nullptr;
		const auto native_stereo = PsxrCoreHost::Running() ? nullptr : Stereo();
		if (PSXR::VR::StereoScreen* stereo = core_stereo ? core_stereo : native_stereo.get())
		{
			switch (stereo->Toggle())
			{
				case PSXR::VR::StereoScreen::Result::On:
					ShowToast("Immersive Mode: On");
					return;
				case PSXR::VR::StereoScreen::Result::Off:
					ShowToast("Immersive Mode: Off");
					return;
				case PSXR::VR::StereoScreen::Result::NoStereo:
					ShowToast(PSXR::VR::UI::ExplainLock(PSXR::VR::UI::Lock::NoImmersive));
					return;
				case PSXR::VR::StereoScreen::Result::NoCore:
					break;
			}
		}
		std::string game;
		if (VMManager::HasValidVM())
			game = VMManager::GetDiscSerial();
		if (!s_store || game.empty())
			return; // Immersive Mode is a game's own: nothing to switch without one
		const PSXR::VR::UI::SettingValues v = PSXR::VR::UI::ReadSettings(*s_store, game);
		const auto i = static_cast<std::size_t>(PSXR::VR::UI::SettingId::ImmersiveMode);
		const bool on = (game.empty() ? v.global[i] : v.game[i]) == 0.0;
		PSXR::VR::UI::WriteSetting(*s_store, PSXR::VR::UI::SettingId::ImmersiveMode, on ? 1.0 : 0.0,
			game.empty() ? PSXR::VR::UI::Scope::Global : PSXR::VR::UI::Scope::PerGame, game);
		ShowToast(on ? "Immersive Mode: On" : "Immersive Mode: Off");
	}

	bool TestPress(const std::string& button)
	{
		static const std::map<std::string, u32> names = {{"cross", PadDualshock2::PAD_CROSS},
			{"circle", PadDualshock2::PAD_CIRCLE}, {"square", PadDualshock2::PAD_SQUARE},
			{"triangle", PadDualshock2::PAD_TRIANGLE}, {"start", PadDualshock2::PAD_START},
			{"select", PadDualshock2::PAD_SELECT}, {"up", PadDualshock2::PAD_UP}, {"down", PadDualshock2::PAD_DOWN},
			{"left", PadDualshock2::PAD_LEFT}, {"right", PadDualshock2::PAD_RIGHT}};
		const auto it = names.find(button);
		if (it == names.end())
			return false;
		const u32 bind = it->second;
		if (PsxrCoreHost::Running())
		{
			// PSXR qt-cores: controller 1 as PCSX2's bindings set it; the PS1 or PSP core reads it.
			Pad::SetControllerState(0, bind, 1.0f);
			QTimer::singleShot(150, qApp, [bind] { Pad::SetControllerState(0, bind, 0.0f); });
			return Pad::GetPad(0) != nullptr;
		}
		if (!VMManager::HasValidVM())
			return false;
		Host::RunOnCPUThread([bind] { Pad::SetControllerState(0, bind, 1.0f); });
		QTimer::singleShot(150, qApp, [bind] { Host::RunOnCPUThread([bind] { Pad::SetControllerState(0, bind, 0.0f); }); });
		return true;
	}

	void FillFrontendOptions(PSXR::Libretro::FrontendOptions* fo)
	{
		// psxr-vrhost's layout (steam-frame/psxr.sh: system/, saves/) in PCSX2's data folder: the
		// PS1 and PSP cores' BIOS and resources apart from PCSX2's bios/ (DuckStation takes a PS2
		// BIOS for a PS1 one when it finds it), their memory cards and saves in saves/.
		PsxrMods::Init(); // PSXR mods: before a PS1 or PSP game's first start
		fo->system_dir = Path::Combine(EmuFolders::DataRoot, "system");
		fo->save_dir = Path::Combine(EmuFolders::DataRoot, "saves");
		// The PC packages have PPSSPP's files beside the program (scripts/pcvr); the Frame's install links them in.
		if (const std::string own = Path::Combine(EmuFolders::AppRoot, "system");
			!FileSystem::FileExists(Path::Combine(fo->system_dir, "PPSSPP/compat.ini").c_str()) &&
			FileSystem::FileExists(Path::Combine(own, "PPSSPP/compat.ini").c_str()))
			fo->psp_system_dir = own;
		FileSystem::EnsureDirectoryExists(fo->system_dir.c_str(), false);
		FileSystem::EnsureDirectoryExists(fo->save_dir.c_str(), false);
		fo->validate = std::getenv("PSXR_VK_VALIDATE") != nullptr;
		fo->max_api = VK_API_VERSION_1_2;
	}

	bool StartXrForCore()
	{
		// The PS2's Flat presenter device goes first: one Vulkan frontend in the process.
		if (!MTGS::IsOpen() && s_mode == Mode::FlatPresented)
		{
			SetGsOn(Mode::FlatDirect);
			StopFlatDevice();
			s_mode = Mode::FlatDirect;
		}
		if (!StartXr())
			return false;
		// As Follow's VR: the GS takes the headset's device for a PS2 game after this one.
		if (!MTGS::IsOpen())
		{
			SetGsOn(Mode::Vr);
			s_mode = Mode::Vr;
		}
		s_vr = true;
		return true;
	}

	void StopXrForCore()
	{
		if (!MTGS::IsOpen())
			SetGsOn(Mode::FlatDirect);
		s_mode = Mode::FlatDirect;
		s_xr_frames = nullptr;
		s_vr = false;
		StopXr();
		StopFlatDevice(); // the slot makes its own Flat device
	}

	PSXR::VR::Runtime* Xr()
	{
		return s_xr.get();
	}

	PSXR::VR::VrShell* Shell()
	{
		return s_shell.get();
	}

	void SetCoreMode(bool vr)
	{
		// A PS1 or PSP game has its own 3D (its CoreGame's StereoScreen): the PS2's lets go, so a
		// row changed in the menu no longer sets armsx2_* options or the headset's Z-Buffer 3D
		// from the PS2's values as well (Frame test 1, items 3 and 12). CoreEnded attaches it again.
		SetStereo(nullptr);
		s_vr = vr;
		if (!vr && s_shell)
			s_shell->CloseMenu();
	}

	void CoreEnded()
	{
		AttachGame(); // PS2's 3D and no game in the menu again
		Follow();     // the mode the store says, for a PS2 game next
	}

	void GameChanged(const std::string& serial)
	{
		OnQtThread([serial] {
			if (serial == s_game)
				return;
			s_game = serial;
			DrawDirectly(serial);
			OnQtThread(Follow); // the game's own Super Resolution or Shader may want the presenter
			PSXRImmersive::Reset();
			PsxrFrameCalls::Reset();
			AttachGame();
			PSXRImmersive::ApplyOptions(NativeEnvironment);
			PostApplySettings();
		});
	}
} // namespace PsxrVrHost
