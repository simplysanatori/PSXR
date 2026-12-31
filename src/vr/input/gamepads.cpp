// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/input/gamepads.h"

#include <algorithm>
#include <bit>
#include <utility>

namespace PSXR::VR::Input
{
namespace
{
constexpr uint16_t VALVE = 0x28de;
constexpr uint16_t STEAM_PAD = 0x11ff;
constexpr float STICK_MOVED = 0.2f;

constexpr bool PadEvents::*EVENTS[] = {
    &PadEvents::open_menu,    &PadEvents::stop,
    &PadEvents::quick_save,   &PadEvents::quick_load,
    &PadEvents::fast_forward, &PadEvents::stereo_or_immersive,
    &PadEvents::reset_view,   &PadEvents::vr_or_flat,
    &PadEvents::left_stick_mode_toggle};

HandState& Hand(ControllerState& state, int hand)
{
  return hand == 0 ? state.left : state.right;
}

const HandState& Hand(const ControllerState& state, int hand)
{
  return hand == 0 ? state.left : state.right;
}

constexpr ButtonMask MaskBit(int hand, Control control)
{
  return ButtonMask{Bit(control)} << (hand * 32);
}

bool StickMoved(const HandState& hand)
{
  return hand.stick_x * hand.stick_x + hand.stick_y * hand.stick_y > STICK_MOVED * STICK_MOVED;
}

// A and B, X and Y change places: a Nintendo gamepad's buttons by their labels.
ButtonMask ByLabel(ButtonMask mask)
{
  constexpr ButtonMask A = MaskBit(1, kA), B = MaskBit(1, kB), X = MaskBit(1, kX), Y = MaskBit(1, kY);
  return (mask & ~(A | B | X | Y)) | (mask & A ? B : 0) | (mask & B ? A : 0) | (mask & X ? Y : 0) |
         (mask & Y ? X : 0);
}

// Only the buttons in `allowed`.
void Keep(ButtonMask allowed, ControllerState* state)
{
  for (int h = 0; h < 2; ++h)
  {
    HandState& hand = Hand(*state, h);
    hand.buttons &= static_cast<uint32_t>(allowed >> (h * 32));
    if ((allowed & MaskBit(h, kTrigger)) == 0)
      hand.trigger = 0.0f;
  }
}

// The VR menu has a job for it, so Open Menu on it does not shut the menu.
constexpr ButtonMask MENU_JOBS =
    MaskBit(1, kA) | MaskBit(1, kB) | MaskBit(1, kX) | MaskBit(1, kMenu) | MaskBit(0, kView) |
    MaskBit(0, kDpadUp) | MaskBit(0, kDpadDown) | MaskBit(0, kDpadLeft) | MaskBit(0, kDpadRight) |
    MaskBit(0, kBumper) | MaskBit(1, kBumper);

void AddToMenu(const ControllerState& state, bool nintendo, MenuPad* menu)
{
  const ButtonMask mask = nintendo ? ByLabel(MaskOf(state)) : MaskOf(state);
  const auto down = [mask](int hand, Control control) { return (mask & MaskBit(hand, control)) != 0; };
  menu->accept |= down(1, kA);
  menu->back |= down(1, kB);
  menu->options |= down(1, kX);
  menu->up |= down(0, kDpadUp);
  menu->down |= down(0, kDpadDown);
  menu->left |= down(0, kDpadLeft);
  menu->right |= down(0, kDpadRight);
  menu->prev_tab |= down(0, kBumper);
  menu->next_tab |= down(1, kBumper);
  menu->menu |= down(1, kMenu);
  menu->view |= down(0, kView);
  for (int h = 0; h < 2; ++h)
  {
    const HandState& hand = Hand(state, h);
    float(&stick)[2] = menu->stick[h];
    if (hand.stick_x * hand.stick_x + hand.stick_y * hand.stick_y >
        stick[0] * stick[0] + stick[1] * stick[1])
    {
      stick[0] = hand.stick_x;
      stick[1] = hand.stick_y;
    }
  }
}
}  // namespace

// ---- GamepadBox ----

void GamepadBox::Post(std::vector<GamepadState> pads)
{
  std::lock_guard lock(m_mutex);
  for (GamepadState& pad : pads)
  {
    const auto was = std::ranges::find(m_pads, pad.instance, &GamepadState::instance);
    if (was == m_pads.end())
      continue;
    for (int h = 0; h < 2; ++h)
      pad.pressed[h] |= was->pressed[h];
  }
  m_pads = std::move(pads);
}

void GamepadBox::Take(std::vector<GamepadState>* out)
{
  std::lock_guard lock(m_mutex);
  *out = m_pads;
  for (GamepadState& pad : m_pads)
    pad.pressed[0] = pad.pressed[1] = 0;
}

void GamepadBox::SetInUse(const std::string& device)
{
  std::scoped_lock lock{m_mutex};
  m_in_use = device;
}

bool GamepadBox::IsInUse(const std::string& device)
{
  std::scoped_lock lock{m_mutex};
  return m_in_use == device;
}

GamepadBox& TheGamepads()
{
  static GamepadBox box;
  return box;
}

// ---- EchoGuard ----

ButtonMask MaskOf(const ControllerState& controllers)
{
  ButtonMask mask = 0;
  for (int h = 0; h < 2; ++h)
  {
    const HandState& hand = Hand(controllers, h);
    mask |= ButtonMask{hand.buttons} << (h * 32);
    if (hand.trigger > PadFilter::PRESS_OFF)
      mask |= MaskBit(h, kTrigger);
  }
  return mask;
}

ButtonMask EchoGuard::Filter(ButtonMask others, ButtonMask pad, int64_t now_ns)
{
  const int64_t stamp = now_ns != 0 ? now_ns : 1;
  const ButtonMask pressed = pad & ~m_pad_prev;
  m_passing &= pad;
  for (ButtonMask left = (others & ~m_others_prev); left != 0; left &= left - 1)
    m_others_ns[std::countr_zero(left)] = stamp;
  if (m_verdict == Verdict::Unknown)
  {
    for (int i = 0; i < 64; ++i)
    {
      const ButtonMask bit = ButtonMask{1} << i;
      int64_t& pending = m_pending_ns[i];
      if (!(pad & bit))
        pending = 0;
      if (pressed & bit)
      {
        // The others pressed it a moment ago: the same press.
        if (m_others_ns[i] != 0 && now_ns - m_others_ns[i] <= WINDOW_NS)
          m_coincident++;
        else
          pending = stamp;
      }
      if (pending == 0)
        continue;
      if ((others & bit) && m_others_ns[i] >= pending)
      {
        // They followed within the window: the same press after all.
        m_coincident++;
        pending = 0;
      }
      else if (now_ns - pending > WINDOW_NS)
      {
        m_independent++;
        pending = 0;
        m_passing |= bit;
      }
    }
    if (m_independent >= VERDICT_PRESSES)
      m_verdict = Verdict::Real;
    else if (m_coincident >= VERDICT_PRESSES && m_independent == 0)
      m_verdict = Verdict::Echo;
  }
  m_pad_prev = pad;
  m_others_prev = others;
  switch (m_verdict)
  {
  case Verdict::Real:
    return pad;
  case Verdict::Echo:
    return 0;
  default:
    return m_passing;
  }
}

// ---- Gamepads ----

bool IsBareSteamPad(uint16_t vendor, uint16_t product)
{
  return vendor == VALVE && product == STEAM_PAD;
}

bool IsValveGamepad(uint16_t vendor, uint16_t product)
{
  if (vendor != VALVE)
    return false;
  switch (product)
  {
  case 0x1101:  // Steam Controller
  case 0x1102:
  case 0x1105:
  case 0x1106:
  case 0x1142:
  case 0x1201:
  case 0x1202:
  case 0x1205:  // Steam Deck
  case 0x1302:  // Steam Controller (2026)
  case 0x1303:
  case 0x1304:
  case 0x1305:
    return true;
  default:
    return false;
  }
}

void MergeInto(const PadOutput& b, PadOutput* a)
{
  a->joypad |= b.joypad;
  const auto further = [](int16_t bx, int16_t by, int16_t* ax, int16_t* ay) {
    if (int64_t{bx} * bx + int64_t{by} * by > int64_t{*ax} * *ax + int64_t{*ay} * *ay)
    {
      *ax = bx;
      *ay = by;
    }
  };
  further(b.left_x, b.left_y, &a->left_x, &a->left_y);
  further(b.right_x, b.right_y, &a->right_x, &a->right_y);
  for (const auto event : EVENTS)
    a->events.*event |= b.events.*event;
  a->events.stopping = std::max(a->events.stopping, b.events.stopping);
}

void Gamepads::Reset()
{
  for (Pad& pad : m_pads)
  {
    pad.filter.Reset();
    pad.fresh = true;
  }
}

Gamepads::Output Gamepads::Update(const std::vector<GamepadState>& pads, const ControllerState& headset,
                                  bool frame_controllers, const SettingsFor& settings, int64_t now_ns,
                                  bool blocked)
{
  Output out;
  const auto own = [frame_controllers](const GamepadState& pad) {
    return frame_controllers && pad.vendor == VALVE && !IsBareSteamPad(pad.vendor, pad.product) &&
           !IsValveGamepad(pad.vendor, pad.product);
  };
  std::erase_if(m_pads, [&](const Pad& pad) {
    return std::ranges::find(pads, pad.instance, &GamepadState::instance) == pads.end();
  });

  // What a copy Steam makes can be of: the real gamepads, and the Frame's controllers where
  // nothing says what is behind it.
  bool real = false;
  ButtonMask real_mask = 0;
  bool real_stick[2] = {false, false};
  for (const GamepadState& pad : pads)
  {
    if (own(pad) || pad.steam_virtual)
      continue;
    real = true;
    // Steam gives a Nintendo gamepad's copy the buttons by place or by label (its setting).
    real_mask |= MaskOf(pad.held) | (pad.nintendo ? ByLabel(MaskOf(pad.held)) : 0);
    for (int h = 0; h < 2; ++h)
      real_stick[h] |= StickMoved(Hand(pad.held, h));
  }

  if (MaskOf(headset) != 0 || StickMoved(headset.left) || StickMoved(headset.right))
    m_in_use.clear();
  bool in_use_counts = false;

  m_connected.clear();
  for (const GamepadState& state : pads)
  {
    if (own(state))
      continue;
    auto it = std::ranges::find(m_pads, state.instance, &Pad::instance);
    const bool fresh = it == m_pads.end();
    if (fresh)
    {
      m_pads.emplace_back().instance = state.instance;
      it = m_pads.end() - 1;
    }
    Pad& pad = *it;
    if (fresh || m_refresh)
    {
      pad.settings = settings(state);
      pad.filter.SetConfig(pad.settings.pad);
      pad.open_menu_down = true;  // the press that gave Open Menu its button isn't one of it
      if (fresh)
        pad.filter.ArmVrFlatLatch();  // the switch from Flat may still be held
    }

    bool known = true;
    ControllerState held = state.held;
    for (int h = 0; h < 2; ++h)
      Hand(held, h).buttons |= state.pressed[h];

    const bool of_headset = frame_controllers && IsBareSteamPad(state.vendor, state.product);
    if (state.steam_virtual && (of_headset || real))
    {
      const ButtonMask others = real_mask | (of_headset ? MaskOf(headset) : 0);
      const ButtonMask allowed = pad.echo.Filter(others, MaskOf(held), now_ns);
      if (pad.echo.GetVerdict() == EchoGuard::Verdict::Echo)
        continue;
      if (pad.echo.GetVerdict() == EchoGuard::Verdict::Unknown)
      {
        known = false;
        Keep(allowed, &held);
        for (int h = 0; h < 2; ++h)
        {
          if (real_stick[h] || (of_headset && StickMoved(Hand(headset, h))))
            Hand(held, h).stick_x = Hand(held, h).stick_y = 0.0f;
        }
      }
    }
    if (known)
      m_connected.push_back(state);
    out.any = true;
    AddToMenu(held, state.nintendo, &out.menu);

    // Open Menu: a press of its own, which the game doesn't get.
    ButtonMask open_menu = 0;
    for (const Source& source : pad.settings.open_menu)
      open_menu |= IsOneOf(source.control) ? MaskBit(0, source.control) | MaskBit(1, source.control) :
                                             MaskBit(source.hand, source.control);
    const bool open_down = (MaskOf(held) & open_menu) != 0;
    const bool open_press = open_down && !pad.open_menu_down && !pad.fresh;
    pad.open_menu_down = open_down;
    if (open_menu != 0)
      Keep(~open_menu, &held);

    PadOutput game = pad.filter.Update(held, now_ns, blocked || pad.fresh);
    pad.fresh = false;
    if (open_press && (!blocked || (open_menu & MENU_JOBS) == 0))
      game.events.open_menu = true;
    if (!pad.settings.use)
      continue;
    if (state.plays && (MaskOf(held) != 0 || StickMoved(held.left) || StickMoved(held.right)))
      m_in_use = state.device;
    in_use_counts |= state.plays && m_in_use == state.device;
    if (!state.plays)
    {
      const bool open = game.events.open_menu;
      game = {};
      game.events.open_menu = open;
    }
    for (std::size_t i = 0; i < std::size(EVENTS); ++i)
    {
      bool& event = game.events.*EVENTS[i];
      if (!event)
        continue;
      event = m_event_ns[i] == 0 || now_ns - m_event_ns[i] > SAME_EVENT_NS;
      m_event_ns[i] = now_ns;
    }
    MergeInto(game, &out.game);
  }
  if (!in_use_counts)
    m_in_use.clear();
  m_refresh = false;
  return out;
}
}  // namespace PSXR::VR::Input
