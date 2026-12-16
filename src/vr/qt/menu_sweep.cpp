// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: see menu_sweep.h. Azahar VR's frame_menu_sweep.cpp (c00087c07) with PCSX2's names:
// its settings window and page list (pad_sweep.h's SweepPages for Azahar's CheckPages), PCSX2's
// actions that are only listed, VR passed in, B tried first.

#include "vr/qt/menu_sweep.h"
#include "vr/qt/pad_nav.h"
#include "vr/qt/pad_sweep.h"
#include "vr/log.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QAction>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>

#include <vector>

namespace PSXR::VR::QtUi
{
namespace
{
struct Entry
{
    QString path;
    QAction* action;
};

void Collect(QMenu* menu, const QString& path, std::vector<Entry>& out) {
    for (QAction* a : menu->actions()) {
        if (a->isSeparator()) {
            continue;
        }
        const QString name =
            path + QStringLiteral(" > ") + QString(a->text()).remove(QLatin1Char('&'));
        if (a->menu()) {
            Collect(a->menu(), name, out);
        } else {
            out.push_back({name, a});
        }
    }
}

/// Why an action is only listed: it quits, deletes, downloads, opens another program, reaches
/// the internet or changes the app's mode. Empty: it is tried. Azahar's words, then PCSX2's.
QString Skipped(const QString& path) {
    static const char* const kWords[] = {
        "Exit",       "Quit",      "Remove",  "Delete",        "Uninstall",    "Update",
        "Download",   "Check for", "Report",  "Compatibility", "Public",       "Lobby",
        "Folder",     "Restart",   "Website", "FAQ",           "Discord",      "GitHub",
        "Ko-fi",      "Donate",    "Upload",  "Emerald",       "Recent Files", "Load State",
        "Save State", "Autosave",  "Quick",   "Debug >",       "Clear",        "Open Log",
        "Switch to",  "Stop",      "Reset",   "Close Room",    "Leave Room",
        // PCSX2's: its own other interface, the VM, a disc drive, a file manager, dumps and
        // recordings, its web pages, the mode switch (PSXR's View > Flat), its log settings,
        // Window Size (10x Scale makes the main window larger than the screen for the rest).
        "Big Picture", "Shut Down", "Directory", "Dump",       "Recording",    "Forums",
        "Repository",  "Server",    "Flat",      "Fullscreen", "Software Rendering",
        "Start Disc",  "From Device", "Console", "Log Window", "Logging",
        "Debugger",    "Window Size",
    };
    for (const char* w : kWords) {
        if (path.contains(QLatin1String(w), Qt::CaseInsensitive)) {
            return QString::fromLatin1(w);
        }
    }
    const QString extra = qEnvironmentVariable("PSXR_TEST_MENU_SWEEP_SKIP");
    for (const QString& w : extra.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (path.contains(w, Qt::CaseInsensitive)) {
            return w;
        }
    }
    return {};
}

void Wait(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
    }
}

QString Describe(QWidget* w, QMainWindow* main, bool vr) {
    QString out = QString::fromLatin1(w->metaObject()->className());
    if (!w->windowTitle().isEmpty()) {
        out += QStringLiteral(" \"") + w->windowTitle() + QLatin1Char('"');
    }
    const QRect screen = main->screen() ? main->screen()->availableGeometry() : QRect();
    const QRect win = w->frameGeometry();
    // VR keeps its windows off the screen (they show on the VR panel): only the size counts.
    bool fits = win.width() <= screen.width() && win.height() <= screen.height();
    if (!vr) {
        fits = fits && screen.contains(win);
        if (auto* box = w->findChild<QDialogButtonBox*>(); box && box->isVisible()) {
            fits = fits && screen.contains(QRect(box->mapToGlobal(QPoint(0, 0)), box->size()));
        }
    }
    int total = 0;
    QStringList missed;
    const int reached = PadNav::Reachable(w, &total, &missed);
    out += QStringLiteral("; %1x%2 at %6,%7 on %8x%9 at %10,%11 %3; pad reaches %4/%5")
               .arg(win.width())
               .arg(win.height())
               .arg(fits ? QStringLiteral("fits") : QStringLiteral("DOES NOT FIT"))
               .arg(reached)
               .arg(total)
               .arg(win.x())
               .arg(win.y())
               .arg(screen.width())
               .arg(screen.height())
               .arg(screen.x())
               .arg(screen.y());
    if (!missed.isEmpty()) {
        out += QStringLiteral(" (MISSES ") + missed.mid(0, 10).join(QStringLiteral(", ")) +
               (missed.size() > 10 ? QStringLiteral(", ...") : QString()) + QLatin1Char(')');
    }
    return out;
}

/// The settings window's pages (Azahar's CheckPages for its Configure).
void CheckPages(QWidget* window) {
    for (const SweepPage& p : SweepPages(window, QStringLiteral("Settings"),
                                         QStringLiteral("settingsCategory"))) {
        VR_LOG_INFO("%s", p.Describe().toUtf8().constData());
    }
}
} // namespace

