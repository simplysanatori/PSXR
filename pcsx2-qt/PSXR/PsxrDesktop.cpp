// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrDesktop.h"
#include "PsxrCoreHost.h"
#include "PsxrGameList.h"
#include "PsxrMemWarn.h"
#include "PsxrAchievements.h"
#include "PsxrOnline.h"
#include "PsxrVrHost.h"
#include "PsxrWindow.h"
#include "PsxrFlatVr.h"

#include "QtHost.h"

#include "pcsx2/Config.h"
#include "pcsx2/GameList.h"
#include "pcsx2/Input/InputManager.h"
#include "pcsx2/Input/PadStates.h"
#include "pcsx2/Host.h"
#include "pcsx2/ImGui/FullscreenUI.h"
#include "pcsx2/ImGui/ImGuiManager.h"
#include "pcsx2/MTGS.h"
#include "pcsx2/PerformanceMetrics.h"
#include "pcsx2/INISettingsInterface.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/SIO/Pad/Pad.h"
#include "pcsx2/SIO/Pad/PadDualshock2.h"
#include "pcsx2/VR/PsxrHooks.h"

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/Path.h"

#include "vr/menu/menu_settings.h"
#include "common/cpu_affinity.h" // PSXR next-picture: Use All CPU Cores (vr_shared)
#include "vr/pcsx2/ini_settings_store.h"
#include "vr/mods/chd_disc.h"
#include "vr/input/gamepads.h"
#include "vr/qt/pad_nav.h"
#include "vr/qt/pad_sweep.h"
#include "vr/qt/menu_sweep.h"
#include "vr/shell/game_scan.h"
#include "vr/shell/vr_shell.h"
#include "vr/qt/store_bridge.h"
#include "vr/qt/vr_page.h"
#include "vr/qt/edit_controls_page.h"
#include "vr/settings_keys.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QFile>
#include <QtCore/QMimeData>
#include <QtCore/QSignalBlocker>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QGuiApplication>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtCore/QThread>
#include <QtGui/QAction>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableView>
#include <QtWidgets/QToolButton>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <optional>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>


namespace
{
using PSXR::VR::Pcsx2::IniBackend;
using PSXR::VR::Pcsx2::IniSettingsStore;

std::mutex s_windows_mutex;
std::map<SettingsInterface*, std::string> s_game_windows; // Qt thread writes; read under the mutex

SettingsInterface* GameWindowSif(const std::string& serial)
{
	std::scoped_lock lock{s_windows_mutex};
	for (const auto& [sif, s] : s_game_windows)
	{
		if (s == serial)
			return sif;
	}
	return nullptr;
}

// The game's INI: its Properties window's file, else the running game's, else the game list's.
std::string GameIniPath(const std::string& serial)
{
	if (SettingsInterface* sif = GameWindowSif(serial))
		return static_cast<INISettingsInterface*>(sif)->GetFileName();
	if (VMManager::HasValidVM() && VMManager::GetDiscSerial() == serial)
		return VMManager::GetGameSettingsPath(serial, VMManager::GetDiscCRC());
	{
		auto lock = GameList::GetLock();
		for (u32 i = 0; i < GameList::GetEntryCount(); i++)
		{
			const GameList::Entry* entry = GameList::GetEntryByIndex(i);
			if (entry && entry->serial == serial && entry->type != GameList::EntryType::PS1Disc)
				return VMManager::GetGameSettingsPath(serial, entry->crc);
		}
	}
	// PSXR qt-cores: a PS1 or PSP game's key (its serial, else its file's name, as the VR shell
	// makes it): an INI of that name.
	for (const PsxrGameList::Game& g : PsxrGameList::Games())
	{
		if (g.entry.serial == serial || std::string(Path::GetFileTitle(g.entry.path)) == serial)
			return VMManager::GetGameSettingsPath(serial, 0);
	}
	return {};
}

void OnQtThread(std::function<void()> job)
{
	// Queued even on the Qt thread, so writes keep the order the store made them in.
	QMetaObject::invokeMethod(qApp, std::move(job), Qt::QueuedConnection);
}

// PCSX2.ini's base layer and the games' INIs (vr/pcsx2/ini_settings_store.h).
class QtIniBackend final : public IniBackend
{
public:
	void Read(const std::string& game, const std::function<void(const SettingsInterface&)>& read) override
	{
		if (game.empty())
		{
			auto lock = Host::GetSettingsLock();
			if (const SettingsInterface* base = Host::Internal::GetBaseSettingsLayer())
				read(*base);
			return;
		}
		// From the file: a Properties window saves every change at once (SettingsWindow).
		const std::string path = GameIniPath(game);
		if (path.empty() || !FileSystem::FileExists(path.c_str()))
			return;
		INISettingsInterface ini(path);
		if (ini.Load())
			read(ini);
	}

