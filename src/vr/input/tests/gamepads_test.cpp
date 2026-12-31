// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Gamepads beside the headset's controllers (gamepads.h). A plain executable: no framework.
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "vr/input/gamepads.h"

using namespace PSXR::VR::Input;

namespace
{
int g_checks = 0;
int g_failed = 0;
const char* g_name = "";

#define CHECK(cond)                                                                  \
  do                                                                                 \
  {                                                                                  \
    ++g_checks;                                                                      \
    if (!(cond))                                                                     \
    {                                                                                \
      ++g_failed;                                                                    \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond); \
    }                                                                                \
  } while (0)

constexpr int64_t MS = 1'000'000;
constexpr int64_t FRAME = 11 * MS;
constexpr uint32_t CROSS = JoypadBit(RETRO_DEVICE_ID_JOYPAD_B);
constexpr uint32_t CIRCLE = JoypadBit(RETRO_DEVICE_ID_JOYPAD_A);
constexpr uint32_t START = JoypadBit(RETRO_DEVICE_ID_JOYPAD_START);
constexpr uint32_t SELECT = JoypadBit(RETRO_DEVICE_ID_JOYPAD_SELECT);

GamepadState Pad(uint32_t instance, uint16_t vendor, uint16_t product)
{
  GamepadState pad;
  pad.instance = instance;
  pad.vendor = vendor;
  pad.product = product;
  pad.steam_virtual = vendor == 0x28de && product == 0x11ff;
  return pad;
}

// Frames of 11 ms; what they gave.
struct Rig
{
  std::vector<GamepadState> pads;
  ControllerState headset;
  bool frame = true;
  bool blocked = false;
  GamepadSettings settings;
  Gamepads gamepads;
  int64_t now = 1000 * MS;
  Gamepads::Output last;
  uint32_t joypad = 0;
  int open_menu = 0, quick_save = 0, fast_forward = 0, vr_or_flat = 0, stop = 0;
  int cross = 0;  // times it went down

  void Clear()
  {
    joypad = 0;
    cross = open_menu = quick_save = fast_forward = vr_or_flat = stop = 0;
  }
  void Run(int64_t ms)
  {
    for (const int64_t end = now + ms * MS; now < end; now += FRAME)
    {
      const uint32_t was = last.game.joypad;
      last = gamepads.Update(pads, headset, frame, [this](const GamepadState&) { return settings; }, now,
                             blocked);
      for (GamepadState& pad : pads)
        pad.pressed[0] = pad.pressed[1] = 0;
      joypad |= last.game.joypad;
      cross += (last.game.joypad & ~was & CROSS) != 0;
      open_menu += last.game.events.open_menu;
      quick_save += last.game.events.quick_save;
      fast_forward += last.game.events.fast_forward;
      vr_or_flat += last.game.events.vr_or_flat;
      stop += last.game.events.stop;
    }
  }
  void Hold(size_t pad, int hand, Control control, bool down)
  {
    HandState& h = hand == 0 ? pads[pad].held.left : pads[pad].held.right;
    h.buttons = down ? h.buttons | Bit(control) : h.buttons & ~Bit(control);
  }
  void Tap(size_t pad, int hand, Control control, int64_t ms = 100)
  {
    Hold(pad, hand, control, true);
    Run(ms);
    Hold(pad, hand, control, false);
    Run(150);
  }
};

void Plays()
{
  // On Quest's controllers too: the gamepad has the Frame's buttons.
  for (const bool frame : {true, false})
  {
    Rig rig;
    rig.frame = frame;
    rig.pads = {Pad(1, 0x054c, 0x0ce6)};
    rig.Run(1100);
    CHECK(rig.joypad == 0);
    rig.Tap(0, 1, kA);
    CHECK(rig.joypad == CROSS);
    CHECK(rig.cross == 1);
    rig.Clear();
    rig.Tap(0, 1, kMenu);
    CHECK(rig.joypad == START);
    CHECK(rig.open_menu == 0);
    rig.Clear();
    rig.Tap(0, 0, kView);
    CHECK(rig.joypad == SELECT);
    rig.Clear();
    rig.Tap(0, 1, kMenu, 1100);
    CHECK(rig.joypad == 0);
    CHECK(rig.open_menu == 1);
    rig.Clear();
    rig.Hold(0, 0, kView, true);
    rig.Run(50);
    rig.Tap(0, 1, kBumper);
    rig.Hold(0, 0, kView, false);
    rig.Run(300);
    CHECK(rig.quick_save == 1);
    CHECK(rig.joypad == 0);
    rig.Clear();
    rig.pads[0].held.left.stick_x = 1.0f;
    rig.Run(20);
    CHECK(rig.last.game.left_x == 32767);
  }
}

