// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pad on pcsx2-qt's VR page (offscreen): Azahar's sweep over every tab (opens, fits, the D-pad
// reaches every control), then the steps themselves: the D-pad moves the focus with a ring round
// it, A (let go) presses, the bumpers change tabs, B closes a dialog.
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include <cstdio>

#include "vr/menu/menu_settings.h"
#include "vr/qt/pad_nav.h"
#include "vr/qt/pad_sweep.h"
#include "vr/qt/settings_page.h"
#include "vr/qt/store_bridge.h"
#include "vr/qt/vr_page.h"
#include "vr/settings_keys.h"

using namespace PSXR::VR;
using namespace PSXR::VR::UI;
using namespace PSXR::VR::QtUi;

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(cond)                                                        \
  do                                                                       \
  {                                                                        \
    ++g_checks;                                                            \
    if (!(cond))                                                           \
    {                                                                      \
      ++g_failed;                                                          \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                      \
  } while (0)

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
}  // namespace

int main(int argc, char** argv)
{
  QApplication app(argc, argv);
  MemorySettingsStore store;
  SetDefaults(store);
  StoreBridge bridge(store);

  // ---- The sweep: the global page and a game's, every tab ----
  int pages = 0;
  for (const std::string game : {std::string(), std::string("SLUS-20946")})
  {
    QWidget window;
    window.setWindowTitle(QStringLiteral("VR"));
    auto* layout = new QVBoxLayout(&window);
    auto* page = new VrPage(&bridge, game, &window);
    layout->addWidget(page);
    window.resize(1000, 720);
    window.move(0, 0);
    window.show();
    window.activateWindow();
    Wait(100);
    for (const SweepPage& p : SweepPages(&window, game.empty() ? QStringLiteral("VR") : QStringLiteral("VR (game)"), {},
                                         QRect(0, 0, 1280, 800)))
    {
      std::printf("%s\n", p.Describe().toUtf8().constData());
      CHECK(p.Passed());
      CHECK(p.total > 0);
      ++pages;
    }
  }
  CHECK(pages == 8);  // Position, Controls, Stats and Settings, global and for a game

  // ---- The steps ----
  QWidget window;
  auto* layout = new QVBoxLayout(&window);
  auto* page = new VrPage(&bridge, {}, &window);
  layout->addWidget(page);
  window.resize(1000, 720);
  window.show();
  window.activateWindow();
  Wait(100);
  PadNav nav(&window);
  auto* flat = qobject_cast<QAbstractButton*>(page->FindControl(SettingId::Flat));
  CHECK(flat != nullptr);
  flat->setFocus();
  Wait(20);
  // A, let go: the box is ticked, the store has it.
  nav.Apply(NavAction::Accept);
  Wait(300); // animateClick
  CHECK(store.GetBool(Keys::kFlat, false));
  CHECK(nav.Ring() && nav.Ring()->isVisible());
  // Down: off the box to the next row (Flat 3D's first choice), the ring follows.
  nav.Apply(NavAction::Down);
  Wait(30);
  QWidget* focus = window.focusWidget();
  CHECK(focus && focus != flat);
  CHECK(focus && page->PageOf(SettingId::Flat3D) && page->PageOf(SettingId::Flat3D)->isAncestorOf(focus));
  CHECK(nav.Ring() && nav.Ring()->geometry().contains(focus->mapTo(&window, focus->rect().center())));
  // Right: the next choice in the row; A picks it.
  if (auto* b = qobject_cast<QAbstractButton*>(window.focusWidget()))
    std::printf("down: %s at %d,%d %dx%d visible %d\n", b->text().toUtf8().constData(), b->mapTo(&window, QPoint(0, 0)).x(),
                b->mapTo(&window, QPoint(0, 0)).y(), b->width(), b->height(), b->isVisible());
  nav.Apply(NavAction::Right);
  Wait(30);
  if (auto* b = qobject_cast<QAbstractButton*>(window.focusWidget()))
    std::printf("right: %s\n", b->text().toUtf8().constData());
  nav.Apply(NavAction::Accept);
  Wait(300);
  CHECK(store.GetInt(Keys::kFlat3D, -1) == Keys::kFlat3DSideBySide);
  // The bumpers: the next tab and back.
  const int tab = page->Tabs()->currentIndex();
  nav.Apply(NavAction::NextTab);
  Wait(30);
  CHECK(page->Tabs()->currentIndex() == tab + 1);
  nav.Apply(NavAction::PrevTab);
  Wait(30);
  CHECK(page->Tabs()->currentIndex() == tab);
  // A click: the mouse leads, the ring goes.
  {
    const QPoint at = flat->rect().center();
    QMouseEvent press(QEvent::MouseButtonPress, at, flat->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(flat, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, at, flat->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(flat, &release);
  }
  Wait(30);
  CHECK(!nav.Ring()->isVisible());
  // B: a dialog in front closes.
  QDialog dialog(&window);
  dialog.setModal(true);
  auto* ok = new QPushButton(QStringLiteral("OK"), &dialog);
  (void)ok;
  dialog.show();
  dialog.activateWindow();
  Wait(50);
  CHECK(nav.Target() == &dialog);
  nav.Apply(NavAction::Back);
  Wait(50);
  CHECK(!dialog.isVisible());

  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
