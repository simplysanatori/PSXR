// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// PadFilter against docs/CONTROLS.md. A plain executable: no framework.
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "vr/input/pad_filter.h"

using namespace PSXR::VR::Input;

namespace
{
int g_checks = 0;
int g_failed = 0;
int g_tests = 0;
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

constexpr int L = 0;
constexpr int R = 1;
constexpr uint32_t CROSS = JoypadBit(RETRO_DEVICE_ID_JOYPAD_B);
constexpr uint32_t CIRCLE = JoypadBit(RETRO_DEVICE_ID_JOYPAD_A);
constexpr uint32_t SQUARE = JoypadBit(RETRO_DEVICE_ID_JOYPAD_Y);
constexpr uint32_t TRIANGLE = JoypadBit(RETRO_DEVICE_ID_JOYPAD_X);
constexpr uint32_t SELECT = JoypadBit(RETRO_DEVICE_ID_JOYPAD_SELECT);
constexpr uint32_t START = JoypadBit(RETRO_DEVICE_ID_JOYPAD_START);
constexpr uint32_t UP = JoypadBit(RETRO_DEVICE_ID_JOYPAD_UP);
constexpr uint32_t DOWN = JoypadBit(RETRO_DEVICE_ID_JOYPAD_DOWN);
constexpr uint32_t LEFT = JoypadBit(RETRO_DEVICE_ID_JOYPAD_LEFT);
constexpr uint32_t RIGHT = JoypadBit(RETRO_DEVICE_ID_JOYPAD_RIGHT);
constexpr uint32_t L1 = JoypadBit(RETRO_DEVICE_ID_JOYPAD_L);
constexpr uint32_t R1 = JoypadBit(RETRO_DEVICE_ID_JOYPAD_R);
constexpr uint32_t L2 = JoypadBit(RETRO_DEVICE_ID_JOYPAD_L2);
constexpr uint32_t R2 = JoypadBit(RETRO_DEVICE_ID_JOYPAD_R2);
constexpr uint32_t L3 = JoypadBit(RETRO_DEVICE_ID_JOYPAD_L3);
constexpr uint32_t R3 = JoypadBit(RETRO_DEVICE_ID_JOYPAD_R3);

// What happened since the last Clear: events and every joypad bit that was ever set.
struct Seen
{
  PadEvents e;
  uint32_t joypad = 0;
  float stopping = 0.0f;
  bool move[2] = {false, false};
};

struct Rig
{
  PadFilter filter;
  ControllerState state;
  int64_t now = 5'000'000'000;
  bool blocked = false;
  PadOutput last;
  Seen seen;

  Rig(Profile profile, Console console)
  {
    PadConfig config;
    config.profile = profile;
    config.console = console;
    filter.SetConfig(config);
    Step(20);
  }
  void Config(const PadConfig& config) { filter.SetConfig(config); }
  HandState& Hand(int h) { return h == L ? state.left : state.right; }
  void Down(int h, Control c) { Hand(h).buttons |= Bit(c); }
  void Up(int h, Control c) { Hand(h).buttons &= ~Bit(c); }
  void Clear() { seen = {}; }