void ShortTap()
{
  Rig rig;
  rig.pads = {Pad(1, 0x054c, 0x0ce6)};
  rig.Run(100);
  rig.pads[0].pressed[1] = Bit(kA);  // down and up between two frames
  rig.Run(50);
  CHECK(rig.cross == 1);
}

void HeldAsItComes()
{
  Rig rig;
  rig.pads = {Pad(1, 0x045e, 0x02fd)};
  rig.Hold(0, 1, kA, true);
  rig.Hold(0, 1, kMenu, true);
  rig.Run(1500);
  CHECK(rig.joypad == 0);
  CHECK(rig.open_menu == 0);
  // The four of VR or Flat still down from the switch: no switch back.
  rig.pads = {Pad(2, 0x045e, 0x02fd)};
  for (int h = 0; h < 2; ++h)
    rig.Hold(0, h, kBumper, true);
  rig.Hold(0, 0, kView, true);
  rig.Hold(0, 1, kMenu, true);
  rig.Run(1500);
  CHECK(rig.vr_or_flat == 0);
  // A pad that went lets go.
  rig.pads.clear();
  rig.Run(20);
  CHECK(!rig.last.any);
  CHECK(rig.last.game.joypad == 0);
}

void ShownTwice()
{
  Rig rig;
  rig.pads = {Pad(1, 0x045e, 0x02fd), Pad(2, 0x045e, 0x02fd)};
  rig.Run(1100);
  // The second a frame later than the first.
  const auto both = [&rig](int hand, Control control, int64_t ms) {
    rig.Hold(0, hand, control, true);
    rig.Run(11);
    rig.Hold(1, hand, control, true);
    rig.Run(ms);
    rig.Hold(0, hand, control, false);
    rig.Run(11);
    rig.Hold(1, hand, control, false);
    rig.Run(150);
  };
  both(1, kA, 100);
  CHECK(rig.cross == 1);
  both(1, kMenu, 1200);
  CHECK(rig.open_menu == 1);
  rig.Clear();
  for (const size_t pad : {0, 1})
    rig.Hold(pad, 0, kView, true);
  rig.Run(50);
  rig.Hold(0, 1, kTrigger, true);
  rig.Run(11);
  rig.Hold(1, 1, kTrigger, true);
  rig.Run(100);
  CHECK(rig.fast_forward == 1);  // a toggle: twice would undo it
}

void Echo()
{
  // Steam's gamepad for the Frame's controllers: the same presses, a frame before or after.
  Rig rig;
  rig.pads = {Pad(1, 0x28de, 0x11ff)};
  rig.Run(100);
  const Control order[] = {kA, kB, kX, kA, kMenu, kA};
  int i = 0;
  for (const Control control : order)
  {
    const bool pad_first = (i++ & 1) != 0;
    const uint32_t bit = Bit(control);
    if (pad_first)
      rig.Hold(0, 1, control, true);
    else
      rig.headset.right.buttons = bit;
    rig.Run(22);
    rig.Hold(0, 1, control, true);
    rig.headset.right.buttons = bit;
    rig.Run(control == kMenu ? 1300 : 100);
    rig.Hold(0, 1, control, false);
    rig.headset.right.buttons = 0;
    rig.Run(150);
  }
  CHECK(rig.joypad == 0);
  CHECK(rig.open_menu == 0);
  CHECK(!rig.last.any);  // known now: it leaves the list
  // Its stick with the Frame's, before anything is known.
  Rig stick;
  stick.pads = {Pad(1, 0x28de, 0x11ff)};
  stick.pads[0].held.left.stick_x = 1.0f;
  stick.headset.left.stick_x = 1.0f;
  stick.Run(50);
  CHECK(stick.last.game.left_x == 0);

  // A real gamepad behind it: its presses come alone. The first ones 80 ms late, then at once.
  Rig real;
  real.pads = {Pad(1, 0x28de, 0x11ff)};
  real.Run(100);
  for (int n = 0; n < 5; ++n)
    real.Tap(0, 1, kA, 150);
  CHECK(real.cross == 5);
  real.headset.right.buttons = Bit(kA);  // both at once now: a player with both
  real.Hold(0, 1, kA, true);
  real.Run(22);
  CHECK(real.last.game.joypad == CROSS);

  // The Frame's own by its number: never.
  Rig own;
  own.pads = {Pad(1, 0x28de, 0x2200)};
  own.Run(100);
  own.Tap(0, 1, kA);
  CHECK(own.joypad == 0 && !own.last.any);
  // Valve's gamepads do.
  own.pads = {Pad(2, 0x28de, 0x1302)};
  own.Run(100);
  own.Tap(0, 1, kA);
  CHECK(own.joypad == CROSS);
}

