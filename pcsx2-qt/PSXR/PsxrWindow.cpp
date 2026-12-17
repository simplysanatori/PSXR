// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrWindow.h"
#include "PsxrDesktop.h"
#include "PsxrVrHost.h"
#include "PsxrFlatVr.h"
#include "frame_mirror.h"
#include "frame_log.h"

#include "vr/shell/vr_shell.h"
#include "vr/qt_mirror/window_panel.h"
#include "vr/covers/cover_feed.h"
#include "vr/covers/frame_covers.h"
#include "common/cover_strings.h"
#include "pcsx2/Host.h"
#include "common/Console.h"
#include "pcsx2-qt/MainWindow.h"
#include "pcsx2-qt/QtHost.h"
#include "pcsx2/VMManager.h"

#include "pcsx2/Input/InputManager.h"

#include <chrono>

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtGui/QAction>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QAbstractItemView>
#include <QtCore/QItemSelectionModel>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QWidget>

namespace
{
QPointer<FrameMirror> s_mirror;
QPointer<QWidget> s_main; // PSXR next-picture: pcsx2-qt's MainWindow (its Help > About)
QPointer<QTimer> s_follow;
bool s_vr = false;
bool s_game = false;
// Azahar's status bar buttons: "VR" in Flat with a headset at hand, "FLAT" in VR (on the window
// in the headset); one press switches, as the chord does.
QPointer<QPushButton> s_vr_button;
QPointer<QPushButton> s_flat_button;
// Azahar's Flat game list (controls.cpp FlatFrame): read 60 times a second while it may take
// the pad.
QPointer<QTimer> s_flat_list;
unsigned s_flat_pad = 0;
bool s_flat_takes = false;

bool FlatListWanted()
{
	return s_mirror && PsxrDesktop::IsFlat() && PsxrDesktop::VrAvailable() && !PsxrVrHost::GameRunning();
}

// PSXR: the list has the pad while the main window's focus is on it (or on nothing yet); on the
// system chips above it, or anything else, PadNav has it.
bool ListHasPad()
{
	QAbstractItemView* view = s_mirror ? s_mirror->ListView() : nullptr;
	if (!view || !view->isVisible())
		return false;
	QWidget* focus = view->window()->focusWidget();
	return !focus || focus == view || view->isAncestorOf(focus);
}

// The first game highlighted: Up from there goes to the chips (PadNav), as PadNav's own Up from
// the first row does.
bool ListAtTop()
{
	QAbstractItemView* view = s_mirror ? s_mirror->ListView() : nullptr;
	if (!view || !view->selectionModel())
		return false;
	const QModelIndex current = view->currentIndex();
	return current.isValid() && current.row() == 0 && view->selectionModel()->isRowSelected(0, current.parent());
}

void FlatListTick()
{
	const auto held = [](GenericInputBinding b) { return (s_flat_pad >> static_cast<unsigned>(b)) & 1u; };
	const float stick_y = held(GenericInputBinding::LeftStickUp) ? 1.0f :
	                      held(GenericInputBinding::LeftStickDown) ? -1.0f : 0.0f;
	const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	const bool up = held(GenericInputBinding::DPadUp) || held(GenericInputBinding::LeftStickUp);
	const bool any = up || held(GenericInputBinding::DPadDown) || held(GenericInputBinding::LeftStickDown);
	bool allowed = ListHasPad() && !(up && ListAtTop());
	// The press that brought the focus back to the list (PadNav's Down from the chips) is not a
	// step of the list too: it waits until that direction is let go.
	static bool s_was_allowed = false;
	static bool s_hold_off = false;
	if (allowed && !s_was_allowed && any)
		s_hold_off = true;
	if (!any)
		s_hold_off = false;
	s_was_allowed = allowed;
	allowed = allowed && !s_hold_off && !PsxrFlatVr::TakesPad(); // next-visuals: the question has the pad
	s_flat_takes = FlatListWanted() &&
		PSXR::VR::WindowPanel::FlatListFrame(held(GenericInputBinding::DPadUp), held(GenericInputBinding::DPadDown),
			stick_y, held(GenericInputBinding::Cross), now_ns, allowed);
}

QPushButton* SwitchButton(QStatusBar* bar, const QString& text, bool flat)
{
	auto* button = new QPushButton(text, bar);
	button->setObjectName(QStringLiteral("PsxrSwitchStatusBarButton"));
	button->setFocusPolicy(Qt::NoFocus);
	button->setFlat(true);
	button->setStyleSheet(QStringLiteral("QPushButton { font-weight: bold; color: #1a9fff; }"));
	button->setVisible(false);
	QObject::connect(button, &QPushButton::clicked, [flat] {
		LOG_INFO(Frontend, "xr: the status bar's {} button", flat ? "FLAT" : "VR");
		PsxrDesktop::SetFlat(flat);
	});
	bar->addPermanentWidget(button);
	return button;
}

void AddSwitchButtons(QWidget* main)
{
	auto* window = qobject_cast<QMainWindow*>(main);
	QStatusBar* bar = window ? window->statusBar() : nullptr;
	if (!bar)
		return;
	s_vr_button = SwitchButton(bar, QStringLiteral("VR"), false);
	s_flat_button = SwitchButton(bar, QStringLiteral("FLAT"), true);
}

// Right of Volume, as Azahar has it: PCSX2 takes its game's widgets off the status bar and puts
// them back at its end as a game starts and stops, so the shown button goes back to the end.
void KeepAtEnd(QPushButton* button)
{
	auto* bar = qobject_cast<QStatusBar*>(button->parentWidget());
	if (!bar || !button->isVisible())
		return;
	for (QWidget* w : bar->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
	{
		if (w != button && w->isVisible() && !w->inherits("QSizeGrip") && w->x() > button->x())
		{
			bar->removeWidget(button);
			bar->addPermanentWidget(button);
			button->show();
			return;
		}
	}
}

void ShowSwitchButtons()
{
	const bool flat = PsxrDesktop::IsFlat();
	if (s_vr_button)
	{
		s_vr_button->setVisible(flat && PsxrDesktop::VrAvailable());
		KeepAtEnd(s_vr_button);
	}
	if (s_flat_button)
	{
		s_flat_button->setVisible(!flat);
		KeepAtEnd(s_flat_button);
	}
}

// What the mirror follows, as Azahar's GMainWindow tells it (citra_qt.cpp: SetVrShowing on each
// switch, SetGameRunning as a game starts and stops). Checked often rather than at each of
// PCSX2's and the PS1/PSP slot's own places: a game is running for the mirror when the VR shell
// has one (its window is not shown then).
void Follow()
{
	ShowSwitchButtons();
	if (!s_mirror)
		return;
	if (FlatListWanted() != (s_flat_list && s_flat_list->isActive()))
	{
		if (!s_flat_list)
		{
			s_flat_list = new QTimer(s_mirror);
			s_flat_list->setInterval(16);
			QObject::connect(s_flat_list, &QTimer::timeout, s_mirror, [] { FlatListTick(); });
		}
		if (FlatListWanted())
			s_flat_list->start();
		else
		{
			s_flat_list->stop();
			s_flat_takes = false;
		}
	}
	const bool vr = PsxrVrHost::Active();
	if (vr != s_vr)
	{
		s_vr = vr;
		// The shell went with VR (Switch to Flat, the bumpers) and the menu with it: the mirror's
		// in-game menu shuts too (Azahar's DestroyXr: the menu's placement and window go).
		if (!vr && s_mirror->MenuOpen())
			s_mirror->SetMenuOpen(false);
		LOG_INFO(Frontend, "xr: PSXR's window: {}", vr ? "VR" : "Flat");
		s_mirror->SetVrShowing(vr);
	}
	const bool game = PsxrVrHost::GameRunning();
	if (game != s_game)
	{
		s_game = game;
		LOG_INFO(Frontend, "xr: PSXR's window: {}", game ? "a game runs" : "no game");
		// Azahar's game stop: an open in-game menu shuts with the game.
		if (!game && s_mirror->MenuOpen())
			s_mirror->SetMenuOpen(false);
		s_mirror->SetGameRunning(game);
	}
}
} // namespace

namespace PsxrWindow
{
	void Start(QWidget* main_window)
	{
		if (s_mirror || !main_window || !FrameMirror::Wanted())
			return;
		QPointer<QWidget> main = main_window;
		s_main = main_window; // PSXR next-picture: About
		QTimer::singleShot(0, main_window, [main] {
			if (!main || s_mirror)
				return;
			AddSwitchButtons(main);
			s_mirror = new FrameMirror(main);
			// B with nothing open in the in-game menu (Azahar's SetCloseMenuHandler).
			s_mirror->SetCloseMenuHandler([] {
				if (PSXR::VR::VrShell* shell = PsxrVrHost::Shell())
					shell->CloseMenu();
			});
			// The mirror starts as in VR (Azahar's start state): Flat at once if not.
			s_vr = true;
			s_game = false;
			Follow();
			s_follow = new QTimer(s_mirror);
			s_follow->setInterval(100);
			QObject::connect(s_follow, &QTimer::timeout, s_mirror, [] { Follow(); });
			s_follow->start();
		});
	}