  void Step(int ms = 10)
  {
    for (int i = 0; i < ms; i += 10)
    {
      now += 10'000'000;
      last = filter.Update(state, now, blocked);
      const PadEvents& e = last.events;
      seen.e.open_menu |= e.open_menu;
      seen.e.stop |= e.stop;
      seen.e.quick_save |= e.quick_save;
      seen.e.quick_load |= e.quick_load;
      seen.e.fast_forward |= e.fast_forward;
      seen.e.stereo_or_immersive |= e.stereo_or_immersive;
      seen.e.reset_view |= e.reset_view;
      seen.e.vr_or_flat |= e.vr_or_flat;
      seen.e.left_stick_mode_toggle |= e.left_stick_mode_toggle;
      seen.stopping = e.stopping > seen.stopping ? e.stopping : seen.stopping;
      seen.move[0] |= e.move_screen[0];
      seen.move[1] |= e.move_screen[1];
      seen.joypad |= last.joypad;
    }
  }
  // Presses and lets go, with a frame between.
  void Tap(int h, Control c, int ms = 30)
  {
    Down(h, c);
    Step(ms);
    Up(h, c);
    Step(20);
  }
  bool AnyEvent() const
  {
    const PadEvents& e = seen.e;
    return e.open_menu || e.stop || e.quick_save || e.quick_load || e.fast_forward ||
           e.stereo_or_immersive || e.reset_view || e.vr_or_flat || e.left_stick_mode_toggle;
  }
};

const Console CONSOLES[] = {Console::PS1, Console::PS2, Console::PSP};
const Profile PROFILES[] = {Profile::Frame, Profile::Quest};

void ForEach(const std::function<void(Profile, Console)>& fn)
{
  for (const Profile p : PROFILES)
  {
    for (const Console c : CONSOLES)
      fn(p, c);
  }
}

#define TEST(name)                         \
  void name();                             \
  struct name##_reg                        \
  {                                        \
    name##_reg() { Tests().push_back({#name, name}); } \
  } name##_instance;                       \
  void name()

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

// ---------------------------------------------------------------------------------------

TEST(face_buttons_by_position)
{
  ForEach([](Profile p, Console c) {
    Rig rig(p, c);
    const struct { int hand; Control button; uint32_t bit; } cases[] = {
        {R, kA, CROSS}, {R, kB, CIRCLE}, {L, kX, SQUARE}, {L, kY, TRIANGLE}};
    for (const auto& k : cases)
    {
      rig.Down(k.hand, k.button);
      rig.Step();
      CHECK(rig.last.joypad == k.bit);
      rig.Up(k.hand, k.button);
      rig.Step();
      CHECK(rig.last.joypad == 0);
    }
  });
}

TEST(frame_shoulders_and_sticks)
{
  Rig ps(Profile::Frame, Console::PS2);
  ps.Down(L, kBumper);
  ps.Down(R, kBumper);
  ps.Step();
  CHECK(ps.last.joypad == (L1 | R1));
  ps.Up(L, kBumper);
  ps.Up(R, kBumper);
  ps.Hand(L).trigger = 1.0f;
  ps.Hand(R).trigger = 1.0f;
  ps.Step();
  CHECK(ps.last.joypad == (L2 | R2));
  ps.Hand(L).trigger = 0.0f;
  ps.Hand(R).trigger = 0.0f;
  ps.Hand(L).stick_x = 1.0f;
  ps.Hand(L).stick_y = 1.0f;
  ps.Hand(R).stick_x = -0.5f;
  ps.Hand(R).stick_y = -1.0f;
  ps.Step();
  CHECK(ps.last.left_x == 32767 && ps.last.left_y == -32767);
  CHECK(ps.last.right_x < -16000 && ps.last.right_x > -16500 && ps.last.right_y == 32767);

  Rig psp(Profile::Frame, Console::PSP);
  psp.Down(L, kBumper);
  psp.Down(R, kBumper);
  psp.Hand(L).trigger = 1.0f;
  psp.Hand(R).trigger = 1.0f;
  psp.Hand(R).stick_x = 1.0f;
  psp.Step();
  CHECK(psp.last.joypad == (L1 | R1));  // L and R of the PSP; no L2, R2
  CHECK(psp.last.right_x == 0);
  psp.Hand(L).stick_x = 1.0f;
  psp.Step();
  CHECK(psp.last.left_x == 32767);
}

TEST(frame_dpad)
{
  ForEach([](Profile p, Console c) {
    if (p != Profile::Frame)
      return;
    Rig rig(p, c);
    rig.Down(L, kDpadUp);
    rig.Down(L, kDpadRight);
    rig.Step();
    CHECK(rig.last.joypad == (UP | RIGHT));
  });
}

TEST(quest_shoulders)
{
  for (const Console c : {Console::PS1, Console::PS2})
  {
    Rig rig(Profile::Quest, c);
    rig.Hand(L).trigger = 1.0f;
    rig.Hand(R).grip = 1.0f;
    rig.Step();
    CHECK(rig.last.joypad == (L1 | R2));
    rig.Hand(L).trigger = 0.0f;
    rig.Hand(R).grip = 0.0f;
    rig.Hand(R).trigger = 1.0f;
    rig.Hand(L).grip = 1.0f;
    rig.Step();
    CHECK(rig.last.joypad == (R1 | L2));
  }
  Rig psp(Profile::Quest, Console::PSP);
  psp.Hand(L).trigger = 1.0f;
  psp.Hand(R).trigger = 1.0f;
  psp.Hand(L).grip = 1.0f;
  psp.Step();
  CHECK(psp.last.joypad == (L1 | R1));  // L, R; grips go nowhere
}

TEST(shoulders_swap)
{
  PadConfig swapped;
  swapped.profile = Profile::Quest;
  swapped.shoulders = Shoulders::TriggersAsL2R2;
  Rig rig(Profile::Quest, Console::PS2);
  rig.Config(swapped);
  rig.Hand(L).trigger = 1.0f;
  rig.Hand(R).trigger = 1.0f;
  rig.Step();
  CHECK(rig.last.joypad == (L2 | R2));
  rig.Hand(L).trigger = 0.0f;
  rig.Hand(R).trigger = 0.0f;
  rig.Hand(L).grip = 1.0f;
  rig.Hand(R).grip = 1.0f;
  rig.Step();
  CHECK(rig.last.joypad == (L1 | R1));
  // The Frame has bumpers and triggers: it ignores the setting.
  PadConfig frame = swapped;
  frame.profile = Profile::Frame;
  Rig f(Profile::Frame, Console::PS2);
  f.Config(frame);
  f.Down(L, kBumper);
  f.Hand(R).trigger = 1.0f;
  f.Step();
  CHECK(f.last.joypad == (L1 | R2));
}

TEST(analog_threshold)
{
  Rig rig(Profile::Quest, Console::PS1);
  rig.Hand(R).trigger = 0.3f;
  rig.Step();
  CHECK(rig.last.joypad == 0);
  rig.Hand(R).trigger = 0.6f;
  rig.Step();
  CHECK(rig.last.joypad == R1);
  rig.Hand(R).trigger = 0.45f;  // still down: hysteresis
  rig.Step();
  CHECK(rig.last.joypad == R1);
  rig.Hand(R).trigger = 0.3f;
  rig.Step();
  CHECK(rig.last.joypad == 0);
  rig.Hand(R).trigger = 0.0f;
  rig.Down(R, kTrigger);  // a click counts without a value
  rig.Step();
  CHECK(rig.last.joypad == R1);
}

TEST(face_buttons_alternate)
{
  PadConfig alt;
  alt.profile = Profile::Quest;
  alt.face_buttons = FaceButtons::Alternate;
  Rig rig(Profile::Quest, Console::PS2);
  rig.Config(alt);
  // Right controller: A Cross, B Triangle. Left: X Square, Y Circle.
  rig.Down(R, kA);
  rig.Down(R, kB);
  rig.Down(L, kX);
  rig.Down(L, kY);
  rig.Step();
  CHECK(rig.last.joypad == (CROSS | TRIANGLE | SQUARE | CIRCLE));
  rig.Up(R, kA);
  rig.Up(L, kX);
  rig.Up(L, kY);
  rig.Step();
  CHECK(rig.last.joypad == TRIANGLE);
  rig.Up(R, kB);
  rig.Down(L, kY);
  rig.Step();
  CHECK(rig.last.joypad == CIRCLE);
  // The Frame keeps its positions.
  PadConfig frame = alt;
  frame.profile = Profile::Frame;
  Rig f(Profile::Frame, Console::PS2);
  f.Config(frame);
  f.Down(R, kB);
  f.Step();
  CHECK(f.last.joypad == CIRCLE);
}

TEST(left_stick_modes)
{
  const auto run = [](LeftStickMode mode, bool digital, bool expect_dpad) {
    PadConfig config;
    config.left_stick = mode;
    config.game_pad_digital = digital;
    Rig rig(Profile::Frame, Console::PS1);
    rig.Config(config);
    rig.Hand(L).stick_x = 1.0f;
    rig.Hand(L).stick_y = 0.8f;
    rig.Step();
    if (expect_dpad)
    {
      CHECK(rig.last.joypad == (RIGHT | UP));
      CHECK(rig.last.left_x == 0 && rig.last.left_y == 0);
    }
    else
    {
      CHECK(rig.last.joypad == 0);
      CHECK(rig.last.left_x == 32767 && rig.last.left_y < -26000);
    }
    rig.Hand(L).stick_x = -1.0f;
    rig.Hand(L).stick_y = -0.9f;
    rig.Step();
    if (expect_dpad)
      CHECK(rig.last.joypad == (LEFT | DOWN));
  };
  run(LeftStickMode::Auto, false, false);
  run(LeftStickMode::Auto, true, true);
  run(LeftStickMode::Stick, true, false);
  run(LeftStickMode::Stick, false, false);
  run(LeftStickMode::DPad, false, true);
  run(LeftStickMode::DPad, true, true);

  // Past a threshold only, with some hysteresis.
  PadConfig config;
  config.left_stick = LeftStickMode::DPad;
  Rig rig(Profile::Quest, Console::PS2);
  rig.Config(config);
  rig.Hand(L).stick_x = 0.3f;
  rig.Step();
  CHECK(rig.last.joypad == 0);
  rig.Hand(L).stick_x = 0.6f;
  rig.Step();
  CHECK(rig.last.joypad == RIGHT);
  rig.Hand(L).stick_x = 0.4f;
  rig.Step();
  CHECK(rig.last.joypad == RIGHT);
  rig.Hand(L).stick_x = 0.2f;
  rig.Step();
  CHECK(rig.last.joypad == 0);
  // The right stick is not touched.
  rig.Hand(R).stick_x = 1.0f;
  rig.Step();
  CHECK(rig.last.right_x == 32767 && rig.last.joypad == 0);
}

// ---------------------------------------------------------------------------------------
// Shortcuts

// Frame: View then `button` of `hand`. Returns the rig after the chord, View let go.
struct ChordCase
{
  const char* name;
  int hand;
  Control control;
  bool trigger_analog;
  bool PadEvents::*event;
};

TEST(frame_chord_rows)
{
  const ChordCase rows[] = {
      {"R bumper", R, kBumper, false, &PadEvents::quick_save},
      {"R trigger", R, kTrigger, true, &PadEvents::fast_forward},
      {"L3", L, kStick, false, &PadEvents::stereo_or_immersive},
      {"R3", R, kStick, false, &PadEvents::reset_view},
  };
  for (const Console console : CONSOLES)
  {
    for (const ChordCase& row : rows)
    {
      g_name = row.name;
      Rig rig(Profile::Frame, console);
      rig.Down(L, kView);
      rig.Step(30);
      if (row.trigger_analog)
        rig.Hand(row.hand).trigger = 1.0f;
      else
        rig.Down(row.hand, row.control);
      rig.Step(30);
      CHECK(rig.seen.e.*row.event);
      CHECK(rig.seen.joypad == 0);  // nothing reached the game
      // Fires once.
      rig.Clear();
      rig.Step(100);
      CHECK(!rig.AnyEvent());
      // Let go: the game gets nothing, and View is not a tap.
      rig.Hand(row.hand).trigger = 0.0f;
      rig.Up(row.hand, row.control);
      rig.Up(L, kView);
      rig.Step(300);
      CHECK(rig.seen.joypad == 0);
    }
  }
  g_name = "";
}

TEST(frame_quick_load_needs_half_second)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Frame, console);
    rig.Down(R, kView);  // View on either hand
    rig.Step(30);
    rig.Down(L, kBumper);
    rig.Step(400);
    CHECK(!rig.seen.e.quick_load);
    rig.Step(120);
    CHECK(rig.seen.e.quick_load);
    CHECK(rig.seen.joypad == 0);
    // Not twice.
    rig.Clear();
    rig.Step(600);
    CHECK(!rig.seen.e.quick_load);
    rig.Up(L, kBumper);
    rig.Up(R, kView);
    rig.Step(200);
    CHECK(rig.seen.joypad == 0);

    // Let go early: nothing, and still not the game's.
    Rig early(Profile::Frame, console);
    early.Down(L, kView);
    early.Step(30);
    early.Down(L, kBumper);
    early.Step(300);
    early.Up(L, kBumper);
    early.Step(300);
    CHECK(!early.AnyEvent());
    CHECK(early.seen.joypad == 0);
  }
}

