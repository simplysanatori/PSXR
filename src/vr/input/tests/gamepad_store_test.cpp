// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The gamepads' tables in the store and Edit Controls' names (gamepad_store.h). A plain
// executable: no framework.
#include <cstdio>
#include <string>

#include "vr/input/controls_edit.h"
#include "vr/input/gamepad_store.h"
#include "vr/settings_store.h"

using namespace PSXR::VR::Input;
using PSXR::VR::MemorySettingsStore;

namespace
{
int g_checks = 0;
int g_failed = 0;

#define CHECK(cond)                                                     \
  do                                                                    \
  {                                                                     \
    ++g_checks;                                                         \
    if (!(cond))                                                        \
    {                                                                   \
      ++g_failed;                                                       \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                   \
  } while (0)

GamepadState Pad(uint16_t vendor, uint16_t product, int type, const char* name = "")
{
  GamepadState pad;
  pad.vendor = vendor;
  pad.product = product;
  pad.type = type;
  pad.name = name;
  return pad;
}

ControllerState Down(int hand, Control control)
{
  ControllerState out;
  (hand == 0 ? out.left : out.right).buttons = Bit(control);
  return out;
}

// A chip chosen and a button pressed for it.
void Give(ControlsEdit* edit, PadTarget target, int hand, Control control)
{
  edit->Choose(target);
  CHECK(edit->IsListening());
  edit->Update({}, 0.01f, false);
  edit->Update(Down(hand, control), 0.01f, false);
  CHECK(!edit->IsListening());
}
}  // namespace

int main()
{
  const GamepadState ds5 = Pad(0x054c, 0x0ce6, 6, "DualSense Wireless Controller");
  const GamepadState xbox = Pad(0x045e, 0x0b12, 3);
  const GamepadState nintendo = Pad(0x057e, 0x2009, 7);
  constexpr PadFamily DS = PadFamily::DualShock;
  constexpr PadFamily PSP = PadFamily::Psp;

  // Names
  CHECK(GamepadKey(ds5) == "054c0ce6");
  CHECK(GamepadKey(Pad(0, 0, 0, "My Pad 2")) == "my-pad-2");
  CHECK(GetGamepadName(ds5) == "DualSense");
  CHECK(GetGamepadName(Pad(0x2dc8, 0x6006, 1, "8BitDo Pro 2")) == "8BitDo Pro 2");
  CHECK(GetGamepadName(Pad(1, 1, 0)) == "Gamepad");
  CHECK(GetGamepadSourceName(ds5, {1, kA}) == "Cross");
  CHECK(GetGamepadSourceName(ds5, {0, kBumper}) == "L1");
  CHECK(GetGamepadSourceName(ds5, {0, kView}) == "Create");
  CHECK(GetGamepadSourceName(ds5, {1, kGuide}) == "PS");
  CHECK(GetGamepadSourceName(ds5, {0, kDpadUp}) == "D-Pad Up");
  CHECK(GetGamepadSourceName(xbox, {1, kTrigger}) == "RT");
  CHECK(GetGamepadSourceName(nintendo, {1, kA}) == "B");
  CHECK(GetGamepadSourceName(nintendo, {1, kMenu}) == "Plus");
  // Every button that can be given has a name of its own in the store, and is found by it.
  for (const Source& source : GetListenable(Profile::Gamepad))
  {
    const std::string name = GetSourceName(Profile::Gamepad, source);
    CHECK(!name.empty());
    CHECK(FindSource(Profile::Gamepad, name) == source);
    CHECK(source.control != kGrip && source.control != kView);
  }

  // The defaults are the Frame's, with no Open Menu.
  MemorySettingsStore store;
  StoredBindings b = ReadGamepadBindings(store, GamepadKey(ds5), DS, "");
  CHECK(b.bindings == DefaultBindings(Profile::Frame, DS));
  CHECK(b.bindings[PadTarget::OpenMenu].empty());
  CHECK(!b.own);

  // Edit Controls: Cross gets Circle's button (swapped), Open Menu the PS button.
  ControlsEdit edit;
  edit.Begin(Profile::Gamepad, DS, b.bindings);
  Give(&edit, PadTarget::Cross, 1, kB);
  Give(&edit, PadTarget::OpenMenu, 1, kGuide);
  WriteGamepadBindings(store, GamepadKey(ds5), DS, edit.GetBindings(), false, "");
  b = ReadGamepadBindings(store, GamepadKey(ds5), DS, "");
  CHECK(b.bindings == edit.GetBindings());
  CHECK(DescribeGamepadBinding(ds5, b.bindings[PadTarget::Cross]) == "Circle");
  CHECK(DescribeGamepadBinding(ds5, b.bindings[PadTarget::Circle]) == "Cross");
  CHECK(DescribeGamepadBinding(ds5, b.bindings[PadTarget::OpenMenu]) == "PS");
  // The PSP's table is its own; Open Menu is the same. Another kind has none of it.
  b = ReadGamepadBindings(store, GamepadKey(ds5), PSP, "");
  CHECK(DescribeGamepadBinding(ds5, b.bindings[PadTarget::Cross]) == "Cross");
  CHECK(DescribeGamepadBinding(ds5, b.bindings[PadTarget::OpenMenu]) == "PS");
  CHECK(ReadGamepadBindings(store, GamepadKey(xbox), DS, "").bindings == DefaultBindings(Profile::Gamepad, DS));
  // The headset's tables are not touched, and nothing of the headset's listens for Open Menu.
  CHECK(ReadBindings(store, Profile::Frame, DS, "").bindings == DefaultBindings(Profile::Frame, DS));
  ControlsEdit headset;
  headset.Begin(Profile::Frame, DS, DefaultBindings(Profile::Frame, DS));
  headset.Choose(PadTarget::OpenMenu);
  CHECK(!headset.IsListening());

  // A button of the game's given to Open Menu: the game's control has none.
  edit.Begin(Profile::Gamepad, DS, DefaultBindings(Profile::Gamepad, DS));
  Give(&edit, PadTarget::OpenMenu, 1, kStick);
  CHECK(DescribeGamepadBinding(ds5, edit.GetBindings()[PadTarget::R3]) == "None");

  // A game's own: from the global one, then on its own.
  const std::string game = "SLUS-20946";
  CHECK(!HasOwnBindings(store, game));
  SetOwnBindings(store, true, game);
  CHECK(HasOwnGamepadBindings(store, game));
  b = ReadGamepadBindings(store, GamepadKey(ds5), DS, game);
  CHECK(b.own && DescribeGamepadBinding(ds5, b.bindings[PadTarget::Cross]) == "Circle");
  WriteGamepadBindings(store, GamepadKey(ds5), DS, DefaultBindings(Profile::Gamepad, DS), true, game);
  b = ReadGamepadBindings(store, GamepadKey(ds5), DS, game);
  CHECK(b.bindings[PadTarget::OpenMenu].empty());  // none here, whatever the global one has
  CHECK(DescribeGamepadBinding(ds5, b.bindings[PadTarget::Cross]) == "Cross");
  CHECK(DescribeGamepadBinding(ds5, ReadGamepadBindings(store, GamepadKey(ds5), DS, "").bindings[PadTarget::Cross]) ==
        "Circle");
  SetOwnBindings(store, false, game);
  CHECK(!HasOwnBindings(store, game));
  CHECK(!ReadGamepadBindings(store, GamepadKey(ds5), DS, game).own);

  // Reset, and Use This Device
  ResetGamepadBindings(store, GamepadKey(ds5), DS, false, "");
  CHECK(ReadGamepadBindings(store, GamepadKey(ds5), DS, "").bindings == DefaultBindings(Profile::Gamepad, DS));
  CHECK(GetUseGamepad(store, GamepadKey(ds5)));
  SetUseGamepad(store, GamepadKey(ds5), false);
  CHECK(!GetUseGamepad(store, GamepadKey(ds5)));
  CHECK(GetUseGamepad(store, GamepadKey(xbox)));

  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
