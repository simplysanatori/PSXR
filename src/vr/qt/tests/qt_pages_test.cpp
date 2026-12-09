// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Qt pages open, and a value changed on either side (the Qt widgets, the VR menu) shows on the
// other through the one settings store. Offscreen (QT_QPA_PLATFORM=offscreen).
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
#include "vr/menu/menu_controller.h"
#include "vr/menu/vr_menu.h"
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
        if (row.section == section && !row.key.empty()) // PSXR frame gen: Import is VR-only
          CHECK(page.FindControl(row.id) != nullptr);
      }
    }
  }

  // ---- Qt to VR: Background Chroma Key in Qt; the VR menu has it, and Key Colour shows on both ----
  SettingsPage display(&bridge, {MenuSection::General, MenuSection::Display});
  display.show();
  MenuController menu(store);
  MenuContext ctx;
  ctx.console = Console::PS2;
  menu.Open(ctx);
  CHECK(!display.IsRowShown(SettingId::KeyColor));
  {
    QButtonGroup* background = display.FindChoices(SettingId::Background);
    // The table's options are the buttons: Black, Passthrough, Chroma Key.
    background->button(2)->click();
  }
  Pump();
  CHECK(store.GetInt(Keys::kBackground, -1) == Keys::kBackgroundChromaKey);
  CHECK(display.IsRowShown(SettingId::KeyColor));
  menu.Refresh();
  CHECK(menu.State().settings.Get(SettingId::Background) == Keys::kBackgroundChromaKey);
  menu.GoTo(MenuTab::Settings);
  menu.MutableState().section = MenuSection::Display;
  {
    // PSXR super resolution, frame gen: the Picture block's rows push Key Colour down; the list is
    // scrolled to it (64 dp a row, vr_menu.cpp ROW_H).
    const auto rows = GetRows(MenuSection::Display, menu.State().settings);
    const auto at = std::ranges::find(rows, SettingId::KeyColor, [](const SettingRow* r) { return r->id; });
    menu.MutableState().scroll[static_cast<std::size_t>(MenuSection::Display)] =
        std::max(0.0f, 64.0f * static_cast<float>(at - rows.begin()) - 128.0f);
  }
  bool vr_key_row = false;
  for (const MenuWidget& w : VrMenu::Layout(menu.State()))
    vr_key_row = vr_key_row || (w.item == MenuItem::Setting && w.index == static_cast<int>(SettingId::KeyColor));
  CHECK(vr_key_row);
  // Passthrough is not offered where the runtime has none: its button is hidden.
  CHECK(!display.FindChoices(SettingId::Background)->button(1)->isVisibleTo(&display));

  // ---- VR to Qt: Key Colour Blue in the VR menu; the Qt button follows ----
  Click(menu, MenuItem::Setting, static_cast<int>(SettingId::KeyColor), 0.5f);
  CHECK(store.GetInt(Keys::kKeyColor, -1) == Keys::kKeyColorBlue);
  Pump();
  CHECK(Checked(display.FindChoices(SettingId::KeyColor)) == 1);
  // Menu Pauses Game off in the VR menu: the Qt checkbox follows; on again in Qt.
  menu.MutableState().section = MenuSection::General;
  Click(menu, MenuItem::Setting, static_cast<int>(SettingId::MenuPausesGame));
  Pump();
  auto* pauses = qobject_cast<QAbstractButton*>(display.FindControl(SettingId::MenuPausesGame));
  CHECK(pauses && !pauses->isChecked());
  pauses->click();
  Pump();
  CHECK(store.GetBool(Keys::kMenuPausesGame, false));
  menu.Refresh();
  CHECK(menu.State().settings.IsOn(SettingId::MenuPausesGame));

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
  menu.Refresh();
  CHECK(std::abs(menu.State().settings.Get(SettingId::Distance) - 4.0) < 1e-6);

  // ---- Per-Game in Qt: the game's own value, the VR menu reads it for that game ----
  {
    SettingState state;
    state.console = Console::PS2;
    state.scope = Scope::PerGame;
    position.SetContext(state, "SLUS-20946");
    position.FindChoices(SettingId::AspectRatio)->button(2)->click();
    Pump();
    MenuController game_menu(store);
    MenuContext game_ctx;
    game_ctx.game = "SLUS-20946";
    game_ctx.console = Console::PS2;
    game_menu.Open(game_ctx);
    const SettingValues v = game_menu.State().settings.values;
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
    // The VR menu's Edit Controls shows it.
    MenuController vr(store);
    Controls::ControlsPage page(store);
    MenuContext c;
    c.console = Console::PS2;
    vr.Open(c);
    page.Open(c, &vr.MutableState());
    const auto binding = [&](In::PadTarget t) {
      for (const MenuEditChip& chip : vr.State().edit.chips)
      {
        if (chip.target == static_cast<int>(t))
          return chip.binding;
      }
      return std::string("?");
    };
    CHECK(binding(In::PadTarget::Cross) == "B");
    // Share Buttons on in Qt: the VR menu's switch is on, and a press adds.
    auto* share = qobject_cast<QAbstractButton*>(
        edit.findChild<SettingsPage*>()->FindControl(SettingId::ShareButtons));
    CHECK(share && !share->isChecked());
    share->click();
    Pump();
    CHECK(store.GetBool(Keys::kShareButtons, false));
    vr.Refresh();
    CHECK(vr.State().settings.IsOn(SettingId::ShareButtons));
    edit.Choose(In::PadTarget::Cross, "A");
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Cross)->text() == QStringLiteral("B or A"));
    CHECK(edit.FindButton(In::PadTarget::Circle)->text() == QStringLiteral("A"));
    // VR to Qt: the VR menu's Edit Controls listens for Square, Right Bumper is pressed.
    page.Refresh(&vr.MutableState());
    vr.GoTo(MenuTab::Controls);
    bool changed = false;
    for (const MenuEvent& e : Click(vr, MenuItem::EditControls, -1))
      page.Handle(e, &vr.MutableState(), &changed);
    int square = -1;
    for (std::size_t i = 0; i < vr.State().edit.chips.size(); ++i)
    {
      if (vr.State().edit.chips[i].target == static_cast<int>(In::PadTarget::Square))
        square = static_cast<int>(i);
    }
    for (const MenuEvent& e : Click(vr, MenuItem::EditChip, square))
      page.Handle(e, &vr.MutableState(), &changed);
    CHECK(page.IsListening());
    In::ControllerState pads;
    page.Update(pads, 0.01f, false, &vr.MutableState(), &changed);
    pads.right.buttons = In::Bit(In::kBumper);
    page.Update(pads, 0.01f, false, &vr.MutableState(), &changed);
    Pump();
    CHECK(edit.FindButton(In::PadTarget::Square)->text() == QStringLiteral("X or Right Bumper"));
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