	void Write(const std::string& game, std::function<void(SettingsInterface&)> write) override
	{
		OnQtThread([game, write = std::move(write)]() {
			if (game.empty())
			{
				{
					auto lock = Host::GetSettingsLock();
					write(*Host::Internal::GetBaseSettingsLayer());
				}
				Host::CommitBaseSettingChanges();
				return;
			}
			if (SettingsInterface* sif = GameWindowSif(game))
			{
				write(*sif);
				QtHost::SaveGameSettings(sif, true);
			}
			else
			{
				const std::string path = GameIniPath(game);
				if (path.empty())
				{
					Console.Warning("PSXR: no settings file for game %s; its VR values stay in memory", game.c_str());
					return;
				}
				INISettingsInterface ini(path);
				ini.Load();
				write(ini);
				QtHost::SaveGameSettings(&ini, true);
			}
			if (VMManager::HasValidVM() && VMManager::GetDiscSerial() == game)
				g_emu_thread->reloadGameSettings();
		});
	}
};

// ---- Any gamepad works the Qt windows (PLAN.md "Menus: VR and Qt"; Azahar's FramePadNav) ----
//
// PCSX2's InputManager hands over every button ImGui did not take (InputManager::
// SetGenericPadCallback, the pad thread); the steps go to PadNav on the Qt thread. A game being
// played keeps the pad: the steps count only while a Qt window other than the game's is in front,
// or no game runs. A binding being recorded has the pad first (InputManager's hook).
PSXR::VR::QtUi::PadNav* s_pad_nav = nullptr;

bool QtWindowHasPad()
{
	QWidget* active = QApplication::activeWindow();
	if (!active && !QApplication::activeModalWidget() && !QApplication::activePopupWidget())
		return false;
	// PSXR qt-cores: a PS1 or PSP game being played keeps the pad as a PS2 one does.
	const bool core_plays = PsxrCoreHost::Running() && !PsxrCoreHost::Paused();
	if (!core_plays && (!VMManager::HasValidVM() || VMManager::GetState() == VMState::Paused))
		return true;
	// A game runs: only a window without the game's picture in it (settings, a dialog).
	for (QWindow* w : QGuiApplication::allWindows())
	{
		if (w->inherits("DisplaySurface") && w->isExposed() && active && active->windowHandle() &&
			active->windowHandle()->isAncestorOf(w))
			return false;
	}
	return true;
}

bool VrTakesPad();

// A direction held: Azahar's repeat (0.4 s, then every 0.11 s), the Qt thread.
void PadRepeat(PSXR::VR::QtUi::NavAction action, bool held)
{
	static QPointer<QTimer> s_timer;
	static PSXR::VR::QtUi::NavAction s_action = PSXR::VR::QtUi::NavAction::Up;
	if (!s_timer)
	{
		s_timer = new QTimer(qApp);
		QObject::connect(s_timer, &QTimer::timeout, [] {
			s_timer->setInterval(110);
			if (s_pad_nav && QtWindowHasPad() && !VrTakesPad())
				s_pad_nav->Apply(s_action);
		});
	}
	if (held)
	{
		s_action = action;
		s_timer->start(400);
	}
	else if (s_action == action)
	{
		s_timer->stop();
	}
}

// Azahar VR's PadNavSwapLabels (frame_xr/input/qt_pad_nav.h): the windows read a pad's buttons by
// their labels, so on a Nintendo pad, where A is on the right, A is still Accept and B Back. A game
// has them by place.
GenericInputBinding ByLabel(GenericInputBinding binding, InputLayout layout)
{
	if (layout != InputLayout::Nintendo)
		return binding;
	switch (binding)
	{
		case GenericInputBinding::Cross: return GenericInputBinding::Circle;
		case GenericInputBinding::Circle: return GenericInputBinding::Cross;
		case GenericInputBinding::Square: return GenericInputBinding::Triangle;
		case GenericInputBinding::Triangle: return GenericInputBinding::Square;
		default: return binding;
	}
}

// SetAutoPads: every gamepad may play. In VR the shell has them (OnPadStates), not InputManager.
bool AutoPadAllowed(u16, u16)
{
	return !PsxrVrHost::Active();
}

// Input/PadStates.h, the thread that polls the pads: in VR the gamepads go to the shell beside the
// headset's controllers (vr/input/gamepads.h). In Flat there are none for it.
void OnPadStates(std::vector<InputManager::PadState> states)
{
	namespace In = PSXR::VR::Input;
	static bool s_posted = false;
	if (!PsxrVrHost::Active())
	{
		if (std::exchange(s_posted, false))
			In::TheGamepads().Post({});
		return;
	}
	s_posted = true;
	struct Place
	{
		int hand;
		In::Control control;
	};
	// SDL_GamepadButton's order, on the Frame's hands (vr_shell.cpp Controllers).
	static constexpr Place places[] = {{1, In::kA}, {1, In::kB}, {1, In::kX}, {1, In::kY}, {0, In::kView},
		{1, In::kGuide}, {1, In::kMenu}, {0, In::kStick}, {1, In::kStick}, {0, In::kBumper}, {1, In::kBumper},
		{0, In::kDpadUp}, {0, In::kDpadDown}, {0, In::kDpadLeft}, {0, In::kDpadRight}, {1, In::kMisc},
		{1, In::kPaddle1}, {1, In::kPaddle2}, {1, In::kPaddle3}, {1, In::kPaddle4}, {1, In::kTouchpad}};
	std::vector<In::GamepadState> pads;
	for (InputManager::PadState& state : states)
	{
		In::GamepadState& pad = pads.emplace_back();
		pad.device = std::move(state.device);
		pad.instance = state.instance;
		pad.name = std::move(state.name);
		pad.vendor = state.vendor;
		pad.product = state.product;
		pad.type = state.type;
		pad.nintendo = state.nintendo;
		pad.steam_virtual = state.steam_virtual;
		pad.plays = state.plays;
		for (size_t b = 0; b < std::size(places); b++)
		{
			In::HandState& hand = places[b].hand == 0 ? pad.held.left : pad.held.right;
			if (state.buttons & (1u << b))
				hand.buttons |= In::Bit(places[b].control);
			if (state.pressed & (1u << b))
				pad.pressed[places[b].hand] |= In::Bit(places[b].control);
		}
		// Azahar VR's dead zone (frame_xr/input/gamepads.cpp).
		const auto stick = [&state](int axis, In::HandState& hand) {
			constexpr float dead = 0.15f;
			const float x = state.axes[axis], y = -state.axes[axis + 1];
			const float length = std::hypot(x, y);
			const float scale = length > dead ? std::min(1.0f, (length - dead) / (1.0f - dead)) / length : 0.0f;
			hand.stick_x = x * scale;
			hand.stick_y = y * scale;
		};
		stick(0, pad.held.left);
		stick(2, pad.held.right);
		pad.held.left.trigger = std::max(0.0f, state.axes[4]);
		pad.held.right.trigger = std::max(0.0f, state.axes[5]);
	}
	In::TheGamepads().Post(std::move(pads));
}

// In VR a gamepad works the Qt windows only while PSXR's window is what the headset shows, or
// nothing else wants it there (no game, the VR menu shut).
bool VrTakesPad()
{
	return PsxrVrHost::Active() && PSXR::VR::Input::TheGamepads().taken.load(std::memory_order_relaxed);
}

bool OnPad(GenericInputBinding shown, float value, InputLayout layout)
{
	using PSXR::VR::QtUi::NavAction;
	static std::atomic<uint32_t> s_down{0}; // pressed bindings (bit per GenericInputBinding)
	// What each place on the pad counts as while it is down. By place, so a pad and its virtual copy
	// (an Xbox pad with other labels) press once, as the first of them reads it.
	static std::array<std::atomic<uint32_t>, 32> s_as{};
	std::atomic<uint32_t>& as = s_as[static_cast<uint32_t>(shown) % s_as.size()];
	const bool pressed = value >= 0.5f;
	if (pressed == (as.load() != 0))
		return false;
	if (pressed)
		as = static_cast<uint32_t>(ByLabel(shown, layout));
	const GenericInputBinding binding = static_cast<GenericInputBinding>(pressed ? as.load() : as.exchange(0));
	const uint32_t bit = 1u << static_cast<uint32_t>(binding);
	if (pressed)
		s_down |= bit;
	else
		s_down &= ~bit;
	// PSXR display: the Flat game list reads what is held (Qt thread).
	QMetaObject::invokeMethod(qApp, [down = s_down.load()] { PsxrWindow::SetFlatPad(down); }, Qt::QueuedConnection);
	// PSXR next-visuals: Menu held 3 s, A and B for "Switch to VR?"; Start kept from the game while
	// it is held (a tap goes to it as it is let go).
	const bool question_takes = PsxrFlatVr::SetPad(s_down.load());
	const bool taken = binding == GenericInputBinding::Start && PsxrFlatVr::MenuButton(pressed);
	// PSXR display: both bumpers, then View and Menu: VR (Azahar's chord from Flat; in VR the
	// shell's pad filter has it). Once per chord.
	static std::atomic<bool> s_chord{false};
	constexpr uint32_t chord = (1u << static_cast<uint32_t>(GenericInputBinding::L1)) |
							   (1u << static_cast<uint32_t>(GenericInputBinding::R1)) |
							   (1u << static_cast<uint32_t>(GenericInputBinding::Select)) |
							   (1u << static_cast<uint32_t>(GenericInputBinding::Start));
	const bool all = (s_down.load() & chord) == chord;
	if (all != s_chord.exchange(all) && all)
	{
		QMetaObject::invokeMethod(qApp, [] {
			if (!PsxrDesktop::IsFlat() || !PsxrDesktop::VrAvailable())
				return;
			Console.WriteLn("PSXR: both bumpers + View + Menu (Flat): switching to VR");
			PsxrDesktop::SetFlat(false);
		}, Qt::QueuedConnection);
		return taken;
	}
	if (question_takes)
		return true; // PSXR next-visuals: "Switch to VR?" takes the pad (Azahar's flat_takes_all)
	// Azahar VR's timing (frame_xr/input/qt_pad_nav.h, c00087c07): A acts when let go, and not
	// when anything else was pressed while it was held (B closing the window, say); View tapped
	// (let go within half a second, nothing else pressed meanwhile) opens the menu bar, held or
	// in a chord it is Flat's; a direction held steps again after 0.4 s, then every 0.11 s.
	constexpr uint32_t select_bit = 1u << static_cast<uint32_t>(GenericInputBinding::Select);
	constexpr uint32_t cross_bit = 1u << static_cast<uint32_t>(GenericInputBinding::Cross);
	static std::atomic<int64_t> s_select_ns{0};
	static std::atomic<bool> s_select_swallowed{false};
	static std::atomic<bool> s_accept_swallowed{false};
	const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	if (pressed && binding != GenericInputBinding::Select && (s_down.load() & select_bit))
		s_select_swallowed = true;
	if (pressed && binding != GenericInputBinding::Cross && (s_down.load() & cross_bit))
		s_accept_swallowed = true;
	std::optional<NavAction> action;
	bool direction = false;
	switch (binding)
	{
		case GenericInputBinding::DPadUp:
		case GenericInputBinding::LeftStickUp: action = NavAction::Up; direction = true; break;
		case GenericInputBinding::DPadDown:
		case GenericInputBinding::LeftStickDown: action = NavAction::Down; direction = true; break;
		case GenericInputBinding::DPadLeft:
		case GenericInputBinding::LeftStickLeft: action = NavAction::Left; direction = true; break;
		case GenericInputBinding::DPadRight:
		case GenericInputBinding::LeftStickRight: action = NavAction::Right; direction = true; break;
		case GenericInputBinding::Cross:
			if (pressed)
				s_accept_swallowed = false;
			else if (!s_accept_swallowed.exchange(false))
				action = NavAction::Accept;
			break;
		case GenericInputBinding::Circle: if (pressed) action = NavAction::Back; break;
		case GenericInputBinding::Square: if (pressed) action = NavAction::Options; break;
		case GenericInputBinding::L1: if (pressed) action = NavAction::PrevTab; break;
		case GenericInputBinding::R1: if (pressed) action = NavAction::NextTab; break;
		case GenericInputBinding::L2: if (pressed) action = NavAction::PageUp; break;
		case GenericInputBinding::R2: if (pressed) action = NavAction::PageDown; break;
		case GenericInputBinding::Select:
			if (pressed)
			{
				s_select_ns = now_ns;
				s_select_swallowed = false;
			}
			else if (!s_select_swallowed.exchange(false) && now_ns - s_select_ns.load() < 500'000'000)
			{
				action = NavAction::MenuBar;
			}
			break;
		default: break;
	}
	if (!action)
		return taken;
	// Azahar's Flat game list takes the D-pad, the left stick and A (the Qt thread decides).
	const auto list_takes = [](NavAction a) {
		return (a == NavAction::Up || a == NavAction::Down || a == NavAction::Accept) &&
			   PsxrWindow::FlatTakesList(a == NavAction::Up);
	};
	if (direction)
	{
		// Held: the repeat (Qt thread); let go: it stops.
		QMetaObject::invokeMethod(qApp, [a = *action, pressed, list_takes]() { PadRepeat(a, pressed && !list_takes(a)); }, Qt::QueuedConnection);
		if (!pressed)
			return taken;
	}
	QMetaObject::invokeMethod(qApp, [a = *action, list_takes]() {
		if (s_pad_nav && QtWindowHasPad() && !VrTakesPad() && !list_takes(a))
			s_pad_nav->Apply(a);
	}, Qt::QueuedConnection);
	return taken;
}

#ifdef PSXR_DESKTOP_TEST_DRIVER // CMake PSXR_DESKTOP_TEST_DRIVER, off in release builds
// Test driver (PSXR_DESKTOP_SCRIPT=<file>): lines "SECONDS ACTION [ARG]" from the start, for the
// desktop runs: flat 0|1, flat3d 0|1|2, swap 0|1, depth N (3D Depth, global), immersive (the
// hotkey), grab PNG (the screen), pad BUTTON (a DualShock press), sweep (the settings window's
// pages: opens, fits 1280x800, the pad reaches every control), quit. Nothing runs without the
// variable.
void RunScript(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return;
	while (!file.atEnd())
	{
		const QString line = QString::fromUtf8(file.readLine()).trimmed();
		if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
			continue;
		const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
		const int ms = static_cast<int>(parts.value(0).toDouble() * 1000.0);
		const QString action = parts.value(1);
		const QString arg = parts.mid(2).join(QLatin1Char(' '));
		// Precise: Qt's coarse timers (any wait over 2 s) let lines a few tenths apart run together.
		QTimer::singleShot(ms, Qt::PreciseTimer, qApp, [action, arg]() {
			Console.WriteLn("PSXR script: %s %s", action.toUtf8().constData(), arg.toUtf8().constData());
			if (action == QLatin1String("flat"))
				PsxrDesktop::SetFlat(arg.toInt() != 0);
			else if (action == QLatin1String("flat3d"))
				PsxrDesktop::Store()->Set(PSXR::VR::Keys::kFlat3D, static_cast<int64_t>(arg.toInt()));
			else if (action == QLatin1String("swap"))
				PsxrDesktop::Store()->Set(PSXR::VR::Keys::kFlatSwapEyes, arg.toInt() != 0);
			else if (action == QLatin1String("depth"))
				PSXR::VR::UI::WriteSetting(*PsxrDesktop::Store(), PSXR::VR::UI::SettingId::ThreeDDepth, arg.toDouble(),
					PSXR::VR::UI::Scope::Global, {});
			else if (action == QLatin1String("immersive"))
				PsxrDesktop::ToggleImmersiveMode();
			else if (action == QLatin1String("grab"))
			{
				const QImage image = QGuiApplication::primaryScreen()->grabWindow(0).toImage();
				Console.WriteLn("PSXR script: grab %dx%d -> %s (%s)", image.width(), image.height(),
					arg.toUtf8().constData(), image.save(arg) ? "saved" : "failed");
				// The game's own window (its Vulkan surface) as well: <name>-game.png.
				for (QWindow* w : QGuiApplication::allWindows())
				{
					if (w->surfaceType() != QSurface::VulkanSurface || !w->isExposed())
						continue;
					const QImage game = QGuiApplication::primaryScreen()->grabWindow(w->winId()).toImage();
					QString path = arg;
					path.replace(QStringLiteral(".png"), QStringLiteral("-game.png"));
					Console.WriteLn("PSXR script: game window %dx%d -> %s (%s)", game.width(), game.height(),
						path.toUtf8().constData(), game.save(path) ? "saved" : "failed");
					break;
				}
			}
			else if (action == QLatin1String("pad"))
				Console.WriteLn("PSXR script: pad %s %s", arg.toUtf8().constData(),
					PsxrVrHost::TestPress(arg.toStdString()) ? "pressed" : "not pressed");
			else if (action == QLatin1String("toast"))
			{
				// PSXR display: a toast of any text in the headset, Long (the toast tests).
				if (PSXR::VR::VrShell* shell = PsxrVrHost::Shell())
					shell->ShowToast(arg.toStdString(), FrameXr::ToastTime::Long);
			}
			else if (action == QLatin1String("menusweep"))
			{
				// PSXR display: Azahar's menu sweep over PCSX2's menu bar (vr/qt/menu_sweep.h),
				// pictures in `arg`.
				for (QWidget* w : QApplication::topLevelWidgets())
					if (auto* main = qobject_cast<QMainWindow*>(w); main && w->inherits("MainWindow"))
					{
						// B as the mode has it: the headset window's in VR (the mirror's Escape), else
						// the pad's.
						const bool vr = PsxrVrHost::Active();
						std::function<void()> back = vr ? std::function<void()>([] { PsxrWindow::Back(); }) :
						                                  std::function<void()>([] {
							                                  if (s_pad_nav)
								                                  s_pad_nav->Apply(PSXR::VR::QtUi::NavAction::Back);
						                                  });
						PSXR::VR::QtUi::MenuSweep(main, arg, back, vr);
					}
			}
			else if (action == QLatin1String("button"))
			{
				// PSXR display: a shown button of the main window by its text, clicked ("button VR").
				bool clicked = false;
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("MainWindow"))
						continue;
					for (QAbstractButton* b : w->findChildren<QAbstractButton*>())
					{
						if (!clicked && b->isVisible() && b->text() == arg)
						{
							b->click();
							clicked = true;
						}
					}
				}
				Console.WriteLn("PSXR script: button %s %s", arg.toUtf8().constData(), clicked ? "clicked" : "not shown");
			}
			else if (action == QLatin1String("flatpad"))
			{
				// PSXR display: PCSX2's generic pad events held or let go ("flatpad l1+r1 1"), as
				// InputManager hands them over (the Flat chord).
				static const std::map<QString, GenericInputBinding> names = {{QStringLiteral("l1"), GenericInputBinding::L1},
					{QStringLiteral("r1"), GenericInputBinding::R1}, {QStringLiteral("select"), GenericInputBinding::Select},
					{QStringLiteral("start"), GenericInputBinding::Start}, {QStringLiteral("cross"), GenericInputBinding::Cross},
					{QStringLiteral("circle"), GenericInputBinding::Circle}, {QStringLiteral("l3"), GenericInputBinding::L3}, {QStringLiteral("r3"), GenericInputBinding::R3},
					{QStringLiteral("up"), GenericInputBinding::DPadUp}, {QStringLiteral("down"), GenericInputBinding::DPadDown}};
				const float value = arg.section(QLatin1Char(' '), 1, 1).toFloat();
				for (const QString& name : arg.section(QLatin1Char(' '), 0, 0).split(QLatin1Char('+')))
					if (const auto it = names.find(name); it != names.end())
						OnPad(it->second, value, InputLayout::Unknown);
			}
			else if (action == QLatin1String("vrcheck") || action == QLatin1String("vrread"))
			{
				// PSXR next-visuals: a switch row of the settings window's VR page by its label
				// ("vrcheck Show Stats" clicks it, "vrread Show Stats" says how it stands).
				bool found = false;
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("SettingsWindow"))
						continue;
					for (QCheckBox* box : w->findChildren<QCheckBox*>())
					{
						if (found || box->accessibleName() != arg)
							continue;
						found = true;
						if (action == QLatin1String("vrcheck"))
							box->click();
						Console.WriteLn("PSXR script: VR page \"%s\" %s", arg.toUtf8().constData(), box->isChecked() ? "on" : "off");
					}
				}
				if (!found)
					Console.Warning("PSXR script: VR page \"%s\" not found", arg.toUtf8().constData());
			}
			else if (action == QLatin1String("qtcontrols") || action == QLatin1String("qtbind"))
			{
				// PSXR next-controls: the settings window's Edit Controls page on the Frame's table of a
				// pad ("qtcontrols psp" says each control's buttons, "qtbind psp Triangle X" gives X to
				// Triangle as its menu does).
				namespace In = PSXR::VR::Input;
				const QStringList a = arg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
				const In::PadFamily family = a.value(0) == QLatin1String("psp") ? In::PadFamily::Psp : In::PadFamily::DualShock;
				bool found = false;
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("SettingsWindow"))
						continue;
					for (auto* page : w->findChildren<PSXR::VR::QtUi::EditControlsPage*>())
					{
						found = true;
						page->SetTable(In::Profile::Frame, family);
						if (action == QLatin1String("qtbind"))
							for (const In::PadTarget t : In::GetTargets(family))
								if (a.value(1).toStdString() == In::GetTargetName(family, t))
									page->Choose(t, a.mid(2).join(QLatin1Char(' ')).toStdString());
						std::string all;
						for (const In::PadTarget t : In::GetTargets(family))
							if (QPushButton* b = page->FindButton(t))
								all += std::string(all.empty() ? "" : "|") + In::GetTargetName(family, t) + "=" + b->text().toStdString();
						Console.WriteLn("PSXR script: Qt Edit Controls (%s): %s", page->IsPerGame() ? "this game" : "global", all.c_str());
					}
				}
				if (!found)
					Console.Warning("PSXR script: no Edit Controls page");
			}
			else if (action == QLatin1String("sdlpad"))
			{
				// PSXR next-visuals: a controller button through PCSX2's own input path ("sdlpad start
				// 1"), as SDL's poll hands it to InputManager on the emulator thread: the generic pad
				// callback first, then the pad's bindings (SDL-0/Start bound in the run's INI). Triangle:
				// a button with no Qt window action, to see the bindings reach the game.
				static const std::map<QString, std::pair<const char*, GenericInputBinding>> names = {
					{QStringLiteral("start"), {"SDL-0/Start", GenericInputBinding::Start}},
					{QStringLiteral("cross"), {"SDL-0/FaceSouth", GenericInputBinding::Cross}},
					{QStringLiteral("triangle"), {"SDL-0/FaceNorth", GenericInputBinding::Triangle}}};
				const float value = arg.section(QLatin1Char(' '), 1, 1).toFloat();
				if (const auto it = names.find(arg.section(QLatin1Char(' '), 0, 0)); it != names.end())
				{
					const std::optional<InputBindingKey> key = InputManager::ParseInputBindingKey(it->second.first);
					if (!key)
						Console.Warning("PSXR script: no key %s", it->second.first);
					else
						QMetaObject::invokeMethod(g_emu_thread, [key = *key, generic = it->second.second, value] {
							InputManager::InvokeEvents(key, value, generic);
						}, Qt::QueuedConnection);
				}
			}
			else if (action == QLatin1String("padwatch"))
			{
				// PSXR next-visuals: the game's Start and Triangle on controller 1 (what PCSX2 and the
				// PS1/PSP slot read), a line at each change, read 250 times a second.
				auto* t = new QTimer(qApp);
				t->setInterval(4);
				QObject::connect(t, &QTimer::timeout, [] {
					static int s_last[2] = {-1, -1};
					static const std::pair<u32, const char*> buttons[2] = {
						{PadDualshock2::PAD_START, "Start"}, {PadDualshock2::PAD_TRIANGLE, "Triangle"}};
					PadBase* pad = Pad::GetPad(0);
					for (int i = 0; i < 2; i++)
					{
						const int now = pad && pad->GetEffectiveInput(buttons[i].first) >= 0.5f;
						if (now != s_last[i])
							Console.WriteLn("PSXR script: the game's %s %s", buttons[i].second, now ? "down" : "up");
						s_last[i] = now;
					}
				});
				t->start();
			}
			else if (action == QLatin1String("navpad"))
			{
				// PCSX2's generic pad events as InputManager hands them over (press, then let go).
				static const std::map<QString, GenericInputBinding> names = {{QStringLiteral("up"), GenericInputBinding::DPadUp},
					{QStringLiteral("down"), GenericInputBinding::DPadDown}, {QStringLiteral("left"), GenericInputBinding::DPadLeft},
					{QStringLiteral("right"), GenericInputBinding::DPadRight}, {QStringLiteral("cross"), GenericInputBinding::Cross},
					{QStringLiteral("circle"), GenericInputBinding::Circle}, {QStringLiteral("l1"), GenericInputBinding::L1},
					{QStringLiteral("r1"), GenericInputBinding::R1}};
				if (const auto it = names.find(arg); it != names.end())
				{
					OnPad(it->second, 1.0f, InputLayout::Unknown);
					OnPad(it->second, 0.0f, InputLayout::Unknown);
				}
				QTimer::singleShot(200, qApp, [] {
					QWidget* f = QApplication::focusWidget();
					QString text;
					if (auto* b = qobject_cast<QAbstractButton*>(f))
						text = b->text();
					Console.WriteLn("PSXR script: focus %s \"%s\" in %s", f ? f->metaObject()->className() : "none",
						text.toUtf8().constData(), f && f->window() ? f->window()->metaObject()->className() : "none");
				});
			}
			else if (action == QLatin1String("perf"))
				Console.WriteLn("PSXR script: perf: speed %.1f%%, %.1f fps", PerformanceMetrics::GetSpeed(),
					PerformanceMetrics::GetFPS());
			else if (action == QLatin1String("savestate"))
				QMetaObject::invokeMethod(g_emu_thread, "saveState", Qt::QueuedConnection, Q_ARG(QString, arg));
			else if (action == QLatin1String("loadstate"))
				QMetaObject::invokeMethod(g_emu_thread, "loadState", Qt::QueuedConnection, Q_ARG(QString, arg));
			else if (action == QLatin1String("settings"))
			{
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->inherits("MainWindow"))
						if (auto* settings = w->findChild<QAction*>(QStringLiteral("actionSettings")))
							settings->trigger();
				// In front, as a window manager would put it (the test X server has none).
				QTimer::singleShot(500, qApp, [] {
					for (QWidget* w : QApplication::topLevelWidgets())
						if (w->inherits("SettingsWindow") && w->isVisible())
						{
							w->raise();
							w->activateWindow();
						}
				});
			}
			else if (action == QLatin1String("vrtab"))
			{
				// PSXR online: a tab of the settings window's VR page by its name ("vrtab Online"), the
				// focus on its tab bar, for the navpad steps after it.
				bool found = false;
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("SettingsWindow") || !w->isVisible())
						continue;
					for (auto* page : w->findChildren<PSXR::VR::QtUi::VrPage*>())
					{
						if (auto* pages = w->findChild<QListWidget*>(QStringLiteral("settingsCategory")))
							for (int r = 0; r < pages->count() && !page->isVisible(); r++)
								pages->setCurrentRow(r);
						QTabWidget* tabs = page->Tabs();
						for (int i = 0; i < tabs->count(); i++)
							if (tabs->tabText(i) == arg)
							{
								tabs->setCurrentIndex(i);
								tabs->tabBar()->setFocus();
								found = true;
							}
					}
				}
				Console.WriteLn("PSXR script: VR page tab %s %s", arg.toUtf8().constData(), found ? "shown" : "NOT there");
			}
			else if (action == QLatin1String("sweep"))
			{
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("MainWindow"))
						continue;
					if (auto* settings = w->findChild<QAction*>(QStringLiteral("actionSettings")))
						settings->trigger();
				}
				QTimer::singleShot(1500, qApp, [] {
					for (QWidget* w : QApplication::topLevelWidgets())
					{
						if (!w->inherits("SettingsWindow") || !w->isVisible())
							continue;
						int passed = 0, pages = 0;
						for (const PSXR::VR::QtUi::SweepPage& p :
							PSXR::VR::QtUi::SweepPages(w, QStringLiteral("Settings"), QStringLiteral("settingsCategory"), QRect(0, 0, 1280, 800)))
						{
							Console.WriteLn("PSXR %s", p.Describe().toUtf8().constData());
							passed += p.Passed() ? 1 : 0;
							pages++;
						}
						Console.WriteLn("PSXR sweep: %d of %d pages pass", passed, pages);
						w->close();
					}
				});
			}
			else if (action == QLatin1String("vrset"))
			{
				// A VR setting: "vrset VR/3d_conversion 2" (a number, true or false).
				QString key = arg.section(QLatin1Char(' '), 0, 0);
				const QString value = arg.section(QLatin1Char(' '), 1);
				// Immersive Mode is a game's own (ImmersiveModeOn): the running game's value.
				if (key == QLatin1String("VR/immersive_mode"))
				{
					const std::string game = PsxrCoreHost::Running() ? PsxrCoreHost::GameKey() :
					                         VMManager::HasValidVM() ? VMManager::GetDiscSerial() : std::string();
					key = QString::fromStdString(PSXR::VR::PerGameKey("VR/immersive_mode", game));
					if (game.empty())
						key.clear(); // no game: nothing to set
				}
				if (key.isEmpty())
					Console.WriteLn("PSXR script: vrset: Immersive Mode needs a running game");
				else if (value == QLatin1String("true") || value == QLatin1String("false"))
					PsxrDesktop::Store()->Set(key.toStdString(), value == QLatin1String("true"));
				else
					PsxrDesktop::Store()->Set(key.toStdString(), static_cast<int64_t>(value.toLongLong()));
			}
			else if (action == QLatin1String("key"))
			{
				// A key pressed and let go on the game's window ("key Return"), as the window
				// system hands it over: PCSX2's bindings take it (InputManager).
				static const std::map<QString, int> keys = {{QStringLiteral("Return"), Qt::Key_Return},
					{QStringLiteral("K"), Qt::Key_K}, {QStringLiteral("Up"), Qt::Key_Up}, {QStringLiteral("Down"), Qt::Key_Down},
					{QStringLiteral("Left"), Qt::Key_Left}, {QStringLiteral("Right"), Qt::Key_Right},
					{QStringLiteral("F1"), Qt::Key_F1}, {QStringLiteral("F2"), Qt::Key_F2}, {QStringLiteral("F3"), Qt::Key_F3},
					{QStringLiteral("F4"), Qt::Key_F4}, {QStringLiteral("F8"), Qt::Key_F8}, {QStringLiteral("Space"), Qt::Key_Space},
					{QStringLiteral("Tab"), Qt::Key_Tab}, {QStringLiteral("Escape"), Qt::Key_Escape}, {QStringLiteral("F7"), Qt::Key_F7}};
				const auto it = keys.find(arg);
				QWindow* target = nullptr;
				for (QWindow* w : QGuiApplication::allWindows())
					if (w->inherits("DisplaySurface") && w->isExposed())
						target = w;
				Console.WriteLn("PSXR script: key %s on %s", arg.toUtf8().constData(), target ? "the game's window" : "NO window");
				if (target && it != keys.end())
				{
					QCoreApplication::postEvent(target, new QKeyEvent(QEvent::KeyPress, it->second, Qt::NoModifier));
					QTimer::singleShot(120, qApp, [] {
						Console.WriteLn("PSXR script: the core's pad from controller 1: 0x%04x", PsxrCoreHost::DesktopPadButtons());
					});
					QTimer::singleShot(200, qApp, [target, k = it->second] {
						QCoreApplication::postEvent(target, new QKeyEvent(QEvent::KeyRelease, k, Qt::NoModifier));
					});
				}
			}
			else if (action == QLatin1String("action"))
			{
				// A menu bar action by its object name ("actionViewGameProperties").
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->inherits("MainWindow"))
						if (auto* a = w->findChild<QAction*>(arg))
						{
							Console.WriteLn("PSXR script: action %s (%s)", arg.toUtf8().constData(), a->isEnabled() ? "enabled" : "DISABLED");
							if (a->isEnabled())
								a->trigger();
						}
			}
			else if (action == QLatin1String("menu"))
			{
				// "menu menuSaveState 2": the menu as it opens, then its third item.
				const QString name = arg.section(QLatin1Char(' '), 0, 0);
				const int index = arg.section(QLatin1Char(' '), 1, 1).toInt();
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->inherits("MainWindow"))
						if (auto* m = w->findChild<QMenu*>(name))
						{
							Q_EMIT m->aboutToShow();
							QString items;
							for (QAction* a : m->actions())
								items += a->text() + (a->isChecked() ? QStringLiteral("*") : QString()) +
										 (a->isEnabled() ? QString() : QStringLiteral(" (off)")) + QStringLiteral("; ");
							Console.WriteLn("PSXR script: menu %s: %s", name.toUtf8().constData(), items.toUtf8().constData());
							if (index >= 0 && index < m->actions().size() && m->actions()[index]->isEnabled())
								m->actions()[index]->trigger();
						}
			}
			else if (action == QLatin1String("menuplay"))
			{
				// The VR menu's Play as the shell calls it (ShellOptions::play): "menuplay PS1 PATH".
				PsxrCoreHost::PlayFromMenu(arg.section(QLatin1Char(' '), 1).toStdString(), arg.section(QLatin1Char(' '), 0, 0).toStdString());
			}
			else if (action == QLatin1String("gamedepth"))
			{
				// The running PS1/PSP game's own 3D Depth, as its Properties' VR page writes it.
				const std::string key = PsxrCoreHost::GameKey();
				PSXR::VR::UI::WriteSetting(*PsxrDesktop::Store(), PSXR::VR::UI::SettingId::ThreeDDepth, arg.toDouble(),
					PSXR::VR::UI::Scope::PerGame, key);
				Console.WriteLn("PSXR script: 3D Depth %s for %s", arg.toUtf8().constData(), key.c_str());
			}
			else if (action == QLatin1String("activate"))
			{
				// The window that opened last gets the keyboard, as a window manager gives it (the
				// test X server has none).
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->isVisible() && w->isWindow() && !w->inherits("MainWindow") && w->inherits(arg.toUtf8().constData()))
					{
						w->activateWindow();
						w->raise();
					}
			}
			else if (action == QLatin1String("texlayers"))
			{
				// The Texture Packs page's packs (PsxrTextureLayers.h): "texlayers open" (Settings on the
				// page), "pack N" and "row N" (a checkbox pressed), "select N", "up", "down", "log".
				if (arg == QLatin1String("open"))
				{
					for (QWidget* w : QApplication::topLevelWidgets())
						if (w->inherits("MainWindow"))
							if (auto* settings = w->findChild<QAction*>(QStringLiteral("actionSettings")))
								settings->trigger();
				}
				const QString what = arg.section(QLatin1Char(' '), 0, 0);
				const int n = arg.section(QLatin1Char(' '), 1, 1).toInt();
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("SettingsWindow") || !w->isVisible())
						continue;
					if (auto* pages = w->findChild<QListWidget*>(QStringLiteral("settingsCategory")); pages && what == QLatin1String("open"))
						for (QListWidgetItem* item : pages->findItems(QStringLiteral("Texture Packs"), Qt::MatchExactly))
							pages->setCurrentItem(item);
					auto* packs = w->findChild<QListWidget*>(QStringLiteral("psxrTexturePacks"));
					auto* order = w->findChild<QListWidget*>(QStringLiteral("psxrEnabledTextures"));
					if (!packs || !order)
						continue;
					QListWidget* list = what == QLatin1String("pack") ? packs : order;
					if (what == QLatin1String("pack") || what == QLatin1String("row"))
					{
						if (QListWidgetItem* item = list->item(n))
							item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
					}
					else if (what == QLatin1String("select"))
						order->setCurrentRow(n);
					else if (what == QLatin1String("up") || what == QLatin1String("down"))
						w->findChild<QAbstractButton*>(what == QLatin1String("up") ? QStringLiteral("psxrLayerUp") : QStringLiteral("psxrLayerDown"))->click();
					const auto text = [](const QListWidget* l) {
						QString t;
						for (int i = 0; i < l->count(); i++)
							t += (l->item(i)->checkState() == Qt::Checked ? QStringLiteral("[x] ") : QStringLiteral("[ ] ")) + l->item(i)->text() + QStringLiteral("; ");
						return t;
					};
					Console.WriteLn("PSXR script: texlayers %s: packs %s", arg.toUtf8().constData(), packs->isVisible() ? text(packs).toUtf8().constData() : "not shown");
					Console.WriteLn("PSXR script: texlayers %s: order %s", arg.toUtf8().constData(), order->isVisible() ? text(order).toUtf8().constData() : "not shown");
				}
			}
			else if (action == QLatin1String("closewindows"))
			{
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->inherits("SettingsWindow") && w->isVisible())
						w->close();
			}
			else if (action == QLatin1String("coreload"))
				PsxrCoreHost::LoadState(arg.toStdString());
			else if (action == QLatin1String("play"))
			{
				// PSXR qt-cores: the game list's row whose file title is `arg`, selected and started
				// as a double click does.
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("MainWindow"))
						continue;
					bool found = false;
					for (QTableView* view : w->findChildren<QTableView*>())
					{
						QAbstractItemModel* m = view->model();
						if (!m || m->columnCount() < 4)
							continue;
						for (int r = 0; r < m->rowCount() && !found; r++)
						{
							if (m->index(r, 3).data().toString() != arg) // Column_FileTitle
								continue;
							view->setCurrentIndex(m->index(r, 2));
							view->selectRow(r);
							found = true;
						}
						if (found)
							break;
					}
					Console.WriteLn("PSXR script: play %s: %s", arg.toUtf8().constData(), found ? "in the list" : "NOT in the list");
					if (found)
						QMetaObject::invokeMethod(w, "onGameListEntryActivated", Qt::DirectConnection);
				}
			}
			else if (action == QLatin1String("drop"))
			{
				// A game file dropped on PSXR's window.
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (!w->inherits("MainWindow"))
						continue;
					QMimeData mime;
					mime.setUrls({QUrl::fromLocalFile(arg)});
					QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
					enter.ignore();
					QCoreApplication::sendEvent(w, &enter);
					Console.WriteLn("PSXR script: drop %s: %s", arg.toUtf8().constData(), enter.isAccepted() ? "taken" : "REFUSED");
					if (!enter.isAccepted())
						continue;
					QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
					QCoreApplication::sendEvent(w, &drop);
				}
			}
			else if (action == QLatin1String("stop"))
			{
				for (QWidget* w : QApplication::topLevelWidgets())
					if (w->inherits("MainWindow"))
						if (auto* off = w->findChild<QAction*>(QStringLiteral("actionPowerOffWithoutSaving")))
							off->trigger();
			}
			else if (action == QLatin1String("chips"))
			{
				// PSXR qt-cores: the system chips as the list shows them; `arg` a chip's label clicks it.
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					QWidget* bar = w->findChild<QWidget*>(QStringLiteral("systemChips"));
					if (!bar)
						continue;
					QString shown;
					for (QToolButton* chip : bar->findChildren<QToolButton*>())
					{
						if (!chip->isVisibleTo(bar))
							continue;
						shown += chip->text() + (chip->isChecked() ? QStringLiteral("* ") : QStringLiteral(" "));
						if (!arg.isEmpty() && chip->text() == arg)
							chip->click();
					}
					int rows = -1;
					QString systems;
					for (QTableView* view : w->findChildren<QTableView*>())
					{
						QAbstractItemModel* m = view->model();
						if (!m || m->columnCount() <= 4)
							continue;
						rows = m->rowCount();
						const int last = m->columnCount() - 1; // GameListModel::Column_System
						for (int r = 0; r < rows; r++)
							systems += m->index(r, 2).data().toString() + QStringLiteral(" = ") + m->index(r, last).data().toString() +
								(view->isColumnHidden(last) ? QStringLiteral(" (column hidden)") : QString()) + QStringLiteral("; ");
					}
					Console.WriteLn("PSXR script: chips row %s: %s; %d rows listed: %s", bar->isVisible() ? "shown" : "hidden",
						shown.toUtf8().constData(), rows, systems.toUtf8().constData());
				}
			}
			else if (action == QLatin1String("bigpicture"))
			{
				// PSXR has no Big Picture: a page of it on the picture, now or after its own start, is a bug.
				if (arg == QLatin1String("start"))
					g_emu_thread->startFullscreenUI(false);
				if (arg == QLatin1String("init"))
					MTGS::RunOnGSThread([] { ImGuiManager::InitializeFullscreenUI(); }); // as an achievement's message does
				QTimer::singleShot(1500, qApp, [] {
					const bool shown = g_emu_thread->isRunningFullscreenUI() || FullscreenUI::HasActiveWindow();
					Console.WriteLn("PSXR script: Big Picture %s (its UI %s)", shown ? "SHOWS: FAILED" : "is not there: ok",
						FullscreenUI::IsInitialized() ? "ready for messages" : "not started");
				});
			}
			else if (action == QLatin1String("quit"))
			{
				for (QWidget* w : QApplication::topLevelWidgets())
				{
					if (w->inherits("MainWindow"))
						QMetaObject::invokeMethod(w, "requestExit", Qt::QueuedConnection, Q_ARG(bool, false));
				}
			}
		});
	}
}