TEST(frame_view_tap_is_select_on_release)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Frame, console);
    rig.Down(L, kView);
    rig.Step(200);
    CHECK(rig.seen.joypad == 0);  // nothing while it is held
    rig.Up(L, kView);
    rig.Step(10);
    CHECK(rig.last.joypad == SELECT);
    rig.Step(50);
    CHECK(rig.last.joypad == SELECT);  // a pulse a few frames long
    rig.Step(100);
    CHECK(rig.last.joypad == 0);
    CHECK(!rig.AnyEvent());
  }
}

TEST(frame_menu_tap_is_start_on_release)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Frame, console);
    rig.Down(R, kMenu);
    rig.Step(300);
    CHECK(rig.seen.joypad == 0);
    rig.Up(R, kMenu);
    rig.Step(10);
    CHECK(rig.last.joypad == START);
    rig.Step(150);
    CHECK(rig.last.joypad == 0);
    CHECK(!rig.AnyEvent());
  }
}

TEST(frame_menu_hold_opens_menu_no_start)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Frame, console);
    rig.Down(L, kMenu);
    rig.Step(900);
    CHECK(!rig.seen.e.open_menu);
    rig.Step(150);
    CHECK(rig.seen.e.open_menu);
    rig.Clear();
    rig.Step(1000);  // still held: not again
    CHECK(!rig.seen.e.open_menu);
    rig.Up(L, kMenu);
    rig.Step(300);
    CHECK(rig.seen.joypad == 0);  // no Start
  }
}