void SteamCopy()
{
  // A Switch Pro Controller and Steam's copy of it by label: one press, and only B's.
  Rig rig;
  rig.pads = {Pad(1, 0x057e, 0x2009), Pad(2, 0x28de, 0x11ff)};
  rig.pads[0].nintendo = true;
  rig.Run(100);
  for (int n = 0; n < 4; ++n)
  {
    rig.Hold(0, 1, kB, true);  // its A, on the right
    rig.Run(11);
    rig.Hold(1, 1, kA, true);
    rig.Run(150);
    rig.Hold(0, 1, kB, false);
    rig.Hold(1, 1, kA, false);
    rig.Run(150);
  }
  CHECK(rig.joypad == CIRCLE);
  CHECK(rig.gamepads.Connected().size() == 1);
}

void InTheMenu()
{
  Rig rig;
  rig.pads = {Pad(1, 0x057e, 0x2009)};
  rig.pads[0].nintendo = true;
  rig.Run(100);
  rig.blocked = true;
  rig.Hold(0, 1, kB, true);  // the A on the right
  rig.Run(50);
  CHECK(rig.last.menu.accept && !rig.last.menu.back);
  CHECK(rig.last.game.joypad == 0);
  // The press that closed it isn't the game's.
  rig.blocked = false;
  rig.Run(50);
  CHECK(rig.joypad == 0);
  rig.Hold(0, 1, kB, false);
  rig.Run(50);
  rig.Tap(0, 1, kB);
  CHECK(rig.joypad == CIRCLE);  // the game's by place
}

void BoundByHand()
{
  Rig rig;
  rig.pads = {Pad(1, 0x054c, 0x0ce6)};
  rig.pads[0].plays = false;
  rig.Run(1100);
  rig.Tap(0, 1, kA);
  rig.Tap(0, 1, kMenu);
  CHECK(rig.joypad == 0);
  rig.Hold(0, 0, kView, true);
  rig.Run(50);
  rig.Tap(0, 1, kBumper);
  rig.Hold(0, 0, kView, false);
  rig.Run(300);
  CHECK(rig.quick_save == 0);
  rig.Tap(0, 1, kMenu, 1200);
  CHECK(rig.open_menu == 1);
}

void UseThisDevice()
{
  Rig rig;
  rig.settings.use = false;
  rig.pads = {Pad(1, 0x054c, 0x0ce6)};
  rig.Run(100);
  rig.Tap(0, 1, kA);
  rig.Tap(0, 1, kMenu, 1200);
  CHECK(rig.joypad == 0 && rig.open_menu == 0);
  rig.blocked = true;
  rig.Hold(0, 1, kA, true);
  rig.Run(50);
  CHECK(rig.last.menu.accept);
}

