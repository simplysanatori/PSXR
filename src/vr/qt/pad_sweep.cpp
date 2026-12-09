// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR desktop: after Azahar VR's FrameMenuSweep::CheckPages (46c7a78ba).

#include "vr/qt/pad_sweep.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtGui/QScreen>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QWidget>

#include "vr/qt/pad_nav.h"

namespace PSXR::VR::QtUi
{
namespace
{
void Wait(int ms)
{
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(2);
  }
}

// The biggest visible tab widget whose tabs hold `inner` (or any, with no inner).
QTabWidget* Tabs(QWidget* window)
{
  QTabWidget* tabs = nullptr;
  int best = 0;
  for (auto* t : window->findChildren<QTabWidget*>())
  {
    const int size = t->width() * t->height();
    if (t->isVisible() && size > best)
    {
      best = size;
      tabs = t;
    }
  }
  return tabs;
}

SweepPage Check(QWidget* window, const QString& name, QRect screen)
{
  SweepPage page;
  page.name = name;
  if (screen.isEmpty())
    screen = window->screen() ? window->screen()->availableGeometry() : QRect(0, 0, 1280, 800);
  const QRect win = window->frameGeometry();
  page.width = win.width();
  page.height = win.height();
  page.fits = win.width() <= screen.width() && win.height() <= screen.height() && screen.contains(win);
  if (auto* box = window->findChild<QDialogButtonBox*>(); box && box->isVisible())
    page.fits = page.fits && screen.contains(QRect(box->mapToGlobal(QPoint(0, 0)), box->size()));
  page.reached = PadNav::Reachable(window, &page.total, &page.missed);
  return page;
}
}  // namespace

QString SweepPage::Describe() const
{
  QString out = QStringLiteral("xr test: sweep page %1; %2x%3 %4; pad reaches %5/%6")
                    .arg(name)
                    .arg(width)
                    .arg(height)
                    .arg(fits ? QStringLiteral("fits") : QStringLiteral("DOES NOT FIT"))
                    .arg(reached)
                    .arg(total);
  if (!missed.isEmpty())
    out += QStringLiteral(" (MISSES ") + missed.mid(0, 6).join(QStringLiteral(", ")) +
           (missed.size() > 6 ? QStringLiteral(", ...") : QString()) + QLatin1Char(')');
  return out;
}

std::vector<SweepPage> SweepPages(QWidget* window, const QString& what, const QString& list_name,
                                  const QRect& screen)
{
  std::vector<SweepPage> out;
  auto* list = list_name.isEmpty() ? nullptr : window->findChild<QListWidget*>(list_name);
  const int rows = list ? list->count() : 1;
  for (int r = 0; r < rows; r++)
  {
    QString name = what;
    if (list)
    {
      if (list->isRowHidden(r))
        continue;
      list->setCurrentRow(r);
      Wait(60);
      name += QStringLiteral(" > ") + list->item(r)->text();
    }
    QTabWidget* tabs = Tabs(window);
    const int n = tabs ? tabs->count() : 1;
    for (int t = 0; t < n; t++)
    {
      QString page_name = name;
      if (tabs)
      {
        if (!tabs->isTabVisible(t) || !tabs->isTabEnabled(t))
          continue;
        tabs->setCurrentIndex(t);
        Wait(60);
        page_name += QStringLiteral(" > ") + tabs->tabText(t);
      }
      out.push_back(Check(window, page_name, screen));
    }
  }
  return out;
}
}  // namespace PSXR::VR::QtUi
