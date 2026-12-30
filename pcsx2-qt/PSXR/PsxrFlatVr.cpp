// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: see PsxrFlatVr.h.

#include "PsxrFlatVr.h"
#include "PsxrCoreHost.h"
#include "PsxrDesktop.h"
#include "PsxrVrHost.h"
#include "frame_log.h"

#include "QtHost.h"

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/SIO/Pad/Pad.h"
#include "pcsx2/SIO/Pad/PadDualshock2.h"
#include "pcsx2/VMManager.h"

#include "frame_xr/input/flat_vr_hold.h"

#include <atomic>
#include <chrono>

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QWidget>

namespace
{
QPointer<QWidget> s_main;
QPointer<QTimer> s_timer;
std::atomic<uint32_t> s_down{0};
std::atomic<bool> s_asking{false};
std::atomic<uint32_t> s_answering{0}; // the button that answered, until it is let go
FrameXr::Input::FlatVrHold s_hold; // the Qt thread
bool s_was_active = false;
QPointer<QMessageBox> s_prompt;
bool s_paused_game = false; // the game this question paused
bool s_answered = false; // the question closed: the game goes on once the answer is let go
bool s_answered_yes = false;

constexpr uint32_t Bit(GenericInputBinding b)
{
	return 1u << static_cast<uint32_t>(b);
}

// Azahar's mapper (input/mapper.h menu_tap_max_ns, start_pulse_ns): a Menu press under 0.3 s is
// Start, sent as it is let go, for 0.1 s; the game sees nothing of a longer one, let go early or
// not, nor of one with a bumper or View pressed meanwhile (the VR / flat chord being formed).
constexpr int64_t kMenuTapMaxNs = 300'000'000;
constexpr int kStartPulseMs = 100;
std::atomic<bool> s_menu_down{false};
std::atomic<bool> s_menu_cancelled{false};
std::atomic<int64_t> s_menu_since{0};
std::atomic<bool> s_pulsing{false};
std::atomic<unsigned> s_pulse_seq{0};

int64_t NowNs()
{
	return std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The game's Start on controller 1, as PCSX2's bindings set it (PsxrVrHost::TestPress): the PS1
// or PSP slot reads it there too. The Qt thread; set on the thread that polls the pads, after the
// button's own release, which would end the pulse as it starts.
void SetStart(bool down)
{
	if (PsxrCoreHost::Running() || VMManager::HasValidVM())
		Host::RunOnCPUThread([value = down ? 1.0f : 0.0f] { Pad::SetControllerState(0, PadDualshock2::PAD_START, value); });
}

void StartPulse()
{
	if (!PsxrCoreHost::Running() && !VMManager::HasValidVM())
		return;
	const unsigned seq = ++s_pulse_seq;
	s_pulsing = true;
	LOG_INFO(Frontend, "xr: flat: Menu tapped: Start");
	SetStart(true);
	QTimer::singleShot(kStartPulseMs, qApp, [seq] {
		if (s_pulse_seq.load() == seq && s_pulsing.exchange(false))
			SetStart(false);
	});
}

// Azahar asks only in Flat (not with VR on or asked for), and PSXR's Flat only with a headset at
// hand (the status bar's VR button).
bool Active()
{
	return PsxrDesktop::IsFlat() && PsxrDesktop::VrAvailable();
}

void HoldGame()
{
	if (PsxrCoreHost::Running())
	{
		if (!PsxrCoreHost::Paused())
		{
			PsxrCoreHost::SetPaused(true);
			s_paused_game = true;
		}
	}
	else if (VMManager::HasValidVM() && VMManager::GetState() == VMState::Running)
	{
		g_emu_thread->setVMPaused(true);
		s_paused_game = true;
	}
}

void ReleaseGame()
{
	if (!s_paused_game)
		return;
	s_paused_game = false;
	if (PsxrCoreHost::Running())
		PsxrCoreHost::SetPaused(false);
	else if (VMManager::HasValidVM())
		g_emu_thread->setVMPaused(false);
}

// After the answer, once A or B is let go (the game never sees the press that answered): No goes
// back to the game, Yes goes on in VR.
void AfterAnswer()
{
	if (!s_answered || s_answering.load() != 0)
		return;
	s_answered = false;
	ReleaseGame();
	if (s_answered_yes)
	{
		QTimer::singleShot(0, qApp, [] {
			if (PsxrDesktop::IsFlat())
				PsxrDesktop::SetFlat(false);
		});
	}
}

// Azahar's FrameVrPrompt (Open): its own kind of question box, clicked or answered with A (Yes)
// and B (No). Yes is the switch; nothing else asks from Flat with the controller.
void Prompt(bool from_game)
{
	if (!Active())
	{
		s_asking = false;
		return;
	}
	if (!s_prompt)
	{
		auto* box = new QMessageBox(QMessageBox::Question, QObject::tr("Switch to VR"),
			QObject::tr("Switch to VR?"), QMessageBox::Yes | QMessageBox::No, s_main);
		box->setInformativeText(QObject::tr("A: Yes    B: No"));
		box->setDefaultButton(QMessageBox::Yes);
		box->setEscapeButton(QMessageBox::No);
		box->setAttribute(Qt::WA_DeleteOnClose);
		QObject::connect(box, &QMessageBox::finished, box, [box](int) {
			const bool yes = box->clickedButton() == box->button(QMessageBox::Yes);
			s_asking = false;
			LOG_INFO(Frontend, "xr: flat: Switch to VR? {}", yes ? "Yes" : "No");
			s_answered = true;
			s_answered_yes = yes;
			QTimer::singleShot(0, qApp, [] { AfterAnswer(); }); // once the box is gone
		});
		s_prompt = box;
		if (from_game)
			HoldGame();
		box->open();
	}
	s_asking = true;
	s_prompt->raise();
	s_prompt->activateWindow();
}

// Azahar's FrameVrPrompt (Yes, No): A or B while the question shows.
void Answer(bool yes)
{
	if (!s_prompt)
	{
		s_asking = false;
		return;
	}
	LOG_INFO(Frontend, "xr: flat: Switch to VR? {}", yes ? "A: Yes" : "B: No");
	s_prompt->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
}

// Azahar's FlatFrame, Menu's part: held 3 s asks (the game list or a game), never a switch
// without the question. A bumper or View with Menu (the VR / flat chord being formed) cancels the
// press, and so does one that starts while the question shows.
void Tick()
{
	AfterAnswer();
	if (!Active())
	{
		s_was_active = false;
		if (s_prompt)
			s_prompt->done(QMessageBox::No); // VR already
		return;
	}
	if (!s_was_active)
	{
		s_was_active = true;
		s_hold.Reset(); // back in Flat, Menu counts once it was let go
	}
	const uint32_t down = s_down.load();
	const bool menu = (down & Bit(GenericInputBinding::Start)) != 0;
	const bool chord_part = (down & (Bit(GenericInputBinding::L1) | Bit(GenericInputBinding::R1) |
										Bit(GenericInputBinding::Select))) != 0;
	const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	if (s_hold.Update(menu, chord_part, false, s_asking.load(), now_ns) ==
		FrameXr::Input::FlatVrHold::Event::AskVr)
	{
		const bool from_game = PsxrVrHost::GameRunning();
		LOG_INFO(Frontend, "xr: flat: Menu held 3 s: asking Switch to VR?{}",
			from_game ? " (No: back to the game)" : "");
		Prompt(from_game);
	}
}
} // namespace

namespace PsxrFlatVr
{
	void Start(QWidget* main_window)
	{
		if (s_timer || !main_window)
			return;
		s_main = main_window;
		s_timer = new QTimer(main_window);
		s_timer->setInterval(16);
		QObject::connect(s_timer, &QTimer::timeout, main_window, [] { Tick(); });
		s_timer->start();
	}

