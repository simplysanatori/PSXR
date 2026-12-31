// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bindings model (bindings.h), Edit Controls' listening and Share Buttons (controls_edit.h),
// and PadFilter reading the table. A plain executable: no framework.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "vr/input/bindings.h"
#include "vr/input/controls_edit.h"
#include "vr/input/pad_filter.h"
#include "vr/settings_store.h"

using namespace PSXR::VR;
using namespace PSXR::VR::Input;

namespace
{
int g_checks = 0;
int g_failed = 0;
int g_tests = 0;
const char* g_name = "";

#define CHECK(cond)                                                                     \
  do                                                                                    \
  {                                                                                     \
    ++g_checks;                                                                         \
    if (!(cond))                                                                        \
    {                                                                                   \
      ++g_failed;                                                                       \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name, #cond); \
    }                                                                                   \
  } while (0)

struct Entry
{
  const char* name;
  void (*fn)();
};
std::vector<Entry>& Tests()
{
  static std::vector<Entry> tests;
  return tests;
}

#define TEST(name)                                     \
  void name();                                         \
  struct name##_reg                                    \
  {                                                    \
    name##_reg() { Tests().push_back({#name, name}); } \
  } name##_instance;                                   \
  void name()

constexpr int L = 0;
constexpr int R = 1;
constexpr uint32_t CROSS = JoypadBit(RETRO_DEVICE_ID_JOYPAD_B);
constexpr uint32_t CIRCLE = JoypadBit(RETRO_DEVICE_ID_JOYPAD_A);
constexpr uint32_t SQUARE = JoypadBit(RETRO_DEVICE_ID_JOYPAD_Y);
constexpr uint32_t START = JoypadBit(RETRO_DEVICE_ID_JOYPAD_START);
constexpr uint32_t SELECT = JoypadBit(RETRO_DEVICE_ID_JOYPAD_SELECT);

constexpr uint32_t R1_BIT = JoypadBit(RETRO_DEVICE_ID_JOYPAD_R);

using enum PadTarget;

std::string Describe(Profile profile, PadFamily family, const Bindings& b, PadTarget t)
{
  return DescribeBinding(profile, family, t, b[t]);
}

std::vector<Source> On(Profile profile, std::initializer_list<const char*> names)
{
  std::vector<Source> out;
  for (const char* name : names)
    out.push_back(*FindSource(profile, name));
  return out;
}

// ---- The table ----

// docs/CONTROLS.md, the first table of each headset.
TEST(defaults_are_controls_md)
{
  const Bindings frame = DefaultBindings(Profile::Frame, PadFamily::DualShock);
  const auto f = [&](PadTarget t) { return Describe(Profile::Frame, PadFamily::DualShock, frame, t); };
  CHECK(f(Cross) == "A");
  CHECK(f(Circle) == "B");
  CHECK(f(Square) == "X");
  CHECK(f(Triangle) == "Y");
  CHECK(f(L1) == "Left Bumper");
  CHECK(f(R1) == "Right Bumper");
  CHECK(f(L2) == "Left Trigger");
  CHECK(f(R2) == "Right Trigger");
  CHECK(f(L3) == "Left Stick click");
  CHECK(f(R3) == "Right Stick click");
  CHECK(f(Select) == "View");
  CHECK(f(Start) == "Menu");
  CHECK(f(Up) == "D-Pad Up");
  CHECK(f(Right) == "D-Pad Right");

  const Bindings fpsp = DefaultBindings(Profile::Frame, PadFamily::Psp);
  CHECK(Describe(Profile::Frame, PadFamily::Psp, fpsp, L1) == "Left Bumper");
  CHECK(fpsp[L2].empty() && fpsp[L3].empty() && fpsp[R3].empty());
  CHECK(std::string(GetTargetName(PadFamily::Psp, L1)) == "L");
  CHECK(std::string(GetTargetName(PadFamily::Psp, L2)).empty());
  CHECK(GetTargets(PadFamily::Psp).size() == 12);
  CHECK(GetTargets(PadFamily::DualShock).size() == NUM_PAD_TARGETS - 1);  // all but Open Menu

  const Bindings quest = DefaultBindings(Profile::Quest, PadFamily::DualShock);
  const auto q = [&](PadTarget t) { return Describe(Profile::Quest, PadFamily::DualShock, quest, t); };
  CHECK(q(Cross) == "A");
  CHECK(q(Square) == "X");
  CHECK(q(L1) == "Left Trigger");
  CHECK(q(R1) == "Right Trigger");
  CHECK(q(L2) == "Left Grip");
  CHECK(q(R2) == "Right Grip");
  CHECK(q(L3) == "Left Stick click");
  CHECK(q(R3) == "Right Stick click");
  CHECK(q(Start) == "Menu");
  CHECK(q(Select) == "Menu then A");
  CHECK(q(Up) == "Left Stick (D-Pad mode)");

  const Bindings qpsp = DefaultBindings(Profile::Quest, PadFamily::Psp);
  CHECK(Describe(Profile::Quest, PadFamily::Psp, qpsp, Up) == "Right Stick");
  CHECK(Describe(Profile::Quest, PadFamily::Psp, qpsp, L1) == "Left Trigger");
  CHECK(Describe(Profile::Quest, PadFamily::Psp, qpsp, Select) ==
        "Right Stick click or Menu then A");
}

TEST(names_round_trip)
{
  for (const Profile p : {Profile::Frame, Profile::Quest})
  {
    for (const Source s : GetListenable(p))
    {
      const std::string name = GetSourceName(p, s);
      CHECK(!name.empty());
      CHECK(FindSource(p, name) == s);
    }
  }
  // The grips and the modifier keep their own jobs.
  for (const Source s : GetListenable(Profile::Frame))
    CHECK(s.control != kGrip && s.control != kView);
  for (const Source s : GetListenable(Profile::Quest))
    CHECK(s.control != kGrip && s.control != kMenu);
  // Quest has no View, bumpers or D-Pad.
  CHECK(!FindSource(Profile::Quest, "View"));
  CHECK(!FindSource(Profile::Quest, "Left Bumper"));
  CHECK(!FindSource(Profile::Quest, "D-Pad Up"));
  // A, B, X, Y: one of each, either hand reads as it.
  CHECK(GetSourceName(Profile::Frame, {L, kX}) == "X");
}

TEST(format_and_parse)
{
  for (const Profile p : {Profile::Frame, Profile::Quest})
  {
    for (const PadFamily f : {PadFamily::DualShock, PadFamily::Psp})
    {
      const Bindings d = DefaultBindings(p, f);
      CHECK(ParseBindings(p, f, FormatBindings(p, f, d)) == d);
      CHECK(ParseBindings(p, f, "") == d);
    }
  }
  const std::string text = FormatBindings(Profile::Frame, PadFamily::DualShock,
                                          DefaultBindings(Profile::Frame, PadFamily::DualShock));
  CHECK(text.starts_with("cross=A;circle=B;square=X;triangle=Y;l1=Left Bumper;"));
  // Missing targets keep their default, an unknown name is dropped, an empty one is none.
  const Bindings b = ParseBindings(Profile::Frame, PadFamily::DualShock,
                                   "cross=B|Nonsense; circle = A ;l2=;bogus=A");
  CHECK(b[Cross] == On(Profile::Frame, {"B"}));
  CHECK(b[Circle] == On(Profile::Frame, {"A"}));
  CHECK(b[L2].empty());
  CHECK(b[Square] == On(Profile::Frame, {"X"}));
}

// Share Buttons: loading a table keeps a button on every control that has it.
TEST(loading_keeps_shared_buttons)
{
  Bindings b = DefaultBindings(Profile::Frame, PadFamily::DualShock);
  b[Cross] = On(Profile::Frame, {"A", "Right Bumper"});
  b[Circle] = On(Profile::Frame, {"B", "A"});
  const Bindings back = ParseBindings(Profile::Frame, PadFamily::DualShock,
                                      FormatBindings(Profile::Frame, PadFamily::DualShock, b));
  CHECK(back == b);
  CHECK(back[R1] == On(Profile::Frame, {"Right Bumper"}));
  CHECK(Describe(Profile::Frame, PadFamily::DualShock, back, Circle) == "B or A");

  // Through the store, global and per game.
  MemorySettingsStore store;
  WriteBindings(store, Profile::Frame, PadFamily::DualShock, b, false, {});
  CHECK(ReadBindings(store, Profile::Frame, PadFamily::DualShock, {}).bindings == b);
  CHECK(!ReadBindings(store, Profile::Frame, PadFamily::DualShock, "SLUS-20946").own);
  CHECK(ReadBindings(store, Profile::Frame, PadFamily::DualShock, "SLUS-20946").bindings == b);
  // And PadFilter presses both.
  PadFilter filter;
  PadConfig config;
  config.console = Console::PS2;
  config.bindings = ReadBindings(store, Profile::Frame, PadFamily::DualShock, {}).bindings;
  filter.SetConfig(config);
  ControllerState c;
  int64_t now = 1'000'000'000;
  filter.Update(c, now, false);
  c.right.buttons = Bit(kA);
  const PadOutput out = filter.Update(c, now += 10'000'000, false);
  CHECK(out.joypad == (CROSS | CIRCLE));
  c.right.buttons = Bit(kBumper);
  CHECK(filter.Update(c, now += 10'000'000, false).joypad == (CROSS | R1_BIT));
}

TEST(store_per_game)
{
  MemorySettingsStore store;
  const std::string game = "SCUS-94900";
  const auto read = [&](const std::string& g) {
    return ReadBindings(store, Profile::Quest, PadFamily::DualShock, g);
  };
  CHECK(!HasOwnBindings(store, game));
  CHECK(read(game).bindings == DefaultBindings(Profile::Quest, PadFamily::DualShock));
  // Per-Game: a copy of the global table.
  Bindings global = DefaultBindings(Profile::Quest, PadFamily::DualShock);
  global[Cross] = On(Profile::Quest, {"B"});
  WriteBindings(store, Profile::Quest, PadFamily::DualShock, global, false, {});
  SetOwnBindings(store, true, game);
  CHECK(HasOwnBindings(store, game));
  CHECK(read(game).own);
  CHECK(read(game).bindings == global);
  // The game's own changes stay its own.
  Bindings own = global;
  own[Cross] = On(Profile::Quest, {"Y"});
  WriteBindings(store, Profile::Quest, PadFamily::DualShock, own, true, game);
  CHECK(read(game).bindings == own);
  CHECK(read({}).bindings == global);
  CHECK(read("SLUS-00001").bindings == global);
  // Reset to Default of the game's own: CONTROLS.md, still its own.
  ResetBindings(store, Profile::Quest, PadFamily::DualShock, true, game);
  CHECK(read(game).own);
  CHECK(read(game).bindings == DefaultBindings(Profile::Quest, PadFamily::DualShock));
  // Global again: the game's own go.
  SetOwnBindings(store, false, game);
  CHECK(!HasOwnBindings(store, game));
  CHECK(read(game).bindings == global);
  ResetBindings(store, Profile::Quest, PadFamily::DualShock, false, {});
  CHECK(read({}).bindings == DefaultBindings(Profile::Quest, PadFamily::DualShock));
  CHECK(GetGameBindingsKey(Profile::Quest, PadFamily::Psp, game) ==
        "Game/SCUS-94900/VR/controls_quest_psp");
}

// ---- Edit Controls ----

ControlsEdit Begin(Profile p, PadFamily f, bool share)
{
  ControlsEdit edit;
  edit.SetShareButtons(share);
  edit.Begin(p, f, DefaultBindings(p, f));
  return edit;
}

TEST(swap_when_not_shared)
{
  ControlsEdit edit = Begin(Profile::Frame, PadFamily::DualShock, false);
  CHECK(!edit.GetShareButtons());
  const auto& b = edit.GetBindings();
  // Cross gets B: Circle takes A.
  edit.Choose(Cross);
  CHECK(edit.IsListening());
  CHECK(edit.Press(*FindSource(Profile::Frame, "B")) == ControlsEdit::Event::Changed);
  CHECK(!edit.IsListening());
  CHECK(b[Cross] == On(Profile::Frame, {"B"}));
  CHECK(b[Circle] == On(Profile::Frame, {"A"}));
  CHECK((edit.TakeChanges() == std::vector{Circle, Cross}));
  // The same again: nothing changes.
  edit.Choose(Cross);
  CHECK(edit.Press(*FindSource(Profile::Frame, "B")) == ControlsEdit::Event::Cancelled);
  CHECK(edit.TakeChanges().empty());
  // A control with two keeps the other one and gets this one's.
  Bindings two = DefaultBindings(Profile::Frame, PadFamily::DualShock);
  two[L1] = On(Profile::Frame, {"Left Bumper", "X"});
  edit.Begin(Profile::Frame, PadFamily::DualShock, two);
  edit.Choose(Square);
  CHECK(edit.Press(*FindSource(Profile::Frame, "Left Bumper")) == ControlsEdit::Event::Changed);
  CHECK(b[Square] == On(Profile::Frame, {"Left Bumper"}));
  CHECK(b[L1] == On(Profile::Frame, {"X"}));
  // Choose twice: it stops listening.
  edit.Choose(Cross);
  edit.Choose(Cross);
  CHECK(!edit.IsListening());
}

TEST(share_adds)
{
  ControlsEdit edit = Begin(Profile::Frame, PadFamily::DualShock, true);
  CHECK(edit.GetShareButtons());
  const Bindings before = edit.GetBindings();
  const auto& b = edit.GetBindings();
  edit.Choose(Cross);
  CHECK(edit.Press(*FindSource(Profile::Frame, "B")) == ControlsEdit::Event::Changed);
  CHECK(b[Cross] == On(Profile::Frame, {"A", "B"}));
  CHECK(b[Circle] == On(Profile::Frame, {"B"}));
  CHECK((edit.TakeChanges() == std::vector{Cross}));
  CHECK(DescribeBinding(Profile::Frame, PadFamily::DualShock, Cross, b[Cross]) == "A or B");
  // Every other control is as it was.
  for (const PadTarget t : GetTargets(PadFamily::DualShock))
  {
    if (t != Cross)
      CHECK(b[t] == before[t]);
  }
  // A third.
  edit.Choose(Cross);
  CHECK(edit.Press(*FindSource(Profile::Frame, "Right Bumper")) == ControlsEdit::Event::Changed);
  CHECK(b[Cross] == On(Profile::Frame, {"A", "B", "Right Bumper"}));
  CHECK(b[R1] == On(Profile::Frame, {"Right Bumper"}));
}

TEST(share_removes_but_never_the_last)
{
  ControlsEdit edit = Begin(Profile::Quest, PadFamily::DualShock, true);
  const auto& b = edit.GetBindings();
  edit.Choose(Cross);
  CHECK(edit.Press(*FindSource(Profile::Quest, "B")) == ControlsEdit::Event::Changed);
  CHECK(b[Cross] == On(Profile::Quest, {"A", "B"}));
  // Pressed again: taken off.
  edit.Choose(Cross);
  CHECK(edit.Press(*FindSource(Profile::Quest, "A")) == ControlsEdit::Event::Changed);
  CHECK(b[Cross] == On(Profile::Quest, {"B"}));
  CHECK(b[Circle] == On(Profile::Quest, {"B"}));
  // Never the last one.
  edit.Choose(Cross);
  CHECK(edit.Press(*FindSource(Profile::Quest, "B")) == ControlsEdit::Event::Cancelled);
  CHECK(b[Cross] == On(Profile::Quest, {"B"}));
  CHECK(!edit.IsListening());
  // One without any gets its first (Quest's D-Pad).
  edit.Choose(Up);
  CHECK(edit.Press(*FindSource(Profile::Quest, "Y")) == ControlsEdit::Event::Changed);
  CHECK(b[Up] == On(Profile::Quest, {"Y"}));
  CHECK(b[Triangle] == On(Profile::Quest, {"Y"}));
}

// Off again after shares: a swap takes the button off every control that had it.
TEST(swap_after_shares)
{
  Bindings shared = DefaultBindings(Profile::Frame, PadFamily::DualShock);
  shared[Cross] = On(Profile::Frame, {"A", "B"});
  ControlsEdit edit;
  edit.Begin(Profile::Frame, PadFamily::DualShock, shared);
  const auto& b = edit.GetBindings();
  edit.Choose(Square);
  CHECK(edit.Press(*FindSource(Profile::Frame, "B")) == ControlsEdit::Event::Changed);
  CHECK(b[Square] == On(Profile::Frame, {"B"}));
  CHECK(b[Cross] == On(Profile::Frame, {"A", "X"}));
  CHECK(b[Circle] == On(Profile::Frame, {"X"}));
}

TEST(listening_through_update)
{
  ControlsEdit edit = Begin(Profile::Frame, PadFamily::DualShock, false);
  ControllerState c;
  // A held when it starts is not the answer.
  c.right.buttons = Bit(kA);
  edit.Choose(Triangle);
  CHECK(edit.Update(c, 0.01f, false) == ControlsEdit::Event::None);
  CHECK(edit.Update(c, 0.01f, false) == ControlsEdit::Event::None);
  CHECK(edit.IsListening());
  // The grips and View are not answers.
  c.right.buttons = 0;
  c.left.grip = 1.0f;
  c.left.buttons = Bit(kView);
  CHECK(edit.Update(c, 0.01f, false) == ControlsEdit::Event::None);
  CHECK(edit.IsListening());
  // The left trigger by its value.
  c.left.trigger = 0.9f;
  CHECK(edit.Update(c, 0.01f, false) == ControlsEdit::Event::Changed);
  CHECK(edit.GetBindings()[Triangle] == On(Profile::Frame, {"Left Trigger"}));
  CHECK(edit.GetBindings()[L2] == On(Profile::Frame, {"Y"}));

  // The countdown, then it stops.
  c = {};
  edit.Choose(Cross);
  CHECK(GetPrompt(edit) == "Press a Button…");
  edit.Update(c, 0.0f, false);
  edit.Update(c, 3.5f, false);
  CHECK(edit.GetCountdown() == 3);
  CHECK(GetPrompt(edit) == "Press a Button… 3");
  CHECK(edit.Update(c, 3.0f, false) == ControlsEdit::Event::Cancelled);
  CHECK(!edit.IsListening());
  CHECK(GetPrompt(edit).empty());

  // On Cancel, the trigger cancels.
  edit.Choose(Cross);
  edit.Update(c, 0.01f, true);
  c.right.trigger = 1.0f;
  CHECK(edit.Update(c, 0.01f, true) == ControlsEdit::Event::Cancelled);
  CHECK(edit.GetBindings()[Cross] == On(Profile::Frame, {"A"}));
}

// PadFilter: the table's buttons, Face Buttons and Shoulders on top of it, taps of View and Menu.
TEST(pad_filter_reads_the_table)
{
  PadFilter filter;
  PadConfig config;
  config.profile = Profile::Quest;
  config.console = Console::PS2;
  Bindings b = DefaultBindings(Profile::Quest, PadFamily::DualShock);
  b[Square] = On(Profile::Quest, {"Right Trigger"});  // R1 still has it too
  b[Start] = On(Profile::Quest, {"Menu", "Left Stick click"});
  config.bindings = b;
  filter.SetConfig(config);
  ControllerState c;
  int64_t now = 1'000'000'000;
  const auto step = [&] { return filter.Update(c, now += 10'000'000, false).joypad; };
  step();
  c.right.trigger = 1.0f;
  CHECK(step() == (SQUARE | R1_BIT));
  // Shoulders L2 and R2: the trigger reads as the grip it was swapped with.
  config.shoulders = Shoulders::TriggersAsL2R2;
  filter.SetConfig(config);
  CHECK((step() & (SQUARE | R1_BIT)) == 0);
  c.right.trigger = 0.0f;
  c.right.grip = 1.0f;
  CHECK((step() & (SQUARE | R1_BIT)) == (SQUARE | R1_BIT));
  c = {};
  step();
  c.left.buttons = Bit(kStick);
  CHECK((step() & START) == START);
  c = {};
  step();
  // Menu's tap is Start's still; on Quest Menu then A is Select.
  c.left.buttons = Bit(kMenu);
  step();
  c.left.buttons = 0;
  CHECK((step() & START) == START);
  for (int i = 0; i < 20; ++i)
    step();
  c.left.buttons = Bit(kMenu);
  step();
  c.right.buttons = Bit(kA);
  uint32_t seen = 0;
  for (int i = 0; i < 3; ++i)
    seen |= step();
  CHECK((seen & SELECT) == SELECT);
  CHECK((seen & CROSS) == 0);

  // Frame: View's tap on another control.
  PadFilter frame;
  PadConfig fc;
  fc.console = Console::PS1;
  Bindings fb = DefaultBindings(Profile::Frame, PadFamily::DualShock);
  fb[Select] = On(Profile::Frame, {"X"});
  fb[Square] = On(Profile::Frame, {"View"});
  fc.bindings = fb;
  frame.SetConfig(fc);
  ControllerState fcs;
  const auto fstep = [&] { return frame.Update(fcs, now += 10'000'000, false).joypad; };
  fstep();
  fcs.left.buttons = Bit(kView);
  fstep();
  fcs.left.buttons = 0;
  CHECK(fstep() == SQUARE);
  for (int i = 0; i < 20; ++i)
    fstep();
  fcs.right.buttons = Bit(kX);
  CHECK(fstep() == SELECT);

}
}  // namespace

int main()
{
  for (const Entry& test : Tests())
  {
    g_name = test.name;
    const int before = g_failed;
    ++g_tests;
    test.fn();
    std::printf("%-40s %s\n", test.name, g_failed == before ? "ok" : "FAILED");
  }
  std::printf("%d tests, %d checks, %d failed\n", g_tests, g_checks, g_failed);
  return g_failed ? 1 : 0;
}
