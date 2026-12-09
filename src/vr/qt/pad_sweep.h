// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR desktop: Azahar VR's menu sweep test driver (src/citra_qt/frame_menu_sweep.*, 46c7a78ba)
// for PSXR's Qt pages: every page of a window (each tab, each entry of its page list) opens, the
// window fits the screen with its buttons, and the pad's D-pad reaches every control on it.

#pragma once

#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <vector>

class QWidget;

namespace PSXR::VR::QtUi
{
struct SweepPage
{
  QString name;  ///< "<what> > <page> > <tab>"
  int width = 0, height = 0;
  bool fits = false;
  int reached = 0, total = 0;
  QStringList missed;
  bool Passed() const { return fits && reached == total; }
  /// "xr test: sweep page ..." as Azahar's log line.
  QString Describe() const;
};

/// Every tab of `window`'s tab widgets (the biggest one's, as Azahar), and with a page list
/// (`list_name`: a QListWidget's object name, pcsx2-qt's "settingsCategory") each of its entries.
/// `screen`: the screen to fit (empty: the window's own; the tests take 1280x800, the Steam Deck's
/// and a small laptop's).
std::vector<SweepPage> SweepPages(QWidget* window, const QString& what, const QString& list_name = {},
                                  const QRect& screen = {});
}  // namespace PSXR::VR::QtUi