	void Stop()
	{
		if (s_prompt)
			s_prompt->done(QMessageBox::No);
		delete s_timer;
		s_timer = nullptr;
	}

	bool SetPad(uint32_t down)
	{
		// A or B pressed while the question shows (one held when it opened is let go first).
		const uint32_t pressed = down & ~s_down.exchange(down);
		if (s_menu_down.load() && (pressed & (Bit(GenericInputBinding::L1) | Bit(GenericInputBinding::R1) |
											  Bit(GenericInputBinding::Select))))
			s_menu_cancelled = true;
		const uint32_t answering = s_answering.fetch_and(down); // the answer let go: no longer taken
		const bool taken = s_asking.load() || answering != 0;
		if (!s_asking.load())
			return taken;
		const bool yes = (pressed & Bit(GenericInputBinding::Cross)) != 0;
		const bool no = (pressed & Bit(GenericInputBinding::Circle)) != 0;
		if (yes || no)
		{
			s_answering |= pressed & (Bit(GenericInputBinding::Cross) | Bit(GenericInputBinding::Circle));
			QMetaObject::invokeMethod(qApp, [yes] { Answer(yes); }, Qt::QueuedConnection);
		}
		return taken;
	}

	bool MenuButton(bool pressed)
	{
		if (!Active())
		{
			s_menu_down = false;
			return false;
		}
		if (pressed)
		{
			s_menu_down = true;
			s_menu_cancelled = false;
			s_menu_since = NowNs();
			if (s_pulsing.exchange(false)) // Menu again ends the pulse
			{
				++s_pulse_seq;
				QMetaObject::invokeMethod(qApp, [] { SetStart(false); }, Qt::QueuedConnection);
			}
			return true;
		}
		if (s_menu_down.exchange(false) && !s_menu_cancelled.load() && !s_asking.load() &&
			NowNs() - s_menu_since.load() < kMenuTapMaxNs)
			QMetaObject::invokeMethod(qApp, [] { StartPulse(); }, Qt::QueuedConnection);
		return true;
	}

	bool TakesPad()
	{
		return s_asking.load() || s_answering.load() != 0;
	}
} // namespace PsxrFlatVr
