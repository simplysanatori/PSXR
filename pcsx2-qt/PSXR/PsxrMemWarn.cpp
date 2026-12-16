// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: see PsxrMemWarn.h. The dialog is Azahar VR's FrameMakeMemoryDialog
// (citra_qt/frame_memwarn.cpp, release/v1.6.0-rc3 c00087c07); the rest follows citra_qt.cpp's
// FrameMemoryEvent and FrameMemoryAnswer, with PSXR's two kinds of game (PS2 in PCSX2, PS1 and PSP
// on a libretro core: PsxrCoreHost).

#include "PsxrMemWarn.h"
#include "PsxrCoreHost.h"
#include "PsxrVrHost.h"
#include "MainWindow.h"
#include "QtHost.h"
#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/GS/Renderers/HW/GSTextureReplacements.h"
#include "vr/log.h"
#include "vr/mods/mods_service.h"
#include "vr/mods/preload_budget.h"
#include "vr/shell/mem_warn.h"
#include "vr/shell/vr_shell.h"

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QVBoxLayout>

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>

namespace
{
	namespace MW = FrameXr::MemWatch;
	namespace PB = PSXR::VR::Mods::PreloadBudget;
	using ull = unsigned long long;

	constexpr int kMemoryTextures = 11;
	constexpr int kMemoryResume = 12;
	constexpr int kMemoryStop = 13;

	std::unique_ptr<PSXR::VR::MemWarn> s_watch;
	// Flat's question (the VR one is the shell's): asked, and whether it paused the game
	bool s_asking = false;
	bool s_resume = false;
	QPointer<QDialog> s_dialog;

	bool SlotRunning()
	{
		return PsxrCoreHost::Running();
	}
	bool Ps2Running()
	{
		return !SlotRunning() && VMManager::HasValidVM();
	}

	/// Azahar's HeldBytesHint: what the game's custom textures hold. PS2: PCSX2's replacement
	/// cache. A PS1 or PSP core gives no number: as Azahar's other cores, no Turn Off Custom
	/// Textures for them.
	u64 TextureBytes()
	{
		if (!Ps2Running() || !GSConfig.LoadTextureReplacements)
			return 0;
		return GSTextureReplacements::GetReplacementCacheBytes();
	}

	/// Azahar's FrameMemoryTexturesOff: off for this game only, not saved (the mods service), back
	/// with the next game. The memory 2 s and 6 s after, for the log. Any thread.
	void TexturesOff()
	{
		const u64 before = s_watch ? s_watch->ReadNow().Used() : 0;
		VR_LOG_INFO("memwarn: custom textures off for this game (%llu MiB in use)", static_cast<ull>(before >> 20));
		PSXR::VR::Mods::TexturesOffForMemory();
		QtHost::RunOnUIThread([before] {
			for (const int s : {2, 6})
			{
				QTimer::singleShot(s * 1000, [before, s] {
					if (!s_watch)
						return;
					const MW::Sample now = s_watch->ReadNow();
					VR_LOG_INFO("memwarn: %d s after Turn Off Custom Textures: %llu MiB in use (was %llu MiB; RAM "
								"%llu MiB, page cache %llu MiB, swap %llu MiB)",
						s, static_cast<ull>(now.Used() >> 20), static_cast<ull>(before >> 20),
						static_cast<ull>(now.current >> 20), static_cast<ull>(now.cache >> 20),
						static_cast<ull>(now.swap >> 20));
				});
			}
		});
	}

