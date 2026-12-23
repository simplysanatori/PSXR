// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The VR page's Online tab with the pad (offscreen), against the fake servers of vr/online/tests
// (fake_servers.py --run): the key and the server typed with the pad's keyboard, the code, the
// games, a download, a search and signing out; every control reached with the D-pad on each page.
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>

#include "vr/menu/menu_settings.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/online/romm_session.h"
#include "vr/qt/online_page.h"
#include "vr/qt/pad_keyboard.h"
#include "vr/qt/pad_nav.h"
#include "vr/qt/store_bridge.h"
#include "vr/qt/vr_page.h"

using namespace PSXR::VR;
using namespace PSXR::VR::QtUi;
namespace RomM = PSXR::VR::Online::RomM;
namespace fs = std::filesystem;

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
bool Wait(const std::function<bool()>& until, int ms = 15000)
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

void Rest(int ms)
{
  Wait([] { return false; }, ms);
}

void Sweep(QWidget* window, const char* page)
{
  int total = 0;
  QStringList missed;
  const int reached = PadNav::Reachable(window, &total, &missed);
  std::printf("%s: the pad reaches %d of %d\n", page, reached, total);
  for (const QString& m : missed)
    std::printf("  missed: %s\n", m.toUtf8().constData());
  CHECK(reached == total && total > 0);
}

/// The button by the pad: focused, then A.
void Press(PadNav& nav, QPushButton* button)
{
  button->setFocus();
  Rest(20);
  nav.Apply(NavAction::Accept);
  Rest(200); // animateClick
}

/// The dialog's text with the pad: A on the field, its key grid, OK there, then the dialog's own.
void Type(PadNav& nav, const std::string& text, bool secret)
{
  QWidget* dialog = QApplication::activeModalWidget();
  CHECK(dialog != nullptr);
  auto* field = dialog ? dialog->findChild<QLineEdit*>() : nullptr;
  CHECK(field != nullptr);
  if (!field)
    return;
  CHECK((field->echoMode() == QLineEdit::Password) == secret);
  CHECK(dialog->focusWidget() == field);
  nav.Apply(NavAction::Accept);
  Rest(100);
  auto* keys = qobject_cast<PadKeyboard*>(QApplication::activeModalWidget());
  CHECK(keys != nullptr);
  if (!keys)
    return;
  auto* typed = keys->findChild<QLineEdit*>();
  CHECK(typed && (typed->echoMode() == QLineEdit::Password) == secret);
  typed->setText(QString::fromStdString(text));
  for (QPushButton* b : keys->findChildren<QPushButton*>())
    if (b->text() == QLatin1String("OK"))
    {
      Press(nav, b);
      break;
    }
  CHECK(Wait([&] { return QApplication::activeModalWidget() == dialog; }, 2000));
  CHECK(field->text().toStdString() == text);
  for (QPushButton* b : dialog->findChildren<QPushButton*>())
    if (b->isDefault())
    {
      Press(nav, b);
      break;
    }
  CHECK(Wait([] { return QApplication::activeModalWidget() == nullptr; }, 2000));
}

bool Shows(const QWidget* page, const std::string& text)
{
  for (const QLabel* label : page->findChildren<QLabel*>())
    if (label->isVisible() && label->text().toStdString() == text)
      return true;
  return false;
}
}  // namespace