#endif

// PSXR's menu for PCSX2's menu hotkeys (Escape), on any thread: the VR menu, open or shut. Flat has no menu over
// the picture: full screen ends, as Azahar VR's Escape does, and the window's menu bar is back.
void OpenMenu()
{
	QMetaObject::invokeMethod(qApp, [] {
		PSXR::VR::VrShell* shell = PsxrDesktop::IsFlat() ? nullptr : PsxrVrHost::Shell();
		Console.WriteLn("PSXR: the menu hotkey: %s", shell ? "the VR menu" : "out of full screen");
		if (shell)
			shell->ToggleMenu();
		else if (PsxrCoreHost::Running())
			PsxrCoreHost::SetFullscreen(false);
		else if (QtHost::IsVMValid())
			g_emu_thread->setFullscreen(false, true);
	}, Qt::QueuedConnection);
}

std::unique_ptr<QtIniBackend> s_backend;
// Flat as the store has it, for readers that may hold PCSX2's settings lock (VMManager's settings
// load: the store takes that lock when it first reads PCSX2.ini, so they never wait on the store).
std::atomic<bool> s_flat{true};
// Flat for this session only: VR was asked for and no runtime or headset answered. Never saved,
// so the next start tries VR again; Flat ticked and unticked tries again now.
std::atomic<bool> s_flat_fallback{false};
int s_flat_subscription = 0;
std::unique_ptr<IniSettingsStore> s_store;
std::unique_ptr<PSXR::VR::QtUi::StoreBridge> s_bridge;
int s_cpu_subscription = 0;