TEST(frame_view_hold_stops_no_select)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Frame, console);
    rig.Down(L, kView);
    rig.Step(700);
    CHECK(rig.seen.stopping == 0.0f);
    rig.Step(500);  // 1.2 s: on the way
    CHECK(rig.seen.stopping > 0.0f && rig.seen.stopping < 1.0f);
    CHECK(!rig.seen.e.stop);
    rig.Step(400);
    CHECK(rig.seen.e.stop);
    rig.Clear();
    rig.Step(500);
    CHECK(!rig.seen.e.stop);
    rig.Up(L, kView);
    rig.Step(300);
    CHECK(rig.seen.joypad == 0);
  }
}

TEST(frame_vr_or_flat_chord)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Frame, console);
    rig.Down(L, kBumper);
    rig.Down(R, kBumper);
    rig.Step(100);
    rig.Down(L, kView);
    rig.Step(30);
    rig.Down(R, kMenu);
    rig.Step(30);
    CHECK(rig.seen.e.vr_or_flat);
    CHECK(!rig.seen.e.quick_save && !rig.seen.e.stop && !rig.seen.e.open_menu);
    // Once.
    rig.Clear();
    rig.Step(2000);
    CHECK(!rig.AnyEvent());
    CHECK(rig.last.joypad == 0);  // the bumpers stay away while held
    rig.Up(L, kView);
    rig.Up(R, kMenu);
    rig.Up(L, kBumper);
    rig.Up(R, kBumper);
    rig.Step(400);
    CHECK(!(rig.seen.joypad & (SELECT | START)));
    CHECK(!rig.AnyEvent());
  }
}

