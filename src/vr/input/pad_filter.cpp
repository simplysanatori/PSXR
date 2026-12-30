// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// PSXR: structure from Boto VR Source/Common/VR/PadFilter.* (51cf92b46c), rewritten for PSXR's
// rules (docs/CONTROLS.md); ChordLatch is copied.

#include "vr/input/pad_filter.h"

#include "vr/input/bindings.h"

#include <algorithm>
#include <cmath>

namespace PSXR::VR::Input
{
namespace
{
constexpr int LEFT = 0;
constexpr int RIGHT = 1;

float Deflection(const HandState& hand)
{
  return std::max(std::abs(hand.stick_x), std::abs(hand.stick_y));
}

int16_t Axis(float value)
{
  return static_cast<int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
}
}  // namespace

PadFilter::PadFilter()
{
  m_chord.Disarm();
  m_bindings = DefaultBindings(m_config.profile, FamilyOf(m_config.console));
}

void PadFilter::SetConfig(const PadConfig& config)
{
  if (config.profile != m_config.profile)
    Reset();
  m_config = config;
  m_bindings = config.bindings ? *config.bindings :
                                 DefaultBindings(config.profile, FamilyOf(config.console));
}

void PadFilter::Reset()
{
  const PadConfig config = m_config;
  const Bindings bindings = m_bindings;
  *this = PadFilter{};
  m_config = config;
  m_bindings = bindings;
}

PadOutput PadFilter::Update(const ControllerState& in, int64_t now_ns, bool blocked)
{
  PadOutput out;
  PadEvents& events = out.events;
  const std::array<const HandState*, 2> hands{&in.left, &in.right};
  const bool frame = m_config.profile == Profile::Frame;

  // What is down, the trigger and the grip by their value with a little hysteresis.
  Down down{};
  for (int h = 0; h < 2; ++h)
  {
    const HandState& hand = *hands[h];
    for (int c = 0; c < kNumControls; ++c)
      down[h][c] = (hand.buttons & Bit(static_cast<Control>(c))) != 0;
    m_trigger_on[h] = (hand.buttons & Bit(kTrigger)) != 0 ||
                      hand.trigger > (m_trigger_on[h] ? PRESS_OFF : PRESS_ON);
    m_grip_on[h] =
        (hand.buttons & Bit(kGrip)) != 0 || hand.grip > (m_grip_on[h] ? PRESS_OFF : PRESS_ON);
    down[h][kTrigger] = m_trigger_on[h];
    down[h][kGrip] = m_grip_on[h];
  }
  if (!frame)
  {
    // Quest and XR Elite have no View.
    for (int h = 0; h < 2; ++h)
      down[h][kView] = false;
  }

  if (blocked)
  {
    // What is down when the menu lets go of the controllers was meant for the menu.
    for (int h = 0; h < 2; ++h)
    {
      for (int c = 0; c < kNumControls; ++c)
        m_swallowed[h][c] = m_swallowed[h][c] || down[h][c];
      m_stick_swallowed[h] = m_stick_swallowed[h] || Deflection(*hands[h]) > 0.3f;
    }
    // View and Menu held through it are a hold that is over.
    m_view = {down[LEFT][kView] || down[RIGHT][kView], true, false, now_ns};
    m_menu = {down[LEFT][kMenu] || down[RIGHT][kMenu], true, false, now_ns};
    m_modifier_was_down = false;
    m_ignored = {};
    m_claimed = {};
    m_stick_dir = {};
    m_view_until = 0;
    m_menu_until = 0;
    m_select_until = 0;
    m_load_done = false;
    m_prev = down;
    m_blocked = true;
    return out;
  }
  m_blocked = false;

  // Swallowed controls stay away until they are let go.
  for (int h = 0; h < 2; ++h)
  {
    for (int c = 0; c < kNumControls; ++c)
      m_swallowed[h][c] = m_swallowed[h][c] && down[h][c];
    m_stick_swallowed[h] = m_stick_swallowed[h] && Deflection(*hands[h]) > 0.3f;
  }

  bool view = down[LEFT][kView] || down[RIGHT][kView];
  bool menu = down[LEFT][kMenu] || down[RIGHT][kMenu];

  // ---- Both bumpers, then View and Menu: VR or Flat (Frame) ----
  if (frame)
  {
    const bool all = down[LEFT][kBumper] && down[RIGHT][kBumper] && view && menu;
    const bool any = down[LEFT][kBumper] || down[RIGHT][kBumper] || view || menu;
    if (m_chord.Update(all, any, now_ns))
    {
      events.vr_or_flat = true;
      m_view.used = true;
      m_menu.used = true;
    }
    // Latched: the four read as up until let go.
    if (m_chord.Latched(any, now_ns))
    {
      for (int h = 0; h < 2; ++h)
      {
        for (const Control c : {kBumper, kView, kMenu})
          down[h][c] = false;
      }
      view = false;
      menu = false;
      m_view.used = true;
      m_menu.used = true;
    }
  }

  // ---- View and Menu: a tap, a hold, or the modifier of a chord ----
  const auto rise = [&](Key* key, bool is_down) {
    if (is_down && !key->down)
    {
      key->since = now_ns;
      key->used = false;
      key->fired = false;
    }
  };
  rise(&m_view, view);
  rise(&m_menu, menu);
  // Both at once is not a tap or a hold of either.
  if (view && menu)
  {
    m_view.used = true;
    m_menu.used = true;
  }

  const bool modifier_down = frame ? view : menu;
  RunChords(down, now_ns, modifier_down, frame ? &m_view : &m_menu, &events);

  // Hold, and the tap when let go.
  const auto step = [&](Key* key, bool is_down, int64_t hold_ns, bool* hold_event,
                        float* progress, int64_t* pulse_until) {
    if (is_down)
    {
      if (!key->used && !key->fired)
      {
        const int64_t held = now_ns - key->since;
        if (progress != nullptr && held >= hold_ns / 2)
        {
          *progress = std::min(1.0f, static_cast<float>(held - hold_ns / 2) /
                                         static_cast<float>(hold_ns / 2));
        }
        if (held >= hold_ns)
        {
          key->fired = true;
          *hold_event = true;
          if (progress != nullptr)
            *progress = 0.0f;
        }
      }
    }
    else if (key->down && !key->used && !key->fired)
    {
      *pulse_until = now_ns + PULSE_NS;
    }
    key->down = is_down;
  };
  if (frame)
  {
    step(&m_view, view, STOP_NS, &events.stop, &events.stopping, &m_view_until);
  }
  step(&m_menu, menu, MENU_HOLD_NS, &events.open_menu, nullptr, &m_menu_until);

  // ---- Frame: a grip moves the screen ----
  if (frame)
  {
    for (int h = 0; h < 2; ++h)
    {
      if (!down[h][kGrip] || h != m_screen_held)
        continue;
      events.move_screen[h] = true;
      m_swallowed[h][kGrip] = true;
      m_stick_swallowed[h] = true;
      // Held a second it puts Immersive's window back (vr_shell.cpp ImmersivePad), not the game's R3.
      m_swallowed[RIGHT][kStick] = m_swallowed[RIGHT][kStick] || down[RIGHT][kStick];
      for (const Control c : {kDpadUp, kDpadDown, kDpadLeft, kDpadRight})
      {
        for (int other = 0; other < 2; ++other)
          m_swallowed[other][c] = m_swallowed[other][c] || down[other][c];
      }
    }
  }

  // ---- To the joypad ----
  std::array<std::array<bool, kNumControls>, 2> game{};
  for (int h = 0; h < 2; ++h)
  {
    for (int c = 0; c < kNumControls; ++c)
      game[h][c] = down[h][c] && !m_swallowed[h][c];
  }
  uint32_t joypad = 0;
  const auto set = [&](unsigned id, bool on) {
    if (on)
      joypad |= JoypadBit(id);
  };
  const bool psp = m_config.console == Console::PSP;
  const bool quest = !frame;

  // Face Buttons and Shoulders are the mapper's (Quest and XR Elite): the table stays the same.
  // Alternate: B and Y change places. L2 and R2: each hand's trigger and grip do (not the PSP's,
  // which has no L2 and R2).
  const bool alternate = quest && m_config.face_buttons == FaceButtons::Alternate;
  const bool swapped = quest && !psp && m_config.shoulders == Shoulders::TriggersAsL2R2;
  const auto pressed = [&](Source source) {
    if (alternate && (source.control == kB || source.control == kY))
      source.control = source.control == kB ? kY : kB;
    if (swapped && (source.control == kTrigger || source.control == kGrip))
      source.control = source.control == kTrigger ? kGrip : kTrigger;
    // View and Menu are taps: when let go with nothing else pressed.
    if (source.control == kView)
      return now_ns < m_view_until;
    if (source.control == kMenu)
      return now_ns < m_menu_until;
    // A button there is one of is that button on either hand.
    if (IsOneOf(source.control))
      return game[LEFT][source.control] || game[RIGHT][source.control];
    return source.hand >= 0 && source.hand < 2 && game[source.hand][source.control];
  };
  for (const PadTarget target : GetTargets(FamilyOf(m_config.console)))
  {
    bool on = false;
    for (const Source& source : m_bindings[target])
      on = on || pressed(source);
    // Quest: Menu then A.
    if (target == PadTarget::Select)
      on = on || now_ns < m_select_until;
    set(GetJoypadId(target), on);
  }

  // The sticks. The left one is the stick or the D-Pad. The PSP has one stick, so on Quest and XR
  // Elite, which have no D-Pad, the right one is whichever of the two the left one isn't (PPSSPP's
  // own VR build has both too).
  const auto stick_of = [&](int hand) {
    const HandState& state = *hands[hand];
    return m_stick_swallowed[hand] ? std::array<float, 2>{} :
                                     std::array<float, 2>{state.stick_x, state.stick_y};
  };
  const auto as_dpad = [&](int hand, const std::array<float, 2>& stick, bool may_press) {
    // up, down, left, right
    const float values[4] = {stick[1], -stick[1], -stick[0], stick[0]};
    const unsigned ids[4] = {RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
                             RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT};
    for (int i = 0; i < 4; ++i)
    {
      bool& on = m_stick_dir[hand][i];
      on = values[i] > (on ? STICK_AS_DPAD_OFF : STICK_AS_DPAD_ON) && (on || may_press);
      set(ids[i], on);
    }
  };
  const auto as_left_stick = [&](int hand, const std::array<float, 2>& stick) {
    m_stick_dir[hand] = {};
    out.left_x = Axis(stick[0]);
    out.left_y = Axis(-stick[1]);
  };
  const std::array<float, 2> left_stick = stick_of(LEFT);
  const std::array<float, 2> right_stick = stick_of(RIGHT);
  const bool left_is_dpad = LeftStickIsDPad(m_config.left_stick, m_config.game_pad_digital);
  if (left_is_dpad)
    as_dpad(LEFT, left_stick, true);
  else
    as_left_stick(LEFT, left_stick);
  if (!psp)
  {
    out.right_x = Axis(right_stick[0]);
    out.right_y = Axis(-right_stick[1]);
  }
  else if (quest)
  {
    // Its click is Select: a push that comes with it is no direction.
    if (left_is_dpad)
      as_left_stick(RIGHT, right_stick);
    else
      as_dpad(RIGHT, right_stick, !down[RIGHT][kStick]);
  }

  out.joypad = joypad;
  m_prev = down;
  return out;
}

void PadFilter::RunChords(const Down& down, int64_t now_ns, bool modifier_down, Key* modifier,
                          PadEvents* events)
{
  // What was down before the modifier is the game's, until it is let go.
  if (modifier_down && !m_modifier_was_down)
  {
    m_ignored = m_prev;
    m_claimed = {};
  }
  m_modifier_was_down = modifier_down;
  for (int h = 0; h < 2; ++h)
  {
    for (int c = 0; c < kNumControls; ++c)
      m_ignored[h][c] = modifier_down && m_ignored[h][c] && down[h][c];
  }

  static constexpr Chord frame_chords[] = {
      {RIGHT, kBumper, Action::QuickSave},  {LEFT, kBumper, Action::QuickLoad},
      {RIGHT, kTrigger, Action::FastForward}, {LEFT, kStick, Action::Stereo},
      {RIGHT, kStick, Action::ResetView},
  };
  static constexpr Chord quest_chords[] = {
      {RIGHT, kA, Action::Select},          {RIGHT, kGrip, Action::QuickSave},
      {LEFT, kGrip, Action::QuickLoad},     {RIGHT, kTrigger, Action::FastForward},
      {RIGHT, kB, Action::Stereo},          {RIGHT, kStick, Action::ResetView},
      {LEFT, kStick, Action::StickToggle},
  };
  const bool frame = m_config.profile == Profile::Frame;
  const Chord* table = frame ? frame_chords : quest_chords;
  const std::size_t count = frame ? std::size(frame_chords) : std::size(quest_chords);

  // Any other press while the modifier is down means it was not a tap (the game still gets it).
  if (modifier_down)
  {
    for (int h = 0; h < 2; ++h)
    {
      for (int c = 0; c < kNumControls; ++c)
      {
        if (c != kView && c != kMenu && down[h][c] && !m_ignored[h][c])
          modifier->used = true;
      }
    }
  }

  for (std::size_t i = 0; i < count; ++i)
  {
    const Chord& chord = table[i];
    const bool is_down = down[chord.hand][chord.control];
    bool& claimed = m_claimed[chord.hand][chord.control];
    if (!is_down)
    {
      claimed = false;
      continue;
    }
    if (modifier_down && !m_ignored[chord.hand][chord.control] && !claimed)
    {
      claimed = true;
      m_swallowed[chord.hand][chord.control] = true;
      modifier->used = true;
      switch (chord.action)
      {
      case Action::QuickSave:
        events->quick_save = true;
        break;
      case Action::QuickLoad:
        m_load_since = now_ns;
        m_load_done = false;
        break;
      case Action::FastForward:
        events->fast_forward = true;
        break;
      case Action::Stereo:
        events->stereo_or_immersive = true;
        break;
      case Action::ResetView:
        events->reset_view = true;
        break;
      case Action::StickToggle:
        events->left_stick_mode_toggle = true;
        break;
      case Action::Select:
        m_select_until = now_ns + PULSE_NS;
        break;
      }
    }
    if (chord.action == Action::QuickLoad && claimed && modifier_down && !m_load_done &&
        now_ns - m_load_since >= QUICK_LOAD_NS)
    {
      m_load_done = true;
      events->quick_load = true;
    }
  }
}
}  // namespace PSXR::VR::Input
