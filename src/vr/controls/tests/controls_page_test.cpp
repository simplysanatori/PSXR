// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Controls tab's bindings half: Edit Controls' chips around the drawing (none on it, none on
// another), the pad's name, the table PadFilter uses (the game's own, else the global one).
// PSXR next: the VR Controls page's own checks went with PSXR's old menu (PLAN-2 step 3).
#include <cstdio>
#include <string>

#include "vr/controls/controls_page.h"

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

int main()
{
  // ---- Chips: one per control, around the drawing, none on it ----
  const FrameXr::Menu::Rect area{24.0f, 120.0f, 816.0f, 520.0f}; // a page's room (dp)
  for (const Console console : {Console::PS1, Console::PS2, Console::PSP})
  {
    const In::PadFamily family = Controls::FamilyOf(console);
    const auto chips = Controls::GetChipPlaces(family, area);
    CHECK(chips.size() == In::GetTargets(family).size());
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
  }
  CHECK(Controls::GetPadName(Console::PS1) == "PS1 controller");
  CHECK(Controls::GetPadName(Console::PS2) == "PS2 controller");
  CHECK(Controls::GetPadName(Console::PSP) == "PSP");

  // ---- The table: global for every game, a game's own only for it ----
  {
    MemorySettingsStore store;
    SetDefaults(store);
    const In::PadFamily ds = In::PadFamily::DualShock;
    In::Bindings swapped = In::DefaultBindings(In::Profile::Frame, ds);
    std::swap(swapped[In::PadTarget::Cross], swapped[In::PadTarget::Circle]);
    In::WriteBindings(store, In::Profile::Frame, ds, swapped, false, {});
    const In::Bindings now = Controls::CurrentBindings(store, Profile::Frame, Console::PS2, "SLUS-20946");
    CHECK(now[In::PadTarget::Cross] == swapped[In::PadTarget::Cross]);
    CHECK(Controls::CurrentBindings(store, Profile::Frame, Console::PS1, "OTHER")[In::PadTarget::Cross] ==
          swapped[In::PadTarget::Cross]);
    In::SetOwnBindings(store, true, "SCUS-94900");
    In::Bindings own = swapped;
    own[In::PadTarget::Triangle].clear();
    In::WriteBindings(store, In::Profile::Frame, ds, own, true, "SCUS-94900");
    CHECK(Controls::CurrentBindings(store, Profile::Frame, Console::PS1, "SCUS-94900")[In::PadTarget::Triangle].empty());
    CHECK(!Controls::CurrentBindings(store, Profile::Frame, Console::PS1, "OTHER")[In::PadTarget::Triangle].empty());
  }

  std::printf("controls_page_test: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed == 0 ? 0 : 1;
}
