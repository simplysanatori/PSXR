// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Controls tab with the bindings: Edit Controls' chips, listening through the menu, Share
// Buttons from the store, Global and Per-Game controls, and the pad drawn with its lines.
#include <cstdio>
#include <string>

#include "vr/controls/controls_page.h"
#include "vr/menu/menu_controller.h"
#include "vr/menu/vr_menu.h"
#include "vr/settings_keys.h"

using namespace PSXR::VR;
using namespace PSXR::VR::UI;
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
struct Rig
{
  MemorySettingsStore own_store;
  SettingsStore& store;
  MenuController menu{store};
  Controls::ControlsPage page{store};
  bool changed = false;

  // `shared`: another rig's store (a new menu on the same settings).
  Rig(Profile profile, Console console, const std::string& game, SettingsStore* shared = nullptr)
      : store(shared ? *shared : own_store)
  {
    if (!shared)
      SetDefaults(store);
    MenuContext ctx;
    ctx.game = game;
    ctx.title = "Test";
    ctx.console = console;
    ctx.profile = profile;
    menu.Open(ctx);
    page.Open(ctx, &menu.MutableState());
  }
  void Send(const std::vector<MenuEvent>& events)
  {
    for (const MenuEvent& e : events)
      page.Handle(e, &menu.MutableState(), &changed);
  }
  // A click on the first widget of this item (and index).
  void Click(MenuItem item, int index = -1)
  {
    for (const MenuWidget& w : VrMenu::Layout(menu.State()))
    {
      if (w.item == item && (index < 0 || w.index == index))
      {
        Send(menu.Pointer(w.rect.Cx(), w.rect.Cy(), true));
        Send(menu.Pointer(w.rect.Cx(), w.rect.Cy(), false));
        return;
      }
    }
    std::printf("no widget %d/%d\n", static_cast<int>(item), index);
    ++g_failed;
  }
  int ChipOf(In::PadTarget target) const
  {
    const auto& chips = menu.State().edit.chips;
    for (std::size_t i = 0; i < chips.size(); ++i)
    {
      if (chips[i].target == static_cast<int>(target))
        return static_cast<int>(i);
    }
    return -1;
  }
  std::string Binding(In::PadTarget target) const
  {
    const int i = ChipOf(target);
    return i < 0 ? "?" : menu.State().edit.chips[static_cast<std::size_t>(i)].binding;
  }
  // One frame of the controllers while it listens.
  bool Frame(const In::ControllerState& c, bool on_cancel = false)
  {
    return page.Update(c, 0.011f, on_cancel, &menu.MutableState(), &changed);
  }
};
}  // namespace

