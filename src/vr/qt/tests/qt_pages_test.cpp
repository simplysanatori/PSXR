// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Qt pages open, and a value changed on either side (the Qt widgets, the VR menu) shows on the
// other through the one settings store. Offscreen (QT_QPA_PLATFORM=offscreen). PSXR next: the VR
// side is Azahar VR's shared menu through PSXR's adapter (vr/shared_menu/menu_host.h): its rows
// are read and written there; a setting it doesn't show is checked in the store it reads.
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "vr/controls/controls_page.h"
#include "vr/shared_menu/menu_host.h"
#include "vr/shared_menu/menu_rows.h"
#include "vr/qt/edit_controls_page.h"
#include "vr/qt/games_folders_page.h"
#include "vr/qt/settings_page.h"
#include "vr/qt/vr_page.h"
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

  // ---- Game Type: a PS1 game's own, over the block it picks, also from the global scope ----
  {
    SettingsPage display(&bridge, {MenuSection::Display});
    display.show();
    SettingState state;
    state.console = Console::PS1;
    state.three_d.known = true;
    state.three_d.has_3d = false;
    state.layers_ok = true;
    display.SetContext(state, "SLUS-00067");
    CHECK(display.IsRowShown(SettingId::GameType) && display.IsRowShown(SettingId::LayerSeparation) &&
          !display.IsRowShown(SettingId::ThreeDConversion));
    CHECK(display.FindChoices(SettingId::GameType)->checkedId() == 0);
    display.FindChoices(SettingId::GameType)->button(2)->click();
    Pump();
    CHECK(PSXR::VR::GameTypeOf(store, "SLUS-00067") == Keys::kGameType3D);
    CHECK(display.FindChoices(SettingId::GameType)->checkedId() == 2);
    state.three_d.has_3d = true; // what StereoScreen::Caps then says
    display.SetContext(state, "SLUS-00067");
    CHECK(display.IsRowShown(SettingId::GameType) && !display.IsRowShown(SettingId::LayerSeparation) &&
          display.IsRowShown(SettingId::ThreeDConversion));
    state.console = Console::PSP;
    display.SetContext(state, "ULUS-10000");
    CHECK(!display.IsRowShown(SettingId::GameType));
    state.console = Console::PS1;
    display.SetContext(state, {});
    CHECK(!display.IsRowShown(SettingId::GameType));
  }

  // ---- The whole page over a running game: its rows go where the game's state goes ----
  {
    SettingState now;
    now.console = Console::PS1;
    now.three_d.known = true;
    now.three_d.has_3d = false;
    now.layers_ok = true;
    store.Set(PSXR::VR::UI::PerGameKey(Keys::kGameType, "SLUS-00067"), static_cast<int64_t>(0));
    VrPage page(&bridge, "SLUS-00067");
    page.show();
    page.Follow([&now] { return now; });
    const auto shown = [&page](SettingId id) { return page.PageOf(id)->IsRowShown(id); };
    CHECK(shown(SettingId::GameType));
    CHECK(shown(SettingId::LayerSeparation));
    CHECK(!shown(SettingId::ThreeDConversion));
    now.three_d.has_3d = true; // the core found out, no setting changed
    now.layers_ok = false;
    now.game_3d = true;
    QElapsedTimer clock;
    clock.start();
    while (!shown(SettingId::ThreeDConversion) && clock.elapsed() < 2000)
      Pump();
    CHECK(!shown(SettingId::LayerSeparation) && shown(SettingId::ThreeDConversion));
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

  // ---- PSXR next-rows: every shared-menu row with a Qt control, both ways ----
  // VR to Qt: the menu sets another value (SetSetting, as a beam's click does); the Qt control
  // follows. Qt to VR: the Qt control moved as a hand would; the VR menu's value follows
  // (CurrentValue, what BuildModel hands the model).
  {
    SharedMenu::HostState host;
    host.console = Console::PS2;
    host.refresh_rates = (1u << 0) | (1u << 1) | (1u << 2); // 72, 90 and 120 Hz offered
    std::vector<SettingsPage*> pages;
    for (const PageInfo& info : GetPages())
    {
      pages.push_back(new SettingsPage(&bridge, info.sections));
      pages.back()->show();
    }
    Pump();
    const auto shown = [](QWidget* w) -> std::string {
      if (auto* b = qobject_cast<QCheckBox*>(w))
        return b->isChecked() ? "on" : "off";
      if (auto* c = qobject_cast<QComboBox*>(w))
        return std::to_string(c->currentIndex());
      if (auto* sl = w ? w->findChild<QSlider*>() : nullptr)
        return std::to_string(sl->value());
      if (auto* sl = qobject_cast<QSlider*>(w))
        return std::to_string(sl->value());
      return {};
    };
    int both = 0;
    for (const SharedMenu::RowEntry& r : SharedMenu::Rows())
    {
      if (r.setting == SettingId::None || r.kind == SharedMenu::Kind::Action)
        continue;
      const SettingId id = SharedMenu::SettingOf(r, host.console);
      SettingsPage* page = nullptr;
      for (SettingsPage* p : pages)
        if (p->FindControl(id))
          page = p;
      if (!page)
      {
        std::printf("no Qt control: %s\n", GetSettingRow(id).label.c_str());
        CHECK(false);
        continue;
      }
      QWidget* control = page->FindControl(id);
      QButtonGroup* group = page->FindChoices(id);
      const auto qt_value = [&] { return group ? std::to_string(group->checkedId()) : shown(control); };
      // VR to Qt
      const int vr_before = SharedMenu::CurrentValue(store, host, 0, r.id);
      const std::string qt_before = qt_value();
      const int pick = r.kind == SharedMenu::Kind::Slider ? -1 : (vr_before == 0 ? 1 : 0);
      std::vector<SharedMenu::Event> events;
      if (r.kind == SharedMenu::Kind::Slider)
      {
        // A slider's value as the menu stores it: the far end from where it is.
        const auto& row = GetSettingRow(id);
        const double to = std::abs(vr_before - row.minimum) < std::abs(vr_before - row.maximum) ? row.maximum : row.minimum;
        WriteSetting(store, id, to, Scope::Global, {});
      }
      else
        SharedMenu::SetSetting(store, host, 0, r.id, pick, &events);
      Pump();
      const std::string qt_after = qt_value();
      const bool vr_to_qt = qt_after != qt_before;
      // Qt to VR (a control the page greys out can't be moved: the VR menu shows that row locked).
      // The page may have made its controls again on the change: look them up again.
      control = page->FindControl(id);
      group = page->FindChoices(id);
      if (!control)
      {
        CHECK(false);
        continue;
      }
      const int vr_mid = SharedMenu::CurrentValue(store, host, 0, r.id);
      const QList<QAbstractButton*> buttons = group ? group->buttons() : QList<QAbstractButton*>{};
      const bool greyed = group ? std::none_of(buttons.begin(), buttons.end(),
                                               [](QAbstractButton* b) { return b->isEnabled(); })
                                : !control->isEnabled();
      if (greyed)
      {
        // Immersive Mode and Game Type are a game's own: with no game they are locked and nothing writes them.
        CHECK(vr_to_qt || id == SettingId::ImmersiveMode || id == SettingId::GameType);
        both++;
        continue;
      }
      if (group)
      {
        for (QAbstractButton* b : group->buttons())
          if (!b->isChecked() && b->isVisibleTo(page) && b->isEnabled())
          {
            b->click();
            break;
          }
      }
      else if (auto* b = qobject_cast<QCheckBox*>(control))
        b->click();
      else if (auto* c = qobject_cast<QComboBox*>(control))
      {
        const int i = c->currentIndex() == 0 ? 1 : 0;
        c->setCurrentIndex(i);
        Q_EMIT c->activated(i); // as a hand picks it
      }
      else if (auto* sl = control->findChild<QSlider*>() ? control->findChild<QSlider*>() : qobject_cast<QSlider*>(control))
        sl->setValue(sl->value() == sl->minimum() ? sl->maximum() : sl->minimum());
      Pump();
      const int vr_after = SharedMenu::CurrentValue(store, host, 0, r.id);
      const bool qt_to_vr = vr_after != vr_mid;
      if (!vr_to_qt || !qt_to_vr)
        std::printf("both ways: %s: VR to Qt %s (%s -> %s), Qt to VR %s (%d -> %d)\n", GetSettingRow(id).label.c_str(),
          vr_to_qt ? "ok" : "NO", qt_before.c_str(), qt_after.c_str(), qt_to_vr ? "ok" : "NO", vr_mid, vr_after);
      CHECK(vr_to_qt && qt_to_vr);
      both++;
    }
    std::printf("%d shared-menu rows checked both ways\n", both);
    for (SettingsPage* p : pages)
      delete p;
  }

  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