int main(int argc, char** argv)
{
  const char* romm = std::getenv("PSXR_FAKE_ROMM");
  const char* grid = std::getenv("PSXR_FAKE_GRID");
  if (!romm || !grid)
  {
    std::printf("run by fake_servers.py --run\n");
    return 2;
  }
  QApplication app(argc, argv);
  Online::SetTestHosts(std::string("romm.test=") + romm + ",www.steamgriddb.com=" + grid + ",cdn2.steamgriddb.com=" + grid);
  Online::SetTestProxy("socks5h://127.0.0.1:1");
  char temp[] = "/tmp/psxr-qt-online-XXXXXX";
  const fs::path root = ::mkdtemp(temp);
  fs::create_directories(root / "library");
  Online::SetDataDir((root / "data").string());
  std::atomic<int> rescans{0};
  RomM::Host host;
  host.version = "test";
  host.folders = [&] { return std::vector<RomM::Folder>{{(root / "library").string(), true}}; };
  host.rescan = [&] { rescans++; };

  MemorySettingsStore store;
  UI::SetDefaults(store);
  StoreBridge bridge(store);
  {
    VrPage without(&bridge, {});
    CHECK(without.Tabs()->count() == 4); // no session, no tab
  }
  RomM::Init(host);
  {
    VrPage game(&bridge, "SLUS-20946");
    CHECK(game.Tabs()->count() == 4); // not a game's
  }
  {
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* vr = new VrPage(&bridge, {}, &window);
    layout->addWidget(vr);
    window.resize(1000, 720);
    window.show();
    window.activateWindow();
    CHECK(vr->Tabs()->count() == 5 && vr->Tabs()->tabText(4) == QLatin1String("Online"));
    PadNav nav(&window);
    vr->Tabs()->setCurrentIndex(3);
    vr->Tabs()->tabBar()->setFocus();
    nav.Apply(NavAction::NextTab); // the bumper, then down to the first row
    Rest(50);
    auto* page = window.findChild<OnlinePage*>();
    CHECK(page && page->isVisible());
    nav.Apply(NavAction::Down);
    CHECK(window.focusWidget() == page->KeyButton());
    nav.Apply(NavAction::Down);
    CHECK(window.focusWidget() == page->ServerButton());

    CHECK(!page->GamesButton()->isEnabled());
    CHECK(page->GamesButton()->toolTip().contains(QLatin1String("Add a server first.")));
    Sweep(&window, "Online");
    // The key: typed as dots, kept in its file, off again.
    Press(nav, page->KeyButton());
    Type(nav, "sgdb_FAKE_key_00000001", true);
    CHECK(Online::SteamGridDbKey() == "sgdb_FAKE_key_00000001");
    CHECK(Wait([&] { return page->KeyButton()->text() == QLatin1String("Remove"); }, 2000));
    CHECK(Wait([&] { return Shows(page, "SteamGridDB Key Saved"); }, 2000));
    Press(nav, page->KeyButton());
    CHECK(Online::SteamGridDbKey().empty() && page->KeyButton()->text() == QLatin1String("Add"));

    // The server, allowed on its page: signed in.
    Press(nav, page->ServerButton());
    Type(nav, "romm.test", false);
    CHECK(Wait([] { return RomM::GetView().signed_in; }));
    CHECK(Wait([&] { return page->GamesButton()->text() == QLatin1String("Browse"); }, 2000));
    CHECK(page->ServerButton()->toolTip().contains(QLatin1String("romm.test.")));
    // Its games.
    Press(nav, page->GamesButton());
    CHECK(page->OnGames());
    CHECK(Wait([&] { return page->RowButton(0)->isVisible(); }));
    CHECK(Shows(page, "1 / " + std::to_string(RomM::GetView().Pages())));
    CHECK(window.focusWidget() && window.focusWidget()->isVisible());
    Sweep(&window, "RomM games");
    window.grab().save(QString::fromStdString((fs::temp_directory_path() / "psxr-qt-online.png").string()));
    // PSP's: the first, one in a .ZIP, downloaded and unpacked into the games folder, then "In Games".
    for (QPushButton* b : page->findChildren<QPushButton*>())
      if (b->text() == QLatin1String("PSP"))
        Press(nav, b);
    CHECK(Wait([] { const auto v = RomM::GetView(); return v.console == RomM::PSP && v.games.size() == 2; }));
    Rest(250);
    Press(nav, page->RowButton(0));
    CHECK(Wait([&] { return rescans > 0; }));
    CHECK(Wait([&] { return page->RowButton(0)->text() == QLatin1String("In Games"); }, 3000));
    CHECK(!page->RowButton(0)->isEnabled());
    CHECK(window.focusWidget() && window.focusWidget()->isVisible() && window.focusWidget()->isEnabled());
    CHECK(fs::exists(root / "library/PSP/Boxed Three (USA)/Boxed Three (USA).cso"));
    // Search, and all of them again.
    Press(nav, page->SearchButton());
    Type(nav, "zzz", false);
    CHECK(Wait([&] { return Shows(page, "No Games Found"); }));
    CHECK(page->SearchButton()->text() == QLatin1String("Clear Search"));
    Press(nav, page->SearchButton());
    CHECK(Wait([] { return RomM::GetView().games.size() == 2; }));
    // Signed out: the first page; then the code shows while the server waits for the player.
    Press(nav, page->SignOutButton());
    CHECK(!page->OnGames() && !RomM::GetView().signed_in);
    CHECK(page->GamesButton()->text() == QLatin1String("Sign In"));
    OnlineLibrary::HttpRequest wait;
    wait.url = "https://romm.test/test/set?answer=wait";
    Online::OnlineRequest(wait);
    Press(nav, page->GamesButton());
    CHECK(Wait([&] { return !RomM::GetView().code.empty(); }));
    Rest(250);
    CHECK(Shows(page, "Code") && Shows(page, RomM::GetView().code) && Shows(page, "Address"));
    Sweep(&window, "Sign In to RomM");
    wait.url = "https://romm.test/test/set?answer=approve";
    Online::OnlineRequest(wait);
    // Allowed: the games by themselves.
    CHECK(Wait([&] { return page->RowButton(0)->isVisible(); }));
  }
  RomM::Shutdown();
  fs::remove_all(root);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