	/// Azahar's FrameMakeMemoryDialog: the headline, the supporting text, and the buttons at the
	/// end: Stop Game, Resume, then Turn Off Custom Textures when they are on (the main one last).
	QDialog* MakeDialog(QWidget* parent, const MW::PauseText& t)
	{
		auto* d = new QDialog(parent);
		d->setWindowTitle(QString::fromStdString(t.title));
		auto* layout = new QVBoxLayout(d);
		layout->setContentsMargins(24, 24, 24, 16);
		layout->setSpacing(12);
		auto* headline = new QLabel(QString::fromStdString(t.title));
		QFont hf = headline->font();
		hf.setPointSizeF(hf.pointSizeF() * 1.5);
		headline->setFont(hf);
		layout->addWidget(headline);
		auto* body = new QLabel(QString::fromStdString(t.body));
		body->setWordWrap(true);
		layout->addWidget(body);
		layout->addStretch(1);
		auto* buttons = new QHBoxLayout;
		buttons->addStretch(1);
		const auto add = [&](const std::string& label, int code) {
			auto* b = new QPushButton(QString::fromStdString(label));
			b->setFlat(true);
			b->setAutoDefault(false);
			QObject::connect(b, &QPushButton::clicked, d, [d, code] { d->done(code); });
			buttons->addWidget(b);
			return b;
		};
		add(t.stop, kMemoryStop);
		QPushButton* resume = add(t.resume, kMemoryResume);
		QPushButton* main = resume;
		if (!t.textures.empty())
			main = add(t.textures, kMemoryTextures);
		main->setDefault(true);
		layout->addLayout(buttons);
		d->setMinimumWidth(520);
		return d;
	}

	/// Azahar's FrameMemoryAnswer, Flat's half (the shell has the headset's).
	void Answer(int choice)
	{
		if (!s_asking)
			return;
		s_asking = false;
		const bool resume = std::exchange(s_resume, false);
		if (choice == kMemoryStop)
		{
			VR_LOG_INFO("memwarn: Stop Game");
			if (SlotRunning())
				PsxrCoreHost::Stop();
			else if (VMManager::HasValidVM())
				g_emu_thread->shutdownVM(false); // no state written at the limit (Azahar's quit autosave waits too)
			return;
		}
		if (choice == kMemoryTextures)
		{
			VR_LOG_INFO("memwarn: Turn Off Custom Textures");
			TexturesOff();
		}
		else
		{
			VR_LOG_INFO("memwarn: Resume");
		}
		if (!resume)
			return;
		if (SlotRunning())
			PsxrCoreHost::SetPaused(false);
		else if (VMManager::HasValidVM())
			g_emu_thread->setVMPaused(false);
		VR_LOG_INFO("memwarn: the game goes on");
	}

