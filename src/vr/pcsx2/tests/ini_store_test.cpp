// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The settings store in PCSX2's INI files: values land in PCSX2.ini and the game's INI and come
// back in a new store; and (with Qt) pcsx2-qt's VR page on it has every row of the table, and a
// change on either side (the Qt widgets, the VR menu) shows on the other and is in the INI.
// Offscreen (QT_QPA_PLATFORM=offscreen).

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include "INISettingsInterface.h"
#include "vr/menu/menu_settings.h"
#include "vr/pcsx2/ini_settings_store.h"
#include "vr/settings_keys.h"

#ifdef PSXR_HAVE_QT_PAGES
#include <QtCore/QCoreApplication>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QSlider>
#include <QtWidgets/QTabWidget>

#include "vr/menu/menu_controller.h"
#include "vr/menu/vr_menu.h"
#include "vr/qt/edit_controls_page.h"
#include "vr/qt/settings_page.h"
#include "vr/qt/store_bridge.h"
#include "vr/qt/vr_page.h"
#endif

using namespace PSXR::VR;
using namespace PSXR::VR::UI;
using PSXR::VR::Pcsx2::IniBackend;
using PSXR::VR::Pcsx2::IniSettingsStore;
#ifdef PSXR_HAVE_QT_PAGES
using namespace PSXR::VR::QtUi;
#endif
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
// PCSX2.ini and gamesettings/<game>.ini in a folder, read and written from disk each time (as
// pcsx2-qt's backend does for a game whose Properties window is shut).
class FileBackend final : public IniBackend
{
public:
  explicit FileBackend(fs::path dir_) : dir(std::move(dir_)) {}

  fs::path PathOf(const std::string& game) const
  {
    return game.empty() ? dir / "PCSX2.ini" : dir / "gamesettings" / (game + ".ini");
  }

  void Read(const std::string& game, const std::function<void(const SettingsInterface&)>& read) override
  {
    const fs::path path = PathOf(game);
    if (!fs::exists(path))
      return;
    INISettingsInterface ini(path.string());
    ini.Load();
    read(ini);
    ++reads;
  }

  void Write(const std::string& game, std::function<void(SettingsInterface&)> write) override
  {
    const fs::path path = PathOf(game);
    fs::create_directories(path.parent_path());
    INISettingsInterface ini(path.string());
    ini.Load();
    write(ini);
    ini.Save();
    ++writes;
  }

  // What the file says now.
  std::string Text(const std::string& game, const char* section, const char* key) const
  {
    INISettingsInterface ini(PathOf(game).string());
    ini.Load();
    std::string out;
    return ini.GetStringValue(section, key, &out) ? out : std::string("<none>");
  }

  fs::path dir;
  int reads = 0;
  int writes = 0;
};

#ifdef PSXR_HAVE_QT_PAGES
void Pump()
{
  for (int i = 0; i < 3; ++i)
    QCoreApplication::processEvents();
}

// The VR menu's click on a widget: on the item (and index), at `fx` across it.
std::vector<MenuEvent> Click(MenuController& menu, MenuItem item, int index, float fx = 0.5f)
{
  for (const MenuWidget& w : VrMenu::Layout(menu.State()))
  {
    if (w.item == item && (index < 0 || w.index == index))
    {
      const FrameXr::Menu::Rect r = w.control.W() > 0.0f ? w.control : w.rect;
      const float x = r.x0 + r.W() * fx;
      menu.Pointer(x, r.Cy(), true);
      return menu.Pointer(x, r.Cy(), false);
    }
  }
  std::printf("no VR widget %d/%d\n", static_cast<int>(item), index);
  ++g_failed;
  return {};
}
#endif