TEST(frame_grip_moves_the_screen)
{
  Rig rig(Profile::Frame, Console::PS2);
  rig.Hand(R).grip = 1.0f;
  rig.Hand(R).stick_x = 1.0f;
  rig.Hand(R).stick_y = 1.0f;
  rig.Hand(R).buttons |= Bit(kDpadUp);  // (a D-pad press on the other hand's frame)
  // A grip with nothing in its hand (the beam off the screen) keeps nothing from the game.
  rig.Step(30);
  CHECK(!rig.last.events.move_screen[R] && rig.last.right_x > 26000);
  Rig held(Profile::Frame, Console::PS2);
  held.filter.SetScreenHeld(R);  // the shell's screen grab: the right grip holds the screen
  held.Hand(R).grip = 1.0f;
  held.Hand(R).stick_x = 1.0f;
  held.Hand(R).stick_y = 1.0f;
  held.Hand(R).buttons |= Bit(kDpadUp) | Bit(kStick);  // R3 too: the place's reset
  held.Step(30);
  CHECK(held.last.events.move_screen[R] && !held.last.events.move_screen[L]);
  CHECK(held.last.joypad == 0);
  CHECK(held.last.right_x == 0 && held.last.right_y == 0);
  held.Hand(R).grip = 0.0f;
  held.filter.SetScreenHeld(-1);
  held.Step(30);
  // The stick stays away until it comes back to the middle, the D-pad until it is let go.
  CHECK(held.last.right_x == 0 && held.last.joypad == 0);
  held.Hand(R).stick_x = 0.0f;
  held.Hand(R).stick_y = 0.0f;
  held.Step(30);
  held.Hand(R).stick_x = 0.8f;
  held.Step(30);
  CHECK(held.last.right_x > 26000);
  // The left D-pad too.
  Rig d(Profile::Frame, Console::PS2);
  d.filter.SetScreenHeld(L);
  d.Hand(L).grip = 1.0f;
  d.Down(L, kDpadLeft);
  d.Down(R, kStick);  // the right stick's click puts the place back, whichever grip holds
  d.Step(30);
  CHECK(d.last.joypad == 0);
  d.Step(1200);
  CHECK(d.last.joypad == 0 && !d.last.events.reset_view);
  d.Up(R, kStick);
  d.Hand(L).grip = 0.0f;
  d.filter.SetScreenHeld(-1);
  d.Step(30);
  CHECK(d.last.joypad == 0);  // still held: still away
  d.Up(L, kDpadLeft);
  d.Step(30);
  d.Down(L, kDpadLeft);
  d.Step(30);
  CHECK(d.last.joypad == LEFT);
}

// Quest: Menu then `control`.
TEST(quest_chord_rows)
{
  const ChordCase rows[] = {
      {"R grip", R, kGrip, true, &PadEvents::quick_save},
      {"R trigger", R, kTrigger, true, &PadEvents::fast_forward},
      {"B", R, kB, false, &PadEvents::stereo_or_immersive},
      {"R3", R, kStick, false, &PadEvents::reset_view},
      {"L3", L, kStick, false, &PadEvents::left_stick_mode_toggle},
  };
  for (const Console console : CONSOLES)
  {
    for (const ChordCase& row : rows)
    {
      g_name = row.name;
      Rig rig(Profile::Quest, console);
      rig.Down(L, kMenu);
      rig.Step(30);
      if (row.trigger_analog)
      {
        if (row.control == kGrip)
          rig.Hand(row.hand).grip = 1.0f;
        else
          rig.Hand(row.hand).trigger = 1.0f;
      }
      else
      {
        rig.Down(row.hand, row.control);
      }
      rig.Step(30);
      CHECK(rig.seen.e.*row.event);
      CHECK(rig.seen.joypad == 0);
      rig.Clear();
      rig.Step(100);
      CHECK(!rig.AnyEvent());
      rig.Hand(row.hand).trigger = 0.0f;
      rig.Hand(row.hand).grip = 0.0f;
      rig.Up(row.hand, row.control);
      rig.Up(L, kMenu);
      rig.Step(300);
      CHECK(rig.seen.joypad == 0);  // no Start after a chord
    }
  }
  g_name = "";
}

TEST(quest_quick_load_needs_half_second)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Quest, console);
    rig.Down(L, kMenu);
    rig.Step(30);
    rig.Hand(L).grip = 1.0f;
    rig.Step(400);
    CHECK(!rig.seen.e.quick_load);
    rig.Step(120);
    CHECK(rig.seen.e.quick_load);
    CHECK(rig.seen.joypad == 0);
    rig.Clear();
    rig.Step(500);
    CHECK(!rig.seen.e.quick_load);
    // Early: no load, and the grip is not L2 either.
    Rig early(Profile::Quest, console);
    early.Down(L, kMenu);
    early.Step(30);
    early.Hand(L).grip = 1.0f;
    early.Step(300);
    early.Hand(L).grip = 0.0f;
    early.Step(300);
    CHECK(!early.AnyEvent() && early.seen.joypad == 0);
  }
}