// PSXR next-picture: Use All CPU Cores, as Azahar's citra_qt.cpp applies it (once the window is
// up, and on each change): every thread of the program on every online CPU or the session's. Then
// PCSX2 places its emulation threads again as on boot (EE, VU1, GS, IOP; VMManager), since the
// line above set every thread, theirs too. Nothing happens where the session didn't narrow the
// CPUs (Common::CpuAffinity::Narrowed).
void ApplyCpuCores(bool all)
{
	if (!Common::CpuAffinity::Narrowed())
		return;
	Common::CpuAffinity::Apply(all);
	if (VMManager::HasValidVM())
		Host::RunOnCPUThread([] { VMManager::Internal::ReapplyThreadPlacement(); });
}
} // namespace

namespace PsxrDesktop
{
	PSXR::VR::SettingsStore* Store()
	{
		return s_store.get();
	}

	void Initialize()
	{
		s_backend = std::make_unique<QtIniBackend>();
		s_store = std::make_unique<IniSettingsStore>(*s_backend);
		PSXR::VR::UI::SetDefaults(*s_store);
		// The global VR values now, on this thread: later reads (the GS's, the XR thread's) never
		// wait for PCSX2's settings lock.
		s_flat = s_store->GetBool(PSXR::VR::Keys::kFlat, PSXR::VR::Keys::kFlatDefault);
		(void)s_store->GetString(PSXR::VR::Keys::kGameFolders, {});
		s_flat_subscription = s_store->Subscribe(PSXR::VR::Keys::kFlat, [](const std::string&, const PSXR::VR::SettingValue& v) {
			const bool* b = std::get_if<bool>(&v);
			s_flat = b && *b;
			if (!s_flat)
				s_flat_fallback = false; // the player asks for VR: try again
		});
		s_bridge = std::make_unique<PSXR::VR::QtUi::StoreBridge>(*s_store);
		// PSXR next-picture: Use All CPU Cores (Azahar: Apply, then the start note in the log)
		ApplyCpuCores(s_store->GetBool(PSXR::VR::Keys::kUseAllCpuCores, PSXR::VR::Keys::kUseAllCpuCoresDefault));
		if (const std::string& note = Common::CpuAffinity::StartNote(); !note.empty())
			Console.WriteLn("PSXR: %s", note.c_str());
		s_cpu_subscription = s_store->Subscribe(PSXR::VR::Keys::kUseAllCpuCores, [](const std::string&, const PSXR::VR::SettingValue& v) {
			const bool* b = std::get_if<bool>(&v);
			ApplyCpuCores(b ? *b : PSXR::VR::Keys::kUseAllCpuCoresDefault);
		});
		PsxrOnline::Start(*s_store); // before the shell and the pages: they show it
		PsxrAchievements::Start(*s_store);
		PSXR::VR::Games::SetChdReader(PSXR::VR::Mods::OpenChdSectors); // before the first scan
		PsxrVrHost::Initialize(*s_store);
		PsxrHooks::OpenMenu = OpenMenu; // no Big Picture from here on
		PsxrMemWarn::Start(); // PSXR next-memory
#ifdef PSXR_DESKTOP_TEST_DRIVER
		if (const char* script = std::getenv("PSXR_DESKTOP_SCRIPT"); script && *script)
			RunScript(QString::fromUtf8(script));
#endif
	}