	/// Azahar's FrameMemoryEvent (the GUI thread): in the headset the shell's toast and question;
	/// in Flat Level 1 on PCSX2's OSD (PS2) or the status bar (PS1, PSP) for 5 s, and Level 2's
	/// dialog, which pauses the game.
	void Event(MW::Action action, u64 used, u64 max)
	{
		const bool slot = SlotRunning();
		const bool ps2 = Ps2Running();
		if (!slot && !ps2)
			return; // only a game is paused or saved; the watch's log has the numbers
		const u64 texture_bytes = TextureBytes();
		if (PsxrVrHost::Active())
		{
			if (PSXR::VR::VrShell* shell = PsxrVrHost::Shell())
			{
				shell->MemoryEvent(action, used, max, texture_bytes,
					texture_bytes ? std::function<void()>(TexturesOff) : std::function<void()>());
				return;
			}
		}
		if (action == MW::Action::Warn)
		{
			if (s_asking)
				return;
			const std::string text = MW::WarnText(used, max);
			VR_LOG_INFO("memwarn: shown: %s", text.c_str());
			if (ps2)
				Host::AddKeyedOSDMessage("PSXRMemWarn", text, Host::OSD_INFO_DURATION);
			else if (g_main_window)
				g_main_window->statusBar()->showMessage(QString::fromStdString(text), 5000);
			return;
		}
		if (action != MW::Action::Pause || s_asking)
			return;
		s_asking = true;
		const bool textures = MW::TexturesMatter(texture_bytes, max);
		VR_LOG_INFO("memwarn: custom textures hold %llu MiB%s", static_cast<ull>(texture_bytes >> 20),
			textures ? "" : ": not worth turning off");
		const MW::PauseText t = MW::MakePauseText(used, max, textures);
		VR_LOG_WARNING("memwarn: paused: %s: %s", t.title.c_str(), t.body.c_str());
		if (slot && !PsxrCoreHost::Paused())
		{
			PsxrCoreHost::SetPaused(true);
			s_resume = true;
		}
		else if (ps2 && VMManager::GetState() == VMState::Running)
		{
			g_emu_thread->setVMPaused(true);
			s_resume = true;
		}
		QDialog* d = MakeDialog(g_main_window, t);
		d->setAttribute(Qt::WA_DeleteOnClose);
		s_dialog = d;
		QObject::connect(d, &QDialog::finished, [d](int code) {
			if (s_dialog == d)
				s_dialog = nullptr;
			Answer(code);
		});
		d->open();
		// Test driver: PSXR_TEST_MEMWARN_ANSWER="textures|resume|stop:SECONDS" (as the shell's)
		if (const char* env = std::getenv("PSXR_TEST_MEMWARN_ANSWER"))
		{
			const std::string a = env;
			const size_t colon = a.find(':');
			const std::string word = a.substr(0, colon);
			const int ms = colon == std::string::npos ? 0 : static_cast<int>(std::atof(a.c_str() + colon + 1) * 1000);
			QTimer::singleShot(ms, [word] {
				if (!s_asking || !s_dialog)
					return;
				VR_LOG_INFO("memwarn test: answered %s", word.c_str());
				s_dialog->done(word == "stop" ? kMemoryStop : word == "textures" ? kMemoryTextures : kMemoryResume);
			});
		}
	}

	/// Azahar's PreloadSkipped(stopped): in the headset a toast, else PCSX2's OSD for 5 s.
	void PrecacheStopped(u32 loaded, u32 total, u64 bytes)
	{
		VR_LOG_WARNING("custom textures: precache stopped at %u of %u textures (%llu MiB): told the player \"%s\"",
			loaded, total, static_cast<ull>(bytes >> 20), PB::kStoppedToast);
		QtHost::RunOnUIThread([] {
			PSXR::VR::VrShell* shell = PsxrVrHost::Active() ? PsxrVrHost::Shell() : nullptr;
			if (shell)
				shell->ShowToast(PB::kStoppedToast, FrameXr::ToastTime::Long);
			else
				Host::AddKeyedOSDMessage("PSXRPreloadStopped", PB::kStoppedToast, Host::OSD_INFO_DURATION);
		});
	}
} // namespace

void PsxrMemWarn::Start()
{
	if (s_watch)
		return;
	s_watch = std::make_unique<PSXR::VR::MemWarn>([](MW::Action a, std::uint64_t used, std::uint64_t max) {
		QtHost::RunOnUIThread([a, used, max] { Event(a, used, max); });
	});
	// Azahar's preload stop: every few textures a precache loads, is there still room? (the system's
	// and the scope's: preload_budget.h ShouldStop, the same reserve as the Preload question's)
	GSTextureReplacements::SetPrecacheStopHooks(
		[] {
			const PB::Room room = PB::ReadRoom();
			const bool stop = PB::ShouldStop(room, PB::ReserveFromEnv());
			if (stop)
				VR_LOG_WARNING("custom textures: memory low during the precache (cgroup %lld of %lld MiB used, "
							   "MemAvailable %lld MiB)",
					static_cast<long long>(room.cgroup_used >> 20), static_cast<long long>(room.cgroup_limit >> 20),
					static_cast<long long>(room.available >> 20));
			return stop;
		},
		PrecacheStopped);
}

void PsxrMemWarn::Stop()
{
	GSTextureReplacements::SetPrecacheStopHooks({}, {});
	s_watch.reset();
}