void MenuSweep(QMainWindow* main, const QString& dir, const std::function<void()>& back, bool vr) {
    std::vector<Entry> entries;
    for (QAction* top : main->menuBar()->actions()) {
        if (top->menu() && top->isVisible()) {
            Collect(top->menu(), QString(top->text()).remove(QLatin1Char('&')), entries);
        }
    }
    const bool list_only = !qEnvironmentVariable("PSXR_TEST_MENU_SWEEP_LIST").isEmpty();
    int n = 0;
    int windows = 0, closed_by_b = 0, fit = 0;
    for (const Entry& e : entries) {
        n++;
        const QString skip = Skipped(e.path);
        if (list_only || !e.action->isEnabled() || !e.action->isVisible() || !skip.isEmpty()) {
            VR_LOG_INFO("xr test: sweep %02d %s (%s): %s", n, e.path.toUtf8().constData(),
                        e.action->objectName().toUtf8().constData(),
                        !e.action->isVisible()   ? "hidden"
                        : !e.action->isEnabled() ? "disabled"
                        : !skip.isEmpty()        ? ("listed only (" + skip + ")").toUtf8().constData()
                                                 : "listed");
            continue;
        }
        QSet<QWidget*> before;
        for (QWidget* w : QApplication::topLevelWidgets()) {
            if (w->isVisible()) {
                before.insert(w);
            }
        }
        QStringList found;
        int shot = 0;
        // Each new window is checked, pictured and closed; a window that opens another as it
        // closes (a question) gets its turn on the next round. PSXR: the pad's B first.
        const auto inspect = [&] {
            for (QWidget* w : QApplication::topLevelWidgets()) {
                if (!w->isVisible() || before.contains(w) || w == main ||
                    w->objectName() == QStringLiteral("framePadFocusRing") ||
                    w->windowType() == Qt::ToolTip || w->windowType() == Qt::Popup) {
                    continue;
                }
                QString line = Describe(w, main, vr);
                windows++;
                fit += line.contains(QStringLiteral(" fits;")) ? 1 : 0;
                if (w->inherits("SettingsWindow")) {
                    CheckPages(w);
                }
                w->grab().save(QStringLiteral("%1/sweep-%2-%3.png")
                                   .arg(dir)
                                   .arg(n, 2, 10, QLatin1Char('0'))
                                   .arg(shot++));
                if (back) {
                    w->activateWindow();
                    Wait(100);
                    back();
                    Wait(400);
                }
                if (!w->isVisible()) {
                    line += QStringLiteral("; B closes it");
                    closed_by_b++;
                } else {
                    line += QStringLiteral("; B DOES NOT CLOSE IT");
                    if (auto* d = qobject_cast<QDialog*>(w)) {
                        d->reject();
                    } else {
                        w->close();
                    }
                }
                found.push_back(line);
            }
        };
        QTimer watch;
        watch.setInterval(1500);
        QObject::connect(&watch, &QTimer::timeout, inspect);
        watch.start();
        e.action->trigger(); // may not return until its dialog closes (the timer closes it)
        Wait(1600);
        inspect();
        if (e.action->isCheckable()) {
            e.action->trigger(); // back as it was
            Wait(800);
            inspect();
        }
        watch.stop();
        VR_LOG_INFO("xr test: sweep %02d %s (%s): %s", n, e.path.toUtf8().constData(),
                    e.action->objectName().toUtf8().constData(),
                    found.isEmpty() ? "no window" : found.join(QStringLiteral(" | ")).toUtf8().constData());
    }
    VR_LOG_INFO("xr test: sweep done, %d actions, %d windows (%d fit, %d closed by B)", n, windows,
                fit, closed_by_b);
}
}  // namespace PSXR::VR::QtUi