	void Shutdown()
	{
		PsxrMemWarn::Stop(); // PSXR next-memory: no question while the game goes
		PsxrCoreHost::Shutdown(); // PSXR qt-cores: a PS1 or PSP game stops before the headset goes
		InputManager::SetGenericPadCallback({});
		InputManager::SetAutoPads({});
		InputManager::SetPadStatesCallback({});
		InputManager::SetPadsTaken({});
		InputManager::SetPadRumbles({});
		PsxrWindow::Stop(); // PSXR display
		PsxrFlatVr::Stop(); // PSXR next-visuals
		delete s_pad_nav;
		s_pad_nav = nullptr;
		PsxrVrHost::Shutdown();
		PsxrAchievements::Stop();
		PsxrOnline::Stop();
		if (s_store)
		{
			s_store->Unsubscribe(s_flat_subscription);
			s_store->Unsubscribe(s_cpu_subscription); // PSXR next-picture
		}
		s_bridge.reset();
		s_store.reset();
		s_backend.reset();
	}

	QWidget* CreateVrPage(QWidget* parent, const std::string& serial)
	{
		auto* page = new PSXR::VR::QtUi::VrPage(s_bridge.get(), serial, parent);
		page->Follow([] { return PsxrVrHost::MenuContext(); }); // the running game can turn out 3D while it is open
		return page;
	}