	void Stop()
	{
		delete s_mirror;
		s_mirror = nullptr;
	}

	void SetMenuOpen(bool open)
	{
		Follow(); // the game as the shell has it, before the menu
		if (s_mirror)
			s_mirror->SetMenuOpen(open);
	}

	void ShowInMenu()
	{
		if (s_mirror && s_mirror->MenuOpen())
			s_mirror->SetMenuWindow(true);
	}

	void ShowAbout()
	{
		if (s_mirror && s_mirror->MenuOpen())
			s_mirror->SetMenuWindow(true);
		// Azahar: QTimer::singleShot(0, ...) after SetMenuWindow; MainWindow's own Help > About.
		if (s_main)
		{
			LOG_INFO(Frontend, "xr: in-game menu: About (pcsx2-qt's, in PSXR's window)");
			QMetaObject::invokeMethod(s_main.data(), "onAboutActionTriggered", Qt::QueuedConnection);
		}
	}

	void ShowSettings()
	{
		if (s_mirror && s_mirror->MenuOpen())
			s_mirror->SetMenuWindow(true);
		// Azahar's OnConfigure after SetMenuWindow: here MainWindow's own Settings action.
		if (QAction* settings = s_main ? s_main->findChild<QAction*>(QStringLiteral("actionSettings")) : nullptr)
		{
			LOG_INFO(Frontend, "xr: in-game menu: More Settings (pcsx2-qt's, in PSXR's window)");
			QMetaObject::invokeMethod(settings, "trigger", Qt::QueuedConnection);
		}
	}

