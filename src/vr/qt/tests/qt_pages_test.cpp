// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Qt pages open, and a value changed on either side (the Qt widgets, the VR menu) shows on the
// other through the one settings store. Offscreen (QT_QPA_PLATFORM=offscreen). PSXR next: the VR
// side is Azahar VR's shared menu through PSXR's adapter (vr/shared_menu/menu_host.h): its rows
// are read and written there; a setting it doesn't show is checked in the store it reads.
#include <QtCore/QCoreApplication>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>

#include <cstdio>
#include <string>

#include "vr/controls/controls_page.h"
#include "vr/shared_menu/menu_host.h"
#include "vr/qt/edit_controls_page.h"
#include "vr/qt/games_folders_page.h"
#include "vr/qt/settings_page.h"
#include "vr/qt/store_bridge.h"
#include "vr/settings_keys.h"

using namespace PSXR::VR;
using namespace PSXR::VR::UI;
using namespace PSXR::VR::QtUi;
namespace In = PSXR::VR::Input;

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
void Pump()
{
  for (int i = 0; i < 3; ++i)
    QCoreApplication::processEvents();
}

// What the VR side reads for a setting (the game's in Per-Game, else the global one).
double VrValue(const SettingsStore& store, SettingId id, const std::string& game = {})
{
  SettingState state;
  state.values = ReadSettings(store, game);
  state.has_game = !game.empty();
  state.scope = game.empty() ? Scope::Global : Scope::PerGame;
  return state.Get(id);
}

int Checked(QButtonGroup* group)
{
  return group ? group->checkedId() : -2;
}
}  // namespace