void OpenMenuButton()
{
  Rig rig;
  rig.settings.open_menu = {{1, kGuide}};
  rig.pads = {Pad(1, 0x054c, 0x0ce6)};
  rig.Run(100);
  rig.Tap(0, 1, kGuide);
  CHECK(rig.open_menu == 1);
  CHECK(rig.joypad == 0);
  // And shuts it; on a button the menu has a job for it does not.
  rig.blocked = true;
  rig.Tap(0, 1, kGuide);
  CHECK(rig.open_menu == 2);
  Rig a;
  a.settings.open_menu = {{1, kA}};
  a.pads = {Pad(1, 0x054c, 0x0ce6)};
  a.Run(100);
  a.Tap(0, 1, kA);
  CHECK(a.open_menu == 1 && a.joypad == 0);
  a.blocked = true;
  a.Hold(0, 1, kA, true);
  a.Run(100);
  CHECK(a.open_menu == 1 && a.last.menu.accept);
  // Edit Controls gives it one: the same press does not shut the menu, the next one does.
  Rig edit;
  edit.pads = {Pad(1, 0x054c, 0x0ce6)};
  edit.blocked = true;
  edit.Run(100);
  edit.Hold(0, 1, kGuide, true);
  edit.Run(50);
  edit.settings.open_menu = {{1, kGuide}};
  edit.gamepads.Refresh();
  edit.Run(50);
  edit.Hold(0, 1, kGuide, false);
  edit.Run(50);
  CHECK(edit.open_menu == 0);
  edit.Tap(0, 1, kGuide);
  CHECK(edit.open_menu == 1);
}

void Merge()
{
  PadOutput a;
  a.joypad = CROSS;
  a.left_x = 1000;
  PadOutput b;
  b.joypad = CIRCLE;
  b.left_y = -2000;
  b.events.quick_load = true;
  MergeInto(b, &a);
  CHECK(a.joypad == (CROSS | CIRCLE));
  CHECK(a.left_x == 0 && a.left_y == -2000);
  CHECK(a.events.quick_load);
  // The box: what is posted, a tap kept until it is taken, once.
  GamepadBox box;
  GamepadState pad = Pad(1, 1, 1);
  pad.pressed[1] = Bit(kA);
  box.Post({pad});
  pad.pressed[1] = 0;
  box.Post({pad});
  std::vector<GamepadState> out;
  box.Take(&out);
  CHECK(out.size() == 1 && out[0].pressed[1] == Bit(kA));
  box.Take(&out);
  CHECK(out[0].pressed[1] == 0);
}

// The one that rumbles: what played last, and never the Frame's controllers as Steam shows them.
void InUse()
{
  Rig rig;
  rig.pads = {Pad(1, 0x054c, 0x0ce6), Pad(2, 0x045e, 0x02fd)};
  rig.pads[0].device = "SDL-0";
  rig.pads[1].device = "SDL-1";
  rig.Run(1100);
  CHECK(rig.gamepads.InUse().empty());
  rig.Tap(0, 1, kA);
  CHECK(rig.gamepads.InUse() == "SDL-0");
  rig.pads[1].held.left.stick_x = 1.0f;
  rig.Run(20);
  CHECK(rig.gamepads.InUse() == "SDL-1");
  rig.pads[1].held.left.stick_x = 0.0f;
  rig.Run(20);
  CHECK(rig.gamepads.InUse() == "SDL-1");
  rig.headset.right.buttons = Bit(kA);
  rig.Run(20);
  CHECK(rig.gamepads.InUse().empty());
  rig.headset.right.buttons = 0;
  rig.Tap(1, 1, kA);
  CHECK(rig.gamepads.InUse() == "SDL-1");
  rig.pads.pop_back();
  rig.Run(20);
  CHECK(rig.gamepads.InUse().empty());
  Rig steam;  // not in Edit Controls' list either, until it is known to be a real one
  steam.pads = {Pad(1, 0x28de, 0x11ff)};
  steam.pads[0].device = "SDL-0";
  steam.Run(100);
  CHECK(steam.gamepads.Connected().empty() && steam.gamepads.InUse().empty());
  for (int n = 0; n < 3; ++n)
    steam.Tap(0, 1, kA, 150);
  CHECK(steam.gamepads.Connected().size() == 1 && steam.gamepads.InUse() == "SDL-0");
}
}  // namespace

int main()
{
  const std::pair<const char*, void (*)()> tests[] = {
      {"plays", Plays},        {"short tap", ShortTap},     {"held as it comes", HeldAsItComes},
      {"shown twice", ShownTwice}, {"echo", Echo},          {"steam copy", SteamCopy},
      {"in the menu", InTheMenu},  {"bound by hand", BoundByHand}, {"use this device", UseThisDevice},
      {"open menu", OpenMenuButton}, {"merge", Merge},
      {"in use", InUse}};
  for (const auto& [name, run] : tests)
  {
    g_name = name;
    run();
  }
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