	// Azahar's GMainWindow::FrameMenuRequest AddGameFolder: Qt's own dialog in the window, which
	// shows it in VR (the system's would be out of sight), then back to the menu.
	void AddGameFolder()
	{
		if (!s_mirror || !s_mirror->MenuOpen())
			return;
		s_mirror->SetMenuWindow(true);
		QTimer::singleShot(0, s_mirror, [] {
			QWidget* owner = g_main_window; // Azahar's: the main window owns it
			const QString dir = QFileDialog::getExistingDirectory(owner, QObject::tr("Select Directory"), QDir::homePath(),
				QFileDialog::ShowDirsOnly | QFileDialog::DontUseNativeDialog);
			if (!dir.isEmpty())
			{
				// Azahar's AddGameDirectory: once, not its subfolders.
				const std::string spath = QDir::toNativeSeparators(QDir::cleanPath(dir)).toStdString();
				const auto has = [&spath](const char* key) {
					for (const std::string& p : Host::GetBaseStringListSetting("GameList", key))
					{
						if (p == spath)
							return true;
					}
					return false;
				};
				if (has("Paths") || has("RecursivePaths"))
				{
					Console.Warning("PSXR: Add Folder: %s is in the game folders already", spath.c_str());
				}
				else
				{
					Host::AddBaseValueToStringList("GameList", "Paths", spath.c_str());
					Host::CommitBaseSettingChanges();
					Console.WriteLn("PSXR: Add Folder: %s", spath.c_str());
					PsxrDesktop::GameListFoldersChanged(); // the Games tab's library scans it
					if (g_main_window && VMManager::HasValidVM())
					{
						// A PS2 game holds the disc reader: PCSX2's list is read again once it stops
						// (now its "in use" error box would come up over the menu).
						QObject::connect(g_emu_thread, &EmuThread::onVMStopped, g_main_window,
							[] { g_main_window->refreshGameList(false, false); }, Qt::SingleShotConnection);
					}
					else if (g_main_window)
					{
						g_main_window->refreshGameList(false, true);
					}
				}
			}
			else
			{
				Console.WriteLn("PSXR: Add Folder: none chosen");
			}
			if (s_mirror)
				s_mirror->SetMenuWindow(false); // back to the menu
		});
	}