void StoreChecks(const fs::path& dir)
{
  // ---- Keys ----
  std::string game, section, name;
  CHECK(IniSettingsStore::SplitKey("VR/screen_distance", &game, &section, &name) && game.empty() &&
        section == "VR" && name == "screen_distance");
  CHECK(IniSettingsStore::SplitKey("Game/SLUS-20946/VR/aspect_ratio", &game, &section, &name) &&
        game == "SLUS-20946" && section == "VR" && name == "aspect_ratio");
  CHECK(!IniSettingsStore::SplitKey("nosection", &game, &section, &name));
  CHECK(!IniSettingsStore::SplitKey("Game/X/nosection", &game, &section, &name));

  FileBackend files(dir);
  {
    IniSettingsStore store(files);
    SetDefaults(store);
    int told = 0;
    const int sub = store.Subscribe(Keys::kScreenDistance, [&](const std::string&, const SettingValue&) { ++told; });
    // A default is not written.
    CHECK(store.GetDouble(Keys::kScreenDistance, -1.0) == Keys::kScreenDistanceDefault);
    CHECK(files.writes == 0);
    WriteSetting(store, SettingId::Distance, 3.5, Scope::Global, {});
    CHECK(told == 1);
    CHECK(files.Text({}, "VR", "screen_distance") == "3.5");
    WriteSetting(store, SettingId::Distance, 3.5, Scope::Global, {}); // the same again: nobody told
    CHECK(told == 1);
    store.Unsubscribe(sub);
    // A switch, a choice, a game's own value.
    WriteSetting(store, SettingId::MenuPausesGame, 0.0, Scope::Global, {});
    CHECK(files.Text({}, "VR", "menu_pauses_game") == "false");
    WriteSetting(store, SettingId::AspectRatio, Keys::kAspectWide, Scope::PerGame, "SLUS-20946");
    CHECK(files.Text("SLUS-20946", "VR", "aspect_ratio") == "2");
    CHECK(files.Text({}, "VR", "aspect_ratio") == "<none>");
    // PCSX2's own string list.
    store.Set("GameList/Paths", std::string("/games/ps2\n/games/psp"));
    {
      INISettingsInterface ini(files.PathOf({}).string());
      ini.Load();
      CHECK(ini.GetStringList("GameList", "Paths") == (std::vector<std::string>{"/games/ps2", "/games/psp"}));
    }
    // Text with ';' (Edit Controls' tables).
    store.Set("VR/controls_frame_dualshock", std::string("cross=A;circle=B|Right Trigger"));
  }
  {
    // A new store (the next start) reads them back, of the type the table reads.
    IniSettingsStore store(files);
    SetDefaults(store);
    const SettingValues v = ReadSettings(store, "SLUS-20946");
    CHECK(std::abs(v.global[static_cast<std::size_t>(SettingId::Distance)] - 3.5) < 1e-9);
    CHECK(v.global[static_cast<std::size_t>(SettingId::MenuPausesGame)] == 0.0);
    CHECK(v.own.test(static_cast<std::size_t>(SettingId::AspectRatio)));
    CHECK(v.game[static_cast<std::size_t>(SettingId::AspectRatio)] == Keys::kAspectWide);
    CHECK(v.global[static_cast<std::size_t>(SettingId::AspectRatio)] == Keys::kAspectRatioDefault);
    CHECK(store.GetString("GameList/Paths", {}) == "/games/ps2\n/games/psp");
    CHECK(store.GetString("VR/controls_frame_dualshock", {}) == "cross=A;circle=B|Right Trigger");
    // A section is read once.
    const int reads = files.reads;
    (void)ReadSettings(store, "SLUS-20946");
    CHECK(files.reads == reads);
    // Use Global Values: the game's own value goes from its INI.
    store.Erase(PerGameKey(Keys::kAspectRatio, "SLUS-20946"));
    CHECK(files.Text("SLUS-20946", "VR", "aspect_ratio") == "<none>");
    // The INI changed under the store (PCSX2's Game List page): Reload tells.
    std::string told_key;
    store.Subscribe({}, [&](const std::string& key, const SettingValue&) { told_key = key; });
    {
      INISettingsInterface ini(files.PathOf({}).string());
      ini.Load();
      ini.SetStringList("GameList", "Paths", {"/games/ps1"});
      ini.Save();
    }
    store.Reload({}, "GameList");
    CHECK(told_key == "GameList/Paths");
    CHECK(store.GetString("GameList/Paths", {}) == "/games/ps1");
  }
}