	void GameWindowOpened(const std::string& serial, SettingsInterface* sif)
	{
		std::scoped_lock lock{s_windows_mutex};
		s_game_windows[sif] = serial;
	}

	void GameWindowClosed(SettingsInterface* sif)
	{
		std::scoped_lock lock{s_windows_mutex};
		s_game_windows.erase(sif);
	}

	void GameSettingsReloaded(const std::string& serial)
	{
		if (s_store && !serial.empty())
			s_store->Reload(serial, "VR");
	}

	void GameListFoldersChanged()
	{
		if (s_store)
			s_store->Reload({}, "GameList");
	}

	void AddMenuActions(QMenu* view_menu)
	{
		if (!s_bridge)
			return;
		// The pad navigator for every Qt window, the main one being the menu bar's.
		if (!s_pad_nav)
		{
			s_pad_nav = new PSXR::VR::QtUi::PadNav(view_menu->parentWidget() ? view_menu->parentWidget()->window() : nullptr, qApp);
			InputManager::SetGenericPadCallback(OnPad);
			InputManager::SetAutoPads(AutoPadAllowed);
			InputManager::SetPadStatesCallback(OnPadStates);
			InputManager::SetPadRumbles([](const std::string& device) {
				return !PsxrVrHost::Active() || PSXR::VR::Input::TheGamepads().IsInUse(device);
			});
			InputManager::SetPadsTaken([] {
				return PsxrVrHost::Active() && PSXR::VR::Input::TheGamepads().menu_open.load(std::memory_order_relaxed);
			});
			// PSXR display: the main window in the headset (Azahar's FrameMirror).
			PsxrWindow::Start(view_menu->parentWidget() ? view_menu->parentWidget()->window() : nullptr);
			// PSXR next-visuals: Menu held 3 s in Flat asks "Switch to VR?".
			PsxrFlatVr::Start(view_menu->parentWidget() ? view_menu->parentWidget()->window() : nullptr);
		}
		view_menu->addSeparator();
		QAction* flat = view_menu->addAction(QCoreApplication::translate("PsxrDesktop", "Flat"));
		flat->setObjectName(QStringLiteral("actionPsxrFlat"));
		flat->setCheckable(true);
		flat->setChecked(IsFlat());
		// The table's tooltip for the row (owner 2026-12-09).
		const QString tip = QString::fromStdString(PSXR::VR::UI::GetSettingRow(PSXR::VR::UI::SettingId::Flat).tooltip);
		flat->setToolTip(tip);
		flat->setStatusTip(tip);
		QObject::connect(flat, &QAction::toggled, [](bool on) { SetFlat(on); });
		QObject::connect(s_bridge.get(), &PSXR::VR::QtUi::StoreBridge::changed, flat, [flat](const QString& key) {
			if (key == QLatin1String(PSXR::VR::Keys::kFlat))
			{
				const QSignalBlocker block(flat);
				flat->setChecked(IsFlat());
			}
		});
	}

	bool IsFlat()
	{
		return s_flat || s_flat_fallback;
	}

	void FallBackToFlat()
	{
		s_flat_fallback = true;
	}

	void SetFlat(bool flat)
	{
		if (!flat && s_flat_fallback.exchange(false))
			PsxrVrHost::FollowFlat(); // the store may say VR already: try the headset again now
		if (s_store)
			s_store->Set(PSXR::VR::Keys::kFlat, flat);
	}

	void ToggleImmersiveMode()
	{
		PsxrVrHost::ToggleImmersiveMode();
	}

	bool VrAvailable()
	{
		return PsxrVrHost::Available();
	}

	void GameChanged(const std::string& serial)
	{
		PsxrVrHost::GameChanged(serial);
	}
} // namespace PsxrDesktop