int main(int argc, char** argv)
{
  QApplication app(argc, argv);
  MemorySettingsStore store;
  SetDefaults(store);
  StoreBridge bridge(store);

  // ---- Every page opens with every row of its sections ----
  for (const PageInfo& info : GetPages())
  {
    SettingsPage page(&bridge, info.sections);
    page.show();
    Pump();
    for (const MenuSection section : info.sections)
    {
      for (const SettingRow& row : GetSettingRows())
      {
        if (row.section == section && row.kind != RowKind::Header && !row.key.empty()) // Import is VR-only
          CHECK(page.FindControl(row.id) != nullptr);
      }
    }
  }

  // ---- Qt to VR: Background Chroma Key in Qt; the VR menu has it, and Key Colour shows on both ----
  SettingsPage display(&bridge, {MenuSection::General, MenuSection::Display});
  display.show();
  SharedMenu::HostState vr_host;
  vr_host.console = Console::PS2;
  CHECK(!display.IsRowShown(SettingId::KeyColor));
  {
    QButtonGroup* background = display.FindChoices(SettingId::Background);
    // The table's options are the buttons: Black, Passthrough, Chroma Key.
    background->button(2)->click();
  }
  Pump();
  CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundChromaKey);
  CHECK(display.IsRowShown(SettingId::KeyColor));
  CHECK(VrValue(store, SettingId::Background) == Keys::kBackgroundChromaKey);
  // Passthrough is not offered where the runtime has none: its button is hidden.
  CHECK(!display.FindChoices(SettingId::Background)->button(1)->isVisibleTo(&display));

  // ---- Store to Qt: Key Colour Blue (the shared menu has no Key Colour row yet); the Qt button follows ----
  WriteSetting(store, SettingId::KeyColor, Keys::kKeyColorBlue, Scope::Global, {});
  Pump();
  CHECK(Checked(display.FindChoices(SettingId::KeyColor)) == 1);
  // Menu Pauses Game off in the VR menu: the Qt checkbox follows; on again in Qt.
  {
    std::vector<SharedMenu::Event> events;
    SharedMenu::SetSetting(store, vr_host, 0, FrameXr::Menu::Id::MenuPausesGame, 0, &events);
    CHECK(events.size() == 1 && events[0].setting == SettingId::MenuPausesGame);
  }
  Pump();
  auto* pauses = qobject_cast<QAbstractButton*>(display.FindControl(SettingId::MenuPausesGame));
  CHECK(pauses && !pauses->isChecked());
  pauses->click();
  Pump();
  CHECK(store.GetBool(Keys::kMenuPausesGame, false));
  {
    FrameXr::Menu::MenuModel model;
    SharedMenu::BuildModel(store, vr_host, 0, &model);
    CHECK(model.menu_pauses_game);
  }

  // ---- A slider: Distance from the store shows in Qt; moved in Qt, the VR menu has it ----
  SettingsPage position(&bridge, {MenuSection::Screen});
  WriteSetting(store, SettingId::Distance, 3.0, Scope::Global, {});
  Pump();
  auto* distance = qobject_cast<QSlider*>(position.FindControl(SettingId::Distance));
  CHECK(distance != nullptr);
  CHECK(distance && distance->value() == 25);  // (3.0 - 0.5) / 0.1
  if (distance)
    distance->setValue(35);
  Pump();
  CHECK(std::abs(VrValue(store, SettingId::Distance) - 4.0) < 1e-6);

  // ---- Per-Game in Qt: the game's own value, the VR menu reads it for that game ----
  {
    SettingState state;
    state.console = Console::PS2;
    state.scope = Scope::PerGame;
    position.SetContext(state, "SLUS-20946");
    position.FindChoices(SettingId::AspectRatio)->button(2)->click();
    Pump();
    const SettingValues v = ReadSettings(store, "SLUS-20946");
    CHECK(v.own.test(static_cast<std::size_t>(SettingId::AspectRatio)));
    CHECK(v.game[static_cast<std::size_t>(SettingId::AspectRatio)] == Keys::kAspectWide);
    CHECK(v.global[static_cast<std::size_t>(SettingId::AspectRatio)] == Keys::kAspectRatioDefault);
  }

  // ---- Quest-only rows: Face Buttons and Shoulders only with Quest's controllers ----
  {
    SettingsPage buttons(&bridge, {MenuSection::Buttons});
    SettingState state;
    state.console = Console::PS2;
    state.profile = Profile::Frame;
    buttons.SetContext(state, {});
    CHECK(!buttons.IsRowShown(SettingId::FaceButtons) && !buttons.IsRowShown(SettingId::Shoulders));
    CHECK(buttons.IsRowShown(SettingId::LeftStick));
    state.profile = Profile::Quest;
    buttons.SetContext(state, {});
    CHECK(buttons.IsRowShown(SettingId::FaceButtons) && buttons.IsRowShown(SettingId::Shoulders));
  }

  // ---- Edit Controls: Qt and the VR menu on one table ----
  {
    EditControlsPage edit(&bridge);
    edit.show();
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Cross)->text() == QStringLiteral("A"));
    edit.Choose(In::PadTarget::Cross, "B");
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Cross)->text() == QStringLiteral("B"));
    CHECK(edit.FindButton(In::PadTarget::Circle)->text() == QStringLiteral("A"));
    CHECK(Controls::CurrentBindings(store, Profile::Frame, Console::PS2, {})[In::PadTarget::Cross] ==
          std::vector<In::Source>{*In::FindSource(In::Profile::Frame, "B")});
    // Share Buttons on in Qt: the store has it, and a press adds.
    auto* share = qobject_cast<QAbstractButton*>(
        edit.findChild<SettingsPage*>()->FindControl(SettingId::ShareButtons));
    CHECK(share && !share->isChecked());
    share->click();
    Pump();
    CHECK(store.GetBool(Keys::kShareButtons, false));
    CHECK(VrValue(store, SettingId::ShareButtons) != 0.0);
    edit.Choose(In::PadTarget::Cross, "A");
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Cross)->text() == QStringLiteral("B or A"));
    CHECK(edit.FindButton(In::PadTarget::Circle)->text() == QStringLiteral("A"));
    // (VR to Qt, the VR menu's Edit Controls listening: back with Edit Controls in the shared
    // menu, PLAN-2 step 3.)
    // Quest's PSP table in Qt.
    edit.SetTable(In::Profile::Quest, In::PadFamily::Psp);
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Select)->text() ==
          QStringLiteral("Right Stick click or Menu then A"));
    CHECK(edit.FindButton(In::PadTarget::L2) == nullptr);
    edit.ResetToDefault();
    edit.SetTable(In::Profile::Frame, In::PadFamily::DualShock);
    edit.ResetToDefault();
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Cross)->text() == QStringLiteral("A"));
    // Per-Game in Qt, Share Buttons off: the VR menu shows the game's own.
    share->click();
    Pump();
    CHECK(!store.GetBool(Keys::kShareButtons, true));
    edit.SetGame("SCUS-94900");
    edit.SetPerGame(true);
    edit.Choose(In::PadTarget::Cross, "Y");
    Pump();
    CHECK(edit.IsPerGame());
    CHECK(Controls::CurrentBindings(store, Profile::Frame, Console::PS1, "SCUS-94900")
              [In::PadTarget::Cross] == std::vector<In::Source>{*In::FindSource(In::Profile::Frame, "Y")});
    CHECK(Controls::CurrentBindings(store, Profile::Frame, Console::PS1, {})[In::PadTarget::Cross] ==
          std::vector<In::Source>{*In::FindSource(In::Profile::Frame, "A")});
    // The picture is drawn.
    const QLabel* picture = nullptr;
    for (QLabel* label : edit.findChildren<QLabel*>())
    {
      if (!label->pixmap().isNull())
        picture = label;
    }
    CHECK(picture && picture->pixmap().width() == 704);
  }

  // ---- Games folders ----
  {
    GamesFoldersPage folders(&bridge);
    folders.AddFolder("/games/ps2", true);
    folders.AddFolder("/games/psp", false);
    folders.AddFolder("/games/ps2", false);  // there already
    Pump();
    CHECK(folders.Count() == 2);
    CHECK(store.GetString(GAME_FOLDERS_RECURSIVE_KEY, {}) == "/games/ps2");
    CHECK(store.GetString(GAME_FOLDERS_KEY, {}) == "/games/psp");
    folders.SetSubfolders("/games/psp", true);
    Pump();
    CHECK(store.GetString(GAME_FOLDERS_RECURSIVE_KEY, {}) == "/games/psp\n/games/ps2");
    // From elsewhere (the VR side): the list follows.
    WriteGameFolders(store, {{"/games/ps1", false}});
    Pump();
    CHECK(folders.Count() == 1);
    folders.RemoveFolder("/games/ps1");
    Pump();
    CHECK(folders.Count() == 0);
  }

  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