	// Azahar's FrameCoverCommand Own and FrameGames::UseOwnImage: Qt's image dialog in the window;
	// a PNG or JPEG up to kMaxOwnBytes, decoded here (PSXR's cover reader takes 8-bit PNG only, so
	// the picture is kept as one), then the feed keeps it as the game's own cover.
	void UseOwnImage(const std::string& path)
	{
		namespace Covers = PSXR::VR::Covers;
		namespace Text = Common::CoverText;
		if (!s_mirror || !s_mirror->MenuOpen())
			return;
		s_mirror->SetMenuWindow(true);
		QTimer::singleShot(0, s_mirror, [path] {
			QWidget* owner = g_main_window; // Azahar's: the main window owns it
			const QString file = QFileDialog::getOpenFileName(owner, QString::fromUtf8(Text::kOwnPick), QDir::homePath(),
				QStringLiteral("PNG, JPEG (*.png *.jpg *.jpeg)"), nullptr, QFileDialog::DontUseNativeDialog);
			if (!file.isEmpty())
			{
				QFile f(file);
				QString why;
				QByteArray png;
				if (f.size() > static_cast<qint64>(Covers::kMaxOwnBytes))
				{
					why = QString::fromUtf8(Text::kOwnTooLarge);
				}
				else
				{
					const QByteArray bytes = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
					QBuffer in;
					in.setData(bytes);
					QImageReader reader(&in);
					const QSize size = reader.size();
					const QByteArray format = reader.format().toLower();
					// Kept no bigger than a tile needs: a photo as a PNG would pass kMaxOwnBytes.
					if (size.isValid() && (size.width() > 1024 || size.height() > 1024))
						reader.setScaledSize(size.scaled(1024, 1024, Qt::KeepAspectRatio));
					const QImage image = size.isValid() && (format == "png" || format == "jpeg" || format == "jpg") ?
											 reader.read().convertToFormat(QImage::Format_RGBA8888) :
											 QImage{};
					QBuffer out(&png);
					if (image.isNull() || !out.open(QIODevice::WriteOnly) || !image.save(&out, "PNG"))
						why = QString::fromUtf8(Text::kOwnNotImage);
				}
				if (!why.isEmpty())
				{
					Console.Warning("PSXR: Use My Own Image: %s: %s", file.toUtf8().constData(), why.toUtf8().constData());
					if (PSXR::VR::VrShell* shell = PsxrVrHost::Shell())
						shell->ShowToast(why.toStdString(), FrameXr::ToastTime::Long);
				}
				else
				{
					Console.WriteLn("PSXR: Use My Own Image: %s (%d bytes as PNG)", file.toUtf8().constData(), static_cast<int>(png.size()));
					Covers::UseOwnImage(path, png.toStdString());
				}
			}
			if (s_mirror)
				s_mirror->SetMenuWindow(false); // back to the menu
		});
	}

	void Back()
	{
		if (s_mirror)
			s_mirror->Back();
	}

	bool ListTakesPad()
	{
		return s_mirror && s_mirror->ListTakesPad();
	}

	bool Started()
	{
		return s_mirror != nullptr;
	}

	bool FlatTakesList(bool up)
	{
		return s_flat_takes && FlatListWanted() && ListHasPad() && !(up && ListAtTop());
	}

	void SetFlatPad(unsigned down)
	{
		s_flat_pad = down;
	}
} // namespace PsxrWindow
