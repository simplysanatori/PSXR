// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every control a pad has has a label in both profiles and a console name; the others have none.
#include <cstdio>
#include <string>

#include "vr/padart/pad_art.h"

using namespace PSXR::VR::UI;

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
  for (const PadKind kind : {PadKind::DualShock, PadKind::DualShockHome, PadKind::Psp})
  {
    for (const PadProfile profile : {PadProfile::Frame, PadProfile::Quest})
    {
      const PadLabels labels = DefaultPadLabels(kind, profile);
      for (int i = 0; i < static_cast<int>(PadControl::Count); ++i)
      {
        const auto control = static_cast<PadControl>(i);
        const bool has = PadHasControl(kind, control);
        CHECK(has == !labels[control].empty());
        CHECK(has == (std::string(PadActionOf(kind, control)) != ""));
      }
    }
  }
  CHECK(std::string(PadActionOf(PadKind::DualShock, PadControl::Centre)) == "Analog");
  CHECK(std::string(PadActionOf(PadKind::DualShockHome, PadControl::Centre)) == "PS Button");
  CHECK(DefaultPadLabels(PadKind::Psp, PadProfile::Quest)[PadControl::Select] == "Right Stick click");
  CHECK(DefaultPadLabels(PadKind::DualShock, PadProfile::Quest)[PadControl::L2] == "Left Grip");
  CHECK(DefaultPadLabels(PadKind::DualShock, PadProfile::Frame)[PadControl::Select] == "View");
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