int main()
{
  // ---- Chips: one per control, around the drawing, none on it ----
  for (const Console console : {Console::PS1, Console::PS2, Console::PSP})
  {
    Rig rig(Profile::Frame, console, "SLUS-20946");
    const auto& chips = rig.menu.State().edit.chips;
    const In::PadFamily family = Controls::FamilyOf(console);
    CHECK(chips.size() == In::GetTargets(family).size());
    const FrameXr::Menu::Rect area = VrMenu::GetEditArea();
    const FrameXr::Menu::Rect art = Controls::GetArtArea(area);
    for (std::size_t i = 0; i < chips.size(); ++i)
    {
      const auto& a = chips[i].rect;
      CHECK(a.x0 >= area.x0 && a.x1 <= area.x1 && a.y0 >= area.y0 && a.y1 <= area.y1);
      CHECK(a.x1 <= art.x0 || a.x0 >= art.x1);
      for (std::size_t k = i + 1; k < chips.size(); ++k)
      {
        const auto& b = chips[k].rect;
        CHECK(a.x1 <= b.x0 || b.x1 <= a.x0 || a.y1 <= b.y0 || b.y1 <= a.y0);
      }
    }
    CHECK(rig.menu.State().edit.pad_name == Controls::GetPadName(console));
  }

  // ---- Edit Controls: pick Cross, press B on the controllers: swapped, written, shown ----
  {
    Rig rig(Profile::Frame, Console::PS2, "SLUS-20946");
    rig.menu.GoTo(MenuTab::Controls);
    rig.Click(MenuItem::EditControls);
    CHECK(rig.menu.State().page == MenuPage::EditControls);
    CHECK(rig.Binding(In::PadTarget::Cross) == "A");
    // Share Buttons is on the page, Off.
    bool share_row = false;
    for (const MenuWidget& w : VrMenu::Layout(rig.menu.State()))
      share_row = share_row || (w.kind == MenuWidget::Kind::Switch &&
                                w.index == static_cast<int>(SettingId::ShareButtons) && !w.active &&
                                !w.disabled);
    CHECK(share_row);
    rig.Click(MenuItem::EditChip, rig.ChipOf(In::PadTarget::Cross));
    CHECK(rig.page.IsListening());
    CHECK(rig.menu.State().edit.listening == rig.ChipOf(In::PadTarget::Cross));
    CHECK(rig.menu.State().edit.prompt == "Press a Button…");
    // While it listens the menu takes no presses but Cancel's.
    CHECK(rig.menu.Pad({0, 0, false, true, 0}).empty());
    CHECK(rig.menu.State().page == MenuPage::EditControls);
    In::ControllerState c;
    CHECK(!rig.Frame(c));
    c.right.buttons = In::Bit(In::kB);
    CHECK(rig.Frame(c));
    CHECK(!rig.page.IsListening());
    CHECK(rig.changed);
    CHECK(rig.Binding(In::PadTarget::Cross) == "B");
    CHECK(rig.Binding(In::PadTarget::Circle) == "A");
    const In::Bindings now = Controls::CurrentBindings(rig.store, Profile::Frame, Console::PS2, "SLUS-20946");
    CHECK((now[In::PadTarget::Cross] == std::vector<In::Source>{{1, In::kB}}));
    // Global: every game has it.
    CHECK(Controls::CurrentBindings(rig.store, Profile::Frame, Console::PS1, "OTHER")
              [In::PadTarget::Cross] == now[In::PadTarget::Cross]);

    // Share Buttons on (the switch on the page): pressing A for Cross adds it.
    rig.Click(MenuItem::Setting, static_cast<int>(SettingId::ShareButtons));
    CHECK(rig.store.GetBool(Keys::kShareButtons, false));
    rig.Click(MenuItem::EditChip, rig.ChipOf(In::PadTarget::Cross));
    c = {};
    rig.Frame(c);
    c.right.buttons = In::Bit(In::kA);
    rig.Frame(c);
    CHECK(rig.Binding(In::PadTarget::Cross) == "B or A");
    CHECK(rig.Binding(In::PadTarget::Circle) == "A");
    // The store keeps both, and so does reading it again (a new menu).
    Rig again(Profile::Frame, Console::PS2, "SLUS-20946", &rig.store);
    CHECK(again.Binding(In::PadTarget::Cross) == "B or A");
    CHECK(again.Binding(In::PadTarget::Circle) == "A");

    // Cancel by its button.
    rig.Click(MenuItem::EditChip, rig.ChipOf(In::PadTarget::Square));
    CHECK(rig.page.IsListening());
    rig.Click(MenuItem::EditCancel);
    CHECK(!rig.page.IsListening());

    // Reset to Default.
    rig.Click(MenuItem::EditReset);
    CHECK(rig.Binding(In::PadTarget::Cross) == "A");
    CHECK(rig.Binding(In::PadTarget::Circle) == "B");
  }

  // ---- Per-Game controls ----
  {
    Rig rig(Profile::Quest, Console::PS1, "SCUS-94900");
    rig.menu.GoTo(MenuTab::Controls);
    CHECK(rig.menu.State().pad_scope == Scope::Global);
    rig.Click(MenuItem::ControlsScope);
    // The segmented button's second half is Per-Game.
    for (const MenuWidget& w : VrMenu::Layout(rig.menu.State()))
    {
      if (w.item == MenuItem::ControlsScope)
      {
        rig.Send(rig.menu.Pointer(w.rect.x1 - 4.0f, w.rect.Cy(), true));
        rig.Send(rig.menu.Pointer(w.rect.x1 - 4.0f, w.rect.Cy(), false));
      }
    }
    CHECK(rig.menu.State().pad_scope == Scope::PerGame);
    CHECK(In::HasOwnBindings(rig.store, "SCUS-94900"));
    rig.Click(MenuItem::EditControls);
    CHECK(rig.menu.State().edit.pad_name == "PS1 controller");
    CHECK(rig.Binding(In::PadTarget::Select) == "Menu then A");
    CHECK(rig.Binding(In::PadTarget::Up) == "Left Stick (D-Pad mode)");
    rig.Click(MenuItem::EditChip, rig.ChipOf(In::PadTarget::Select));
    In::ControllerState c;
    rig.Frame(c);
    c.left.buttons = In::Bit(In::kY);
    rig.Frame(c);
    CHECK(rig.Binding(In::PadTarget::Select) == "Y or Menu then A");
    CHECK(rig.Binding(In::PadTarget::Triangle) == "None");
    // Only this game's.
    CHECK((Controls::CurrentBindings(rig.store, Profile::Quest, Console::PS1, "OTHER")
               [In::PadTarget::Triangle] == std::vector<In::Source>{{0, In::kY}}));
    // A new menu for the game shows Per-Game.
    Rig again(Profile::Quest, Console::PS1, "SCUS-94900", &rig.store);
    CHECK(again.menu.State().pad_scope == Scope::PerGame);
    CHECK(again.Binding(In::PadTarget::Triangle) == "None");
    // Back to Global: the menu of the dots.
    rig.menu.MutableState().page = MenuPage::Main;
    rig.Click(MenuItem::ControlsMore);
    rig.Click(MenuItem::PopupOption, 0);
    CHECK(rig.menu.State().pad_scope == Scope::Global);
    CHECK(!In::HasOwnBindings(rig.store, "SCUS-94900"));
    CHECK(rig.Binding(In::PadTarget::Triangle) == "Y");
  }

  // ---- The pad is drawn on both pages (lines to the chips on Edit Controls) ----
  {
    Rig rig(Profile::Frame, Console::PSP, "ULUS-10041");
    FrameXr::Menu::Kit kit(1.5f);
    FrameXr::Menu::Canvas canvas;
    canvas.Init(static_cast<int>(VrMenu::WIDTH * 1.5f), static_cast<int>(VrMenu::HEIGHT * 1.5f));
    VrMenu::DrawExtras extras;
    extras.draw_pad = Controls::ControlsPage::DrawPad;
    rig.menu.GoTo(MenuTab::Controls);
    VrMenu::Draw(&kit, &canvas, rig.menu.State(), [](const std::string&) { return nullptr; },
                 nullptr, &extras);
    const auto lit = [&] {
      int n = 0;
      for (const uint32_t px : canvas.px)
        n += px != canvas.px.front();
      return n;
    };
    const int game_page = lit();
    rig.Click(MenuItem::EditControls);
    VrMenu::Draw(&kit, &canvas, rig.menu.State(), [](const std::string&) { return nullptr; },
                 nullptr, &extras);
    const int edit_page = lit();
    CHECK(game_page > 1000);
    CHECK(edit_page > 1000);
  }

  // The per-game key is the menu's.
  CHECK(In::GetGameBindingsKey(In::Profile::Frame, In::PadFamily::Psp, "X") ==
        PerGameKey(In::GetBindingsKey(In::Profile::Frame, In::PadFamily::Psp), "X"));

  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