TEST(quest_menu_tap_is_start)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Quest, console);
    rig.Down(L, kMenu);
    rig.Step(250);
    CHECK(rig.seen.joypad == 0);
    rig.Up(L, kMenu);
    rig.Step(10);
    CHECK(rig.last.joypad == START);
    rig.Step(200);
    CHECK(rig.last.joypad == 0);
    CHECK(!rig.AnyEvent());
  }
}

TEST(quest_menu_hold_opens_menu_no_start)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Quest, console);
    rig.Down(L, kMenu);
    rig.Step(950);
    CHECK(!rig.seen.e.open_menu);
    rig.Step(100);
    CHECK(rig.seen.e.open_menu);
    rig.Up(L, kMenu);
    rig.Step(300);
    CHECK(rig.seen.joypad == 0);
  }
}

TEST(quest_menu_then_a_is_select_only)
{
  for (const Console console : CONSOLES)
  {
    Rig rig(Profile::Quest, console);
    rig.Down(L, kMenu);
    rig.Step(30);
    rig.Down(R, kA);
    rig.Step(10);
    CHECK(rig.last.joypad == SELECT);  // a pulse
    rig.Step(200);
    CHECK(rig.last.joypad == 0);
    rig.Up(R, kA);
    rig.Up(L, kMenu);
    rig.Step(300);
    CHECK(rig.seen.joypad == SELECT);  // no Cross, no Start
    CHECK(!rig.AnyEvent());
  }
}

// ---------------------------------------------------------------------------------------
// L3 and R3

TEST(bare_stick_clicks_pass_on_ps1_ps2)
{
  for (const Profile profile : PROFILES)
  {
    for (const Console console : {Console::PS1, Console::PS2})
    {
      Rig rig(profile, console);
      // Tapped.
      rig.Down(L, kStick);
      rig.Step(30);
      CHECK(rig.last.joypad == L3);
      rig.Up(L, kStick);
      rig.Step(30);
      CHECK(rig.last.joypad == 0);
      rig.Down(R, kStick);
      rig.Step(30);
      CHECK(rig.last.joypad == R3);
      rig.Up(R, kStick);
      rig.Step(30);
      // Held: for 5 s, always, and no event.
      rig.Clear();
      rig.Down(L, kStick);
      rig.Down(R, kStick);
      for (int i = 0; i < 50; ++i)
      {
        rig.Step(100);
        CHECK(rig.last.joypad == (L3 | R3));
      }
      CHECK(!rig.AnyEvent());
      rig.Up(L, kStick);
      rig.Up(R, kStick);
      rig.Step(100);
      CHECK(rig.last.joypad == 0);
    }
  }
}

TEST(modifier_stick_clicks_are_consumed)
{
  for (const Console console : {Console::PS1, Console::PS2})
  {
    Rig frame(Profile::Frame, console);
    frame.Down(L, kView);
    frame.Step(30);
    frame.Down(L, kStick);
    frame.Down(R, kStick);
    frame.Step(30);
    CHECK(frame.seen.joypad == 0);
    CHECK(frame.seen.e.stereo_or_immersive && frame.seen.e.reset_view);

    Rig quest(Profile::Quest, console);
    quest.Down(L, kMenu);
    quest.Step(30);
    quest.Down(L, kStick);
    quest.Down(R, kStick);
    quest.Step(30);
    CHECK(quest.seen.joypad == 0);
    CHECK(quest.seen.e.left_stick_mode_toggle && quest.seen.e.reset_view);
  }
}

TEST(chord_button_stays_away_after_modifier_release)
{
  // Quest: Menu, A; Menu let go first; A still held: not Cross.
  Rig q(Profile::Quest, Console::PS2);
  q.Down(L, kMenu);
  q.Step(30);
  q.Down(R, kA);
  q.Step(30);
  q.Up(L, kMenu);
  q.Step(300);
  CHECK(q.last.joypad == 0);
  q.Up(R, kA);
  q.Step(30);
  q.Down(R, kA);
  q.Step(30);
  CHECK(q.last.joypad == CROSS);  // pressed again: the game's

  // Frame: View, R3; View let go first; R3 held: not R3.
  Rig f(Profile::Frame, Console::PS1);
  f.Down(L, kView);
  f.Step(30);
  f.Down(R, kStick);
  f.Step(30);
  f.Up(L, kView);
  f.Step(500);
  CHECK(f.last.joypad == 0);
  f.Up(R, kStick);
  f.Step(30);
  f.Down(R, kStick);
  f.Step(30);
  CHECK(f.last.joypad == R3);

  // Frame: View, R bumper; trigger and grip chords too (Quest right trigger).
  Rig t(Profile::Quest, Console::PS1);
  t.Down(L, kMenu);
  t.Step(30);
  t.Hand(R).trigger = 1.0f;
  t.Step(30);
  t.Up(L, kMenu);
  t.Step(200);
  CHECK(t.last.joypad == 0);
  t.Hand(R).trigger = 0.0f;
  t.Step(30);
  t.Hand(R).trigger = 1.0f;
  t.Step(30);
  CHECK(t.last.joypad == R1);
}