#ifdef PSXR_HAVE_QT_PAGES
void PageChecks(const fs::path& dir)
{
  FileBackend files(dir);
  IniSettingsStore store(files);
  SetDefaults(store);
  StoreBridge bridge(store);
  VrPage page(&bridge, {});
  page.resize(900, 700);
  page.show();
  Pump();

  // ---- Every row of the table is on the VR page; the window's own rows on no VR menu tab ----
  int rows = 0;
  for (const SettingRow& row : GetSettingRows())
  {
    if (row.kind == RowKind::Header || row.key.empty()) // an action row (Import Lossless.dll): the VR menu's only
      continue;
    ++rows;
    const bool there = row.section == MenuSection::EditControls ?
                           page.EditControls()->findChild<SettingsPage*>()->FindControl(row.id) != nullptr :
                           page.FindControl(row.id) != nullptr;
    if (!there)
      std::printf("row not on the VR page: %s\n", row.label.c_str());
    CHECK(there);
  }
  std::printf("%d rows on the VR page\n", rows);
  for (const MenuTab tab : {MenuTab::Position, MenuTab::Controls, MenuTab::Settings})
  {
    for (const MenuSection section : SectionsOf(tab))
      CHECK(section != MenuSection::Desktop);
  }
  // Flat first, then Immersive Mode, then the tabs (owner 2026-12-09).
  CHECK(page.Pages().size() >= 2 && page.Pages()[0]->FindControl(SettingId::Flat) &&
        page.Pages()[1]->FindControl(SettingId::ImmersiveMode));
  CHECK(page.Tabs()->count() == 3 && page.Tabs()->tabText(0) == QStringLiteral("Position") &&
        page.Tabs()->tabText(2) == QStringLiteral("Settings"));
  // Immersive Mode once only.
  int immersive = 0;
  for (SettingsPage* p : page.Pages())
    immersive += p->FindControl(SettingId::ImmersiveMode) ? 1 : 0;
  CHECK(immersive == 1);

  // ---- Qt to VR: Flat ticked in Qt; the store, the VR menu and PCSX2.ini have it ----
  MenuController menu(store);
  MenuContext ctx;
  ctx.console = Console::PS2;
  menu.Open(ctx);
  auto* flat = qobject_cast<QAbstractButton*>(page.FindControl(SettingId::Flat));
  CHECK(flat && !flat->isChecked());
  if (flat)
    flat->click();
  Pump();
  CHECK(store.GetBool(Keys::kFlat, false));
  CHECK(files.Text({}, "VR", "flat") == "true");
  menu.Refresh();
  CHECK(menu.State().settings.IsOn(SettingId::Flat));
  // Flat 3D: Swap Eyes shows once it is on.
  SettingsPage* top = page.PageOf(SettingId::Flat3D);
  CHECK(top && !top->IsRowShown(SettingId::FlatSwapEyes));
  if (top)
    top->FindChoices(SettingId::Flat3D)->button(2)->click();
  Pump();
  CHECK(store.GetInt(Keys::kFlat3D, -1) == Keys::kFlat3DHalfSideBySide);
  CHECK(files.Text({}, "VR", "flat_3d") == "2");
  CHECK(top && top->IsRowShown(SettingId::FlatSwapEyes));

  // ---- VR to Qt: Menu Pauses Game off in the VR menu; the Qt box follows and PCSX2.ini has it ----
  menu.GoTo(MenuTab::Settings);
  menu.MutableState().section = MenuSection::General;
  Click(menu, MenuItem::Setting, static_cast<int>(SettingId::MenuPausesGame));
  Pump();
  auto* pauses = qobject_cast<QAbstractButton*>(page.FindControl(SettingId::MenuPausesGame));
  CHECK(pauses && !pauses->isChecked());
  CHECK(files.Text({}, "VR", "menu_pauses_game") == "false");
  // Immersive Mode from the VR side (the L3 chord writes the same row): the Qt choice follows.
  WriteSetting(store, SettingId::ImmersiveMode, 1.0, Scope::Global, {});
  Pump();
  CHECK(page.PageOf(SettingId::ImmersiveMode)->FindChoices(SettingId::ImmersiveMode)->checkedId() == 1);
  // A slider from the VR side.
  WriteSetting(store, SettingId::Distance, 3.0, Scope::Global, {});
  Pump();
  auto* distance = qobject_cast<QSlider*>(page.FindControl(SettingId::Distance));
  CHECK(distance && distance->value() == 25); // (3.0 - 0.5) / 0.1

  // ---- A game's Properties window: its own values, in its INI; the VR menu reads them ----
  {
    VrPage game_page(&bridge, "SLUS-20946");
    game_page.show();
    Pump();
    CHECK(game_page.FindControl(SettingId::Flat) == nullptr); // the window's rows are not a game's
    game_page.PageOf(SettingId::AspectRatio)->FindChoices(SettingId::AspectRatio)->button(2)->click();
    Pump();
    CHECK(files.Text("SLUS-20946", "VR", "aspect_ratio") == "2");
    MenuController game_menu(store);
    MenuContext game_ctx;
    game_ctx.game = "SLUS-20946";
    game_ctx.console = Console::PS2;
    game_menu.Open(game_ctx);
    const SettingValues v = game_menu.State().settings.values;
    CHECK(v.own.test(static_cast<std::size_t>(SettingId::AspectRatio)));
    CHECK(v.game[static_cast<std::size_t>(SettingId::AspectRatio)] == Keys::kAspectWide);
    CHECK(v.global[static_cast<std::size_t>(SettingId::AspectRatio)] == Keys::kAspectRatioDefault);
    // The VR menu's Per-Game change shows in the game's window.
    WriteSetting(store, SettingId::AspectRatio, Keys::kAspectRatioDefault, Scope::PerGame, "SLUS-20946");
    Pump();
    CHECK(game_page.PageOf(SettingId::AspectRatio)->FindChoices(SettingId::AspectRatio)->checkedId() ==
          FindOption(GetSettingRow(SettingId::AspectRatio).options, Keys::kAspectRatioDefault));
  }
}
#endif
}  // namespace

int main(int argc, char** argv)
{
  char tmpl[] = "/tmp/psxr-ini-XXXXXX";
  const char* made = mkdtemp(tmpl);
  if (!made)
    return 2;
  const fs::path dir(made);
  StoreChecks(dir / "store");
#ifdef PSXR_HAVE_QT_PAGES
  QApplication app(argc, argv);
  PageChecks(dir / "pages");
#else
  (void)argc;
  (void)argv;
#endif
  fs::remove_all(dir);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
