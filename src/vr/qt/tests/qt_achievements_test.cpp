// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Achievements page (offscreen) with the VR menu's Online tab beside it, against the made-up
// server of vr/achievements/tests (fake_ra.py --run): the sign-in by the dialog, the switches both
// ways, a game's list on both, an unlock, signing out; the D-pad reaches every control.
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTreeWidget>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>

#include "frame_xr/menu/md3.h"
#include "vr/achievements/achievements.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/online/romm_session.h"
#include "vr/qt/achievements_page.h"
#include "vr/qt/pad_nav.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"
#include "vr/shared_menu/menu_online.h"

using namespace PSXR::VR;
using namespace PSXR::VR::QtUi;
namespace Ach = PSXR::VR::Achievements;
namespace Menu = FrameXr::Menu;
using VrPage = PSXR::VR::SharedMenu::OnlinePage;

static int g_failed = 0;
#define CHECK(cond)                                                        \
  do                                                                       \
  {                                                                        \
    if (!(cond))                                                           \
    {                                                                      \
      ++g_failed;                                                          \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                      \
  } while (0)

static uint8_t g_ram[0x200000];

static bool Wait(const std::function<bool()>& until, int ms = 10000)
{
  QElapsedTimer t;
  t.start();
  while (!until())
  {
    if (t.elapsed() > ms)
      return false;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(2);
  }
  return true;
}

/// What the VR menu's page draws, a screen of the list at a time.
static bool InVr(VrPage& page, const std::string& text)
{
  Menu::MenuModel model;
  Menu::MenuView view;
  view.tab = Menu::Tab::Host;
  page.Fill(model, true);
  if (!model.host_page)
    return false;
  Menu::Kit kit(1.0f);
  frame_xr::ui::Canvas canvas;
  canvas.Init(static_cast<int>(Menu::kPanelW), static_cast<int>(Menu::kPanelH));
  const Menu::Rect pane{0, 0, Menu::kPanelW, Menu::kPanelH};
  std::vector<Menu::DrawnText> drawn;
  kit.RecordText(&drawn);
  kit.Begin(canvas);
  const auto hit = [](const Menu::Rect&, int) {};
  model.host_page->Draw(kit, view, pane, hit);
  model.host_page->DrawList(kit, view, {0, 0, Menu::kPanelW, 4000}, 0, hit);
  kit.RecordText(nullptr);
  return std::any_of(drawn.begin(), drawn.end(), [&](const Menu::DrawnText& d) { return d.text == text; });
}

int main(int argc, char** argv)
{
  const char* dir = std::getenv("PSXR_FAKE_RA_DIR");
  if (!dir)
  {
    std::printf("run by fake_ra.py --run\n");
    return 2;
  }
  QApplication app(argc, argv);
  Online::SetTestHosts(std::getenv("PSXR_FAKE_RA_HOSTS"));
  Online::SetDataDir(std::string(dir) + "/qt-data");
  MemorySettingsStore store;
  Online::RomM::Init({});
  Ach::Init({.version = "0.1.0", .settings = &store, .unlock_sound = std::string(dir) + "/one.cue", .hardcore_changed = {}});
  {
    AchievementsPage page(true);
    page.resize(900, 700);
    page.show();
    VrPage vr;
    CHECK(Wait([&] { return page.isVisible(); }));
    CHECK(page.AccountButton()->text() == QLatin1String("Sign In"));
    QCheckBox* const on = page.Switch(Keys::kAchievements);
    QCheckBox* const hardcore = page.Switch(Keys::kAchievementsHardcore);
    CHECK(on && hardcore && page.Switch(Keys::kAchievementSound) && page.Switch(Keys::kAchievementsEncore));
    CHECK(!on->isEnabled() && !hardcore->isEnabled() && !page.List()->isVisible());

    page.AccountButton()->click();
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    CHECK(dialog != nullptr);
    if (!dialog)
      return 1;
    const QList<QLineEdit*> fields = dialog->findChildren<QLineEdit*>();
    CHECK(fields.size() == 2 && fields[0]->echoMode() == QLineEdit::Normal && fields[1]->echoMode() == QLineEdit::Password);
    fields[0]->setText(QString::fromUtf8(std::getenv("PSXR_FAKE_RA_USER")));
    fields[1]->setText(QString::fromUtf8(std::getenv("PSXR_FAKE_RA_PASSWORD")));
    dialog->accept();
    CHECK(Wait([&] { return page.AccountButton()->text() == QLatin1String("Sign Out"); }));
    CHECK(on->isChecked() && on->isEnabled() && hardcore->isEnabled() && !hardcore->isChecked());
    CHECK(InVr(vr, "Sign Out"));

    // The switches both ways: the VR row's click shows here, this one's is the VR row's value.
    vr.Click({Menu::Id::HostItem, VrPage::PopUps});
    CHECK(Wait([&] { return !page.Switch(Keys::kAchievementPopUps)->isChecked(); }));
    page.Switch(Keys::kAchievementPopUps)->click();
    CHECK(store.GetBool(Keys::kAchievementPopUps, false));
    vr.Click({Menu::Id::HostItem, VrPage::UnlockSound});
    CHECK(!store.GetBool(Keys::kAchievementSound, true) && Wait([&] { return !page.Switch(Keys::kAchievementSound)->isChecked(); }));

    // A game: the list on both, and an unlock.
    Ach::Game game;
    game.console = Ach::Console::PS1;
    game.path = std::string(dir) + "/one.cue";
    game.read = [](uint32_t address, uint8_t* out, uint32_t bytes) -> uint32_t {
      if (address >= sizeof(g_ram))
        return 0;
      bytes = std::min<uint32_t>(bytes, sizeof(g_ram) - address);
      std::memcpy(out, g_ram + address, bytes);
      return bytes;
    };
    Ach::GameStarted(std::move(game));
    CHECK(Wait([&] {
      Ach::Frame();
      return page.List()->isVisible() && page.List()->topLevelItemCount() == 4;
    }));
    vr.Click({Menu::Id::HostItem, VrPage::ShowList});
    CHECK(vr.Showing() == VrPage::On::Achievements);
    CHECK(InVr(vr, "Test Game") && InVr(vr, "0 of 4 achievements, 0 of 41 pts") && InVr(vr, "Byte 104 reaches 3."));
    for (int i = 0; i < 5; i++)
      Ach::Frame();
    g_ram[0x100] = 5;
    Ach::Frame();
    CHECK(Wait([&] { return InVr(vr, "1 of 4 achievements, 5 of 41 pts"); }));
    CHECK(Wait([&] { return page.List()->topLevelItem(3)->text(0) == QLatin1String("First"); }));
    CHECK(!page.List()->topLevelItem(3)->icon(0).isNull());

    int total = 0;
    QStringList missed;
    const int reached = PadNav::Reachable(&page, &total, &missed);
    std::printf("the pad reaches %d of %d\n", reached, total);
    for (const QString& m : missed)
      std::printf("  missed: %s\n", m.toUtf8().constData());
    CHECK(reached == total && total > 0);

    Ach::GameStopped();
    CHECK(Wait([&] { return !page.List()->isVisible(); }));
    CHECK(InVr(vr, "Account") && vr.Showing() == VrPage::On::First);
    page.AccountButton()->click();
    CHECK(Wait([&] { return page.AccountButton()->text() == QLatin1String("Sign In"); }));
    CHECK(InVr(vr, "Sign In") && !on->isEnabled());
  }
  Ach::Shutdown();
  Online::RomM::Shutdown();
  std::printf("%d failed\n", g_failed);
  return g_failed ? 1 : 0;
}