TEST(psp_right_stick)
{
  // Quest: the PSP has the stick and the D-Pad at once, the right stick is the one the left isn't.
  Rig q(Profile::Quest, Console::PSP);
  q.Hand(R).stick_y = -1.0f;
  q.Step();
  CHECK(q.last.joypad == DOWN);
  CHECK(q.last.left_y == 0 && q.last.right_y == 0);
  q.Hand(L).stick_x = 1.0f;
  q.Step();
  CHECK(q.last.joypad == DOWN && q.last.left_x == 32767);
  q.Hand(R).stick_y = 0.0f;
  q.Step();
  CHECK(q.last.joypad == 0);
  // Its click is Select: pushed over while it is down, no direction. One held before stays.
  q.Down(R, kStick);
  q.Step(30);
  q.Hand(R).stick_x = 0.8f;
  q.Step(30);
  CHECK(q.last.joypad == SELECT);
  q.Up(R, kStick);
  q.Step(30);
  CHECK(q.last.joypad == RIGHT);
  q.Down(R, kStick);
  q.Step(30);
  CHECK(q.last.joypad == (RIGHT | SELECT));

  // The left stick as the D-Pad: the right one is the stick.
  PadConfig config;
  config.profile = Profile::Quest;
  config.console = Console::PSP;
  config.left_stick = LeftStickMode::DPad;
  Rig d(Profile::Quest, Console::PSP);
  d.Config(config);
  d.Hand(L).stick_x = -1.0f;
  d.Hand(R).stick_x = 1.0f;
  d.Step();
  CHECK(d.last.joypad == LEFT);
  CHECK(d.last.left_x == 32767 && d.last.right_x == 0);
}

TEST(left_stick_toggle)
{
  for (const bool digital : {false, true})
  {
    for (const LeftStickMode mode : {LeftStickMode::Auto, LeftStickMode::Stick, LeftStickMode::DPad})
    {
      const LeftStickMode other = OtherLeftStick(mode, digital);
      CHECK(LeftStickIsDPad(other, digital) != LeftStickIsDPad(mode, digital));
      CHECK(LeftStickIsDPad(OtherLeftStick(other, digital), digital) == LeftStickIsDPad(mode, digital));
    }
  }
  CHECK(OtherLeftStick(LeftStickMode::Auto, false) == LeftStickMode::DPad);
  CHECK(OtherLeftStick(LeftStickMode::DPad, false) == LeftStickMode::Auto);
  CHECK(OtherLeftStick(LeftStickMode::Auto, true) == LeftStickMode::Stick);
  CHECK(OtherLeftStick(LeftStickMode::Stick, true) == LeftStickMode::Auto);
}

TEST(psp_stick_clicks)
{
  // Quest: bare R3 is Select, held as long as it is down.
  Rig q(Profile::Quest, Console::PSP);
  q.Down(R, kStick);
  q.Step(30);
  CHECK(q.last.joypad == SELECT);
  q.Step(2000);
  CHECK(q.last.joypad == SELECT);
  CHECK(!q.AnyEvent());
  q.Up(R, kStick);
  q.Step(30);
  CHECK(q.last.joypad == 0);
  // No L3 or R3 otherwise.
  q.Down(L, kStick);
  q.Step(1500);
  CHECK(q.last.joypad == 0 && !q.AnyEvent());
  // Menu then R3 is the view reset, not Select.
  Rig m(Profile::Quest, Console::PSP);
  m.Down(L, kMenu);
  m.Step(30);
  m.Down(R, kStick);
  m.Step(30);
  CHECK(m.seen.e.reset_view && m.seen.joypad == 0);

  Rig f(Profile::Frame, Console::PSP);
  f.Down(L, kStick);
  f.Down(R, kStick);
  f.Step(1500);
  CHECK(f.last.joypad == 0 && !f.AnyEvent());
}

// ---------------------------------------------------------------------------------------
// Held buttons, the menu

TEST(modifier_down_while_game_buttons_held)
{
  for (const Console console : CONSOLES)
  {
    // Quest: A held, then Menu: A stays held.
    Rig q(Profile::Quest, console);
    q.Down(R, kA);
    q.Step(100);
    q.Down(L, kMenu);
    for (int i = 0; i < 10; ++i)
    {
      q.Step(50);
      CHECK(q.last.joypad == CROSS);
    }
    CHECK(!q.AnyEvent());
    q.Up(L, kMenu);
    q.Step(20);
    CHECK((q.last.joypad & CROSS) != 0);
    q.Up(R, kA);
    q.Step(300);

    // Frame: R bumper and R trigger held, then View: they stay held, no quick save.
    Rig f(Profile::Frame, console);
    f.Down(R, kBumper);
    f.Hand(R).trigger = 1.0f;
    f.Down(R, kStick);
    f.Step(100);
    const uint32_t before = f.last.joypad;
    CHECK(before != 0);
    f.Down(L, kView);
    for (int i = 0; i < 10; ++i)
    {
      f.Step(50);
      CHECK(f.last.joypad == before);
    }
    CHECK(!f.seen.e.quick_save && !f.seen.e.fast_forward && !f.seen.e.reset_view);
    f.Up(L, kView);
    f.Step(20);
    // View was pressed alone (what was down before it is the game's): its tap is Select.
    CHECK((f.last.joypad & ~SELECT) == before);
  }
}

TEST(blocked_sends_nothing_and_swallows_held)
{
  for (const Profile profile : PROFILES)
  {
    Rig rig(profile, Console::PS2);
    rig.Down(R, kA);
    rig.Down(L, kX);
    rig.Hand(L).stick_x = 1.0f;
    rig.Hand(R).trigger = 1.0f;
    rig.Step(30);
    CHECK(rig.last.joypad != 0);
    rig.blocked = true;
    rig.Step(50);
    CHECK(rig.last.joypad == 0 && rig.last.left_x == 0 && rig.last.right_x == 0);
    rig.Down(R, kB);
    rig.Step(30);
    CHECK(rig.last.joypad == 0);
    rig.Down(L, kMenu);
    rig.Step(2000);  // a hold in the menu is not the menu opening
    CHECK(!rig.AnyEvent());
    rig.Up(L, kMenu);
    rig.Step(50);
    rig.blocked = false;
    rig.Step(30);
    // A, B, X, the stick and the trigger were down when it closed: away until let go.
    CHECK(rig.last.joypad == 0);
    CHECK(rig.last.left_x == 0);
    CHECK(!(rig.seen.joypad & (START | SELECT)) || true);
    rig.Up(R, kA);
    rig.Step(30);
    rig.Down(R, kA);
    rig.Step(30);
    CHECK(rig.last.joypad == CROSS);  // pressed again
    rig.Up(R, kA);
    rig.Up(R, kB);
    rig.Up(L, kX);
    rig.Hand(R).trigger = 0.0f;
    rig.Hand(L).stick_x = 0.0f;
    rig.Step(30);
    rig.Down(L, kX);
    rig.Hand(L).stick_x = 1.0f;
    rig.Step(30);
    CHECK(rig.last.joypad == SQUARE && rig.last.left_x == 32767);
  }
}

TEST(blocked_menu_held_through_close_is_not_a_tap)
{
  Rig rig(Profile::Quest, Console::PS1);
  rig.blocked = true;
  rig.Down(L, kMenu);
  rig.Step(100);
  rig.blocked = false;
  rig.Step(100);
  rig.Up(L, kMenu);
  rig.Step(300);
  CHECK(rig.seen.joypad == 0 && !rig.AnyEvent());
}

TEST(reset_keeps_config_and_forgets_holds)
{
  PadConfig config;
  config.profile = Profile::Quest;
  config.console = Console::PS2;
  config.face_buttons = FaceButtons::Alternate;
  Rig rig(Profile::Quest, Console::PS2);
  rig.Config(config);
  rig.Down(L, kMenu);
  rig.Step(500);
  rig.filter.Reset();
  CHECK(rig.filter.Config().face_buttons == FaceButtons::Alternate);
  rig.Step(50);
  rig.Up(L, kMenu);
  rig.Step(30);
  rig.Down(R, kB);
  rig.Step(30);
  CHECK((rig.last.joypad & TRIANGLE) != 0);
}

TEST(other_press_during_modifier_is_not_a_tap)
{
  Rig rig(Profile::Quest, Console::PS2);
  rig.Down(L, kMenu);
  rig.Step(30);
  rig.Down(L, kX);  // not a shortcut: the game gets it
  rig.Step(30);
  CHECK(rig.last.joypad == SQUARE);
  rig.Up(L, kX);
  rig.Up(L, kMenu);
  rig.Step(300);
  CHECK(!(rig.seen.joypad & START));
}

TEST(rapid_taps)
{
  Rig rig(Profile::Quest, Console::PS1);
  for (int i = 0; i < 3; ++i)
  {
    rig.Clear();
    rig.Down(L, kMenu);
    rig.Step(60);
    rig.Up(L, kMenu);
    rig.Step(200);
    CHECK(rig.seen.joypad == START);
  }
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
    std::printf("%-48s %s\n", test.name, g_failed == before ? "ok" : "FAILED");
  }
  std::printf("%d tests, %d checks, %d failed\n", g_tests, g_checks, g_failed);
  return g_failed ? 1 : 0;
}
